#include "RedisDirectory.hpp"
#include <utility>
#ifdef GP_HAVE_HIREDIS
#include <hiredis/hiredis.h>
#include <array>
#include <memory>
#endif

namespace gp
{
#ifdef GP_HAVE_HIREDIS
namespace
{
// The transaction uses a fixed set of Redis keys. Only location metadata is
// stored in the room hash. All deadlines use Redis time across processes.
constexpr std::string_view script = R"lua(
local nodes, rooms, index, deadlines, rotation, identity = unpack(KEYS)
local operation, node, boot = ARGV[1], ARGV[2], ARGV[3]
local input = cjson.decode(ARGV[4])
local function json(value) return cjson.encode(value) end
local function err(code) return json({error = code}) end
local function read(key, field)
    local value = redis.call('HGET', key, field)
    if value then return cjson.decode(value) end
end
local t = redis.call('TIME')
local now = tonumber(t[1]) * 1000 + math.floor(tonumber(t[2]) / 1000)
local function alive(owner, generation)
    local entry = read(nodes, owner)
    return entry and entry.until_ms > now and entry.boot == generation
end
local function indexes(room)
    return 'code:' .. room.code, 'ticket:' .. room.ticket,
           'create:' .. room.actor .. ':' .. room.command
end
local function put(room)
    redis.call('HSET', rooms, room.id, json(room))
    redis.call('ZADD', deadlines, room.until_ms, room.id)
end
local function retire(room)
    if room.state ~= 'gone' then
        room.state = 'gone'
        room.until_ms = now + 120000
        put(room)
    end
end
local function find(name)
    local id = redis.call('HGET', index, name)
    if id then return read(rooms, id) end
end
local function route(room)
    return {
        room_id = room.id, code = room.code, node_id = room.node,
        ws_path = '/ws/' .. room.node, mode = room.mode or 'counter'
    }
end

if operation == 'identity' then
    if not redis.call('SET', identity, input.actor, 'EX', 7200, 'NX') then
        return err('busy')
    end
    return json({actor = input.actor, credential = input.token})
end
if operation == 'auth' then
    return json({actor = redis.call('GET', identity) or ''})
end

for _, id in ipairs(redis.call('ZRANGEBYSCORE', deadlines, '-inf', now, 'LIMIT', 0, 128)) do
    local room = read(rooms, id)
    if room.state == 'gone' then
        redis.call('HDEL', index, indexes(room))
        redis.call('HDEL', rooms, id)
        redis.call('ZREM', deadlines, id)
    else
        retire(room)
    end
end

if operation == 'register' then
    local previous = read(nodes, node)
    if previous and previous.until_ms > now and previous.boot ~= boot then
        return err('node_in_use')
    end
    redis.call('HSET', nodes, node, json({boot = boot, until_ms = now + 5000, draining = false}))
    return '{}'
end

if operation == 'sync' then
    local previous = read(nodes, node)
    if not previous or previous.boot ~= boot then return err('node_in_use') end
    redis.call('HSET', nodes, node, json({
        boot = boot, until_ms = now + 5000, draining = input.draining
    }))
    for _, id in ipairs(input.live) do
        local room = read(rooms, id)
        if room and room.node == node and room.boot == boot and room.state == 'live' then
            room.until_ms = now + 15000
            put(room)
        end
    end
    for _, id in ipairs(input.retired) do
        local room = read(rooms, id)
        if room and room.node == node and room.boot == boot then retire(room) end
    end
    return '{}'
end

if operation == 'route' then
    local room
    if input.intent == 'create' then
        local request = 'create:' .. input.actor .. ':' .. input.command
        room = find(request)
        if room and (room.mode or 'counter') ~= input.mode then return err('id_conflict') end
        if not room then
            if redis.call('HLEN', rooms) >= 1024 then return err('busy') end
            local used = {}
            for _, raw in ipairs(redis.call('HVALS', rooms)) do
                local entry = cjson.decode(raw)
                if entry.state ~= 'gone' and entry.until_ms > now and alive(entry.node, entry.boot) then
                    used[entry.node] = (used[entry.node] or 0) + 1
                end
            end
            local available = {}
            for _, name in ipairs(redis.call('HKEYS', nodes)) do
                local entry = read(nodes, name)
                if entry.until_ms <= now then
                    redis.call('HDEL', nodes, name)
                elseif not entry.draining and (used[name] or 0) < 64 then
                    table.insert(available, name)
                end
            end
            if #available == 0 then return err('no_node') end
            table.sort(available)
            local number = redis.call('INCR', rotation)
            local owner = available[((number - 1) % #available) + 1]
            local entry = read(nodes, owner)
            room = {
                id = input.id, code = input.code, ticket = input.ticket,
                actor = input.actor, command = input.command, node = owner, boot = entry.boot,
                mode = input.mode,
                state = 'reserved', until_ms = now + 30000
            }
            local code, ticket = indexes(room)
            if read(rooms, room.id) or find(code) or find(ticket) then return err('busy') end
            redis.call('HSET', index, code, room.id, ticket, room.id, request, room.id)
            put(room)
        end
    elseif input.intent == 'resume' then
        room = read(rooms, input.room_id)
    else
        room = find('code:' .. input.code)
    end
    if not room or room.state == 'gone' or room.until_ms <= now then return err('room_gone') end
    if not alive(room.node, room.boot) then
        retire(room)
        return err('room_gone')
    end
    local response = route(room)
    if input.intent == 'create' then
        response.reservation = room.ticket
    elseif room.state ~= 'live' then
        return err('not_ready')
    end
    return json(response)
end

if operation == 'lookup' then
    local create = input.op == 'create'
    local room
    if create then
        room = find('ticket:' .. input.reservation)
        if not room or room.actor ~= input.actor or room.command ~= input.command then
            return err('room_gone')
        end
    else
        room = read(rooms, input.room_id)
    end
    if not room or room.state == 'gone' or room.until_ms <= now then return err('room_gone') end
    if not alive(room.node, room.boot) then
        retire(room)
        return err('room_gone')
    end
    if room.node ~= node or room.boot ~= boot then return err('wrong_node') end
    if not create and room.state ~= 'live' then return err('not_ready') end
    return json(room)
end

if operation == 'publish' then
    local room = read(rooms, input.id)
    if not room or room.node ~= node or room.boot ~= boot or room.state == 'gone'
        or room.until_ms <= now or not alive(node, boot) then
        return err('room_gone')
    end
    room.state = 'live'
    room.until_ms = now + 15000
    put(room)
    return '{}'
end

return err('directory_unavailable')
)lua";
} // namespace
#endif

RedisDirectory::RedisDirectory(unsigned short port, std::string node, std::string boot)
    : port_(port), node_(std::move(node)), boot_(std::move(boot))
{
}

RedisDirectory::Json RedisDirectory::call(std::string_view operation, const Json& input) const
{
#ifdef GP_HAVE_HIREDIS
    const timeval timeout{0, 100000};
    const std::unique_ptr<redisContext, decltype(&redisFree)> connection(
        redisConnectWithTimeout("127.0.0.1", port_, timeout), redisFree
    );
    if (connection && !connection->err && redisSetTimeout(connection.get(), timeout) == REDIS_OK)
    {
        const auto encoded = input.dump();
        const auto token_key = "gp:id:" + input.value("token", std::string{});
        const std::array<std::string_view, 13> args{
            "EVAL", script, "6", "gp:nodes", "gp:rooms", "gp:index", "gp:deadlines",
            "gp:rotation", token_key, operation, node_, boot_, encoded
        };
        std::array<const char*, args.size()> values{};
        std::array<std::size_t, args.size()> lengths{};
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            values[i] = args[i].data();
            lengths[i] = args[i].size();
        }
        const std::unique_ptr<redisReply, decltype(&freeReplyObject)> reply(
            static_cast<redisReply*>(redisCommandArgv(
                connection.get(), static_cast<int>(values.size()), values.data(), lengths.data()
            )), freeReplyObject
        );
        if (reply && reply->type == REDIS_REPLY_STRING)
        {
            auto result = Json::parse(reply->str, reply->str + reply->len, nullptr, false);
            if (result.is_object())
                return result;
        }
    }
#else
    (void)operation;
    (void)input;
#endif
    return {{"error", "directory_unavailable"}};
}
} // namespace gp
