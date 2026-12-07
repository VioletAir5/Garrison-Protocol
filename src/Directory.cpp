#include "Directory.hpp"
#include <boost/asio/post.hpp>
#include <openssl/rand.h>
#include <algorithm>
#include <stdexcept>

namespace gp
{
using namespace std::chrono_literals;

static std::string random_id(int bytes = 16)
{
    unsigned char data[32];
    if (RAND_bytes(data, bytes) != 1)
        throw std::runtime_error(
            "Failed to generate a secure identifier"
        );
    constexpr char digits[] = "0123456789ABCDEF";
    std::string value;
    for (int i = 0; i < bytes; ++i)
    {
        value += digits[data[i] >> 4];
        value += digits[data[i] & 15];
    }
    return value;
}

std::string field(const Json& msg, const char* key)
{
    auto it = msg.find(key);
    return it != msg.end() && it->is_string() ? it->get<std::string>()
                                              : "";
}

Json failure(const Json& msg, std::string code)
{
    return {
        {"op", "error"},
        {"request_id", field(msg, "request_id")},
        {"code", code},
        {"retryable", code == "busy" || code == "not_ready" ||
                      code == "directory_unavailable" || code == "no_node"}};
}

Slot::Slot(net::io_context& io, std::string creator, std::string cid, Mode selected)
    : strand(net::make_strand(io))
    , id(random_id())
    , code(random_id(3))
    , owner(std::move(creator))
    , command(std::move(cid))
    , ticket(random_id())
    , mode(selected)
    , room(id, code, mode)
    , deadline(Clock::now() + 30s)
{
}

Slot::Slot(net::io_context& io, const Json& reservation)
    : strand(net::make_strand(io))
    , id(field(reservation, "id"))
    , code(field(reservation, "code"))
    , owner(field(reservation, "actor"))
    , command(field(reservation, "command"))
    , ticket(field(reservation, "ticket"))
    , mode(parse_mode(field(reservation, "mode")).value_or(Mode::counter))
    , room(id, code, mode)
    , state(activating)
    , deadline(Clock::time_point::max())
{
}

Directory::Directory(net::io_context& io)
    : boot(random_id())
    , io_(io)
{
}

void Directory::enable_redis(unsigned short port, const std::string& node)
{
    redis_ = std::make_unique<RedisDirectory>(port, node, boot);
    auto response = redis_->call("register");
    if (response.contains("error"))
        throw std::runtime_error(field(response, "error"));
}

std::string Directory::websocket_path(const std::string& node) const
{
    return redis_ ? "/ws/" + node : "/ws";
}

void Directory::drain()
{
    draining_ = true;
    sync_directory();
}

std::string Directory::publish(const Slot& slot) const
{
    return redis_ ? field(redis_->call("publish", {{"id", slot.id}}), "error")
                  : "";
}

void Directory::sync_directory()
{
    if (!redis_)
        return;
    // A slow directory must never hold the mutex used for local room lookup.
    std::lock_guard heartbeat_guard(heartbeat_lock_);
    Json live = Json::array(), retired = Json::array();
    {
        std::lock_guard guard(lock_);
        for (const auto& [id, slot] : slots_)
        {
            if (slot->state == Slot::live)
                live.push_back(id);
            else if (slot->state == Slot::retired)
                retired.push_back(id);
        }
    }
    redis_->call("sync", {
        {"draining", draining_.load()}, {"live", live}, {"retired", retired}
    });
}

Json Directory::identity()
{
    if (redis_)
    {
        auto response = redis_->call("identity", {
            {"actor", random_id()}, {"token", random_id(32)}
        });
        return response.contains("error") ? failure({}, field(response, "error")) : response;
    }
    std::lock_guard guard(lock_);
    if (identities_.size() >= 4096)
        return failure({}, "busy");
    auto token = random_id(32);
    auto actor = random_id();
    identities_.emplace(token, Identity{actor, Clock::now() + 2h});
    return {{"actor", actor}, {"credential", token}};
}

std::string Directory::authenticate(const std::string& token, std::string& error)
{
    if (token.size() != 64)
        return {};
    if (redis_)
    {
        auto response = redis_->call("auth", {{"token", token}});
        if (response.contains("error"))
            error = field(response, "error");
        return field(response, "actor");
    }
    std::lock_guard guard(lock_);
    auto it = identities_.find(token);
    if (it == identities_.end() || it->second.expiry <= Clock::now())
        return {};
    return it->second.actor;
}

Json Directory::route(const std::string& actor, const Json& msg)
{
    const auto intent = field(msg, "intent");
    const auto cid = field(msg, "command_id");
    const auto rid = field(msg, "request_id");
    if (rid.empty() || rid.size() > 128)
        return failure(msg, "bad_message");
    const auto mode = msg.contains("mode") ? parse_mode(field(msg, "mode"))
                                           : std::optional{Mode::counter};
    if (!mode || (msg.contains("mode") && intent != "create"))
        return failure(msg, "bad_message");
    if (redis_)
    {
        Json query = {
            {"intent", intent}, {"actor", actor}, {"command", cid},
            {"code", field(msg, "code")}, {"room_id", field(msg, "room_id")}
        };
        if (intent == "create")
        {
            if (cid.empty() || cid.size() > 128)
                return failure(msg, "bad_message");
            query["mode"] = mode_name(*mode);
            query["id"] = random_id();
            query["code"] = random_id(3);
            query["ticket"] = random_id();
        }
        else if (intent != "resume" && intent != "join" && intent != "watch")
            return failure(msg, "bad_message");
        auto response = redis_->call("route", query);
        if (response.contains("error"))
            return failure(msg, field(response, "error"));
        response["request_id"] = rid;
        return response;
    }
    std::lock_guard guard(lock_);
    std::shared_ptr<Slot> slot;
    if (intent == "create")
    {
        if (cid.empty() || cid.size() > 128)
            return failure(msg, "bad_message");
        for (auto& [id, s] : slots_)
            if (s->owner == actor && s->command == cid)
                slot = s;
        if (slot && slot->mode != *mode)
            return failure(msg, "id_conflict");
        if (!slot)
        {
            if (draining_)
                return failure(msg, "no_node");
            if (slots_.size() >= 256 ||
                std::count_if(
                    slots_.begin(),
                    slots_.end(),
                    [](const auto& entry)
                    { return entry.second->state != Slot::retired; }
                ) >= 64)
                return failure(msg, "busy");
            do
            {
                slot = std::make_shared<Slot>(io_, actor, cid, *mode);
            } while (slots_.contains(slot->id) ||
                     std::any_of(
                         slots_.begin(),
                         slots_.end(),
                         [&](const auto& item)
                         { return item.second->code == slot->code; }
                     ));
            slots_.emplace(slot->id, slot);
        }
    }
    else if (intent == "resume")
    {
        auto it = slots_.find(field(msg, "room_id"));
        if (it != slots_.end())
            slot = it->second;
    }
    else if (intent == "join" || intent == "watch")
    {
        const auto code = field(msg, "code");
        for (auto& [id, s] : slots_)
            if (s->code == code)
                slot = s;
    }
    else
        return failure(msg, "bad_message");
    if (!slot || slot->state == Slot::retired)
        return failure(msg, "room_gone");
    if (intent != "create" && slot->state != Slot::live)
        return failure(msg, "not_ready");
    if (slot->state == Slot::reserved &&
        Clock::now() >= slot->deadline)
        return failure(msg, "create_expired");
    Json reply = {
        {"request_id", rid},
        {"room_id", slot->id},
        {"code", slot->code},
        {"ws_path", "/ws"}, {"mode", mode_name(slot->mode)}};
    if (intent == "create")
        reply["reservation"] = slot->ticket;
    return reply;
}

std::shared_ptr<Slot>
Directory::lookup(const std::string& actor, const Json& msg, std::string& error)
{
    if (redis_)
    {
        const auto operation = field(msg, "op");
        if (operation == "leave")
        {
            // A lost leave acknowledgement can be retried on its old local slot.
            std::lock_guard guard(lock_);
            auto it = slots_.find(field(msg, "room_id"));
            if (it != slots_.end())
                return it->second;
        }
        auto result = redis_->call("lookup", {
            {"op", operation}, {"actor", actor},
            {"command", field(msg, "command_id")},
            {"reservation", field(msg, "reservation")}, {"room_id", field(msg, "room_id")}
        });
        error = field(result, "error");
        if (!error.empty())
            return {};
        error = "room_gone";
        auto id = field(result, "id");
        std::lock_guard guard(lock_);
        auto it = slots_.find(id);
        if (it != slots_.end())
            return it->second->state == Slot::retired ? nullptr : it->second;
        if (operation != "create" || field(result, "state") != "reserved")
            return {};
        auto slot = std::make_shared<Slot>(io_, result);
        slots_.emplace(id, slot);
        return slot;
    }
    std::lock_guard guard(lock_);
    if (field(msg, "op") == "create")
    {
        for (auto& [id, s] : slots_)
        {
            if (s->ticket != field(msg, "reservation") ||
                s->owner != actor ||
                s->command != field(msg, "command_id"))
                continue;
            if (s->state == Slot::retired)
                return {};
            if (s->state == Slot::reserved)
            {
                if (Clock::now() >= s->deadline)
                    return {};
                if (msg.contains("room_id") &&
                    field(msg, "room_id") != id)
                    return {};
                s->deadline = Clock::time_point::max();
                s->state = Slot::activating;
            }
            return s;
        }
        return {};
    }
    auto it = slots_.find(field(msg, "room_id"));
    if (it == slots_.end())
        return {};
    if (it->second->state == Slot::live ||
        field(msg, "op") == "leave")
        return it->second;
    return {};
}

bool Directory::submit_battles(const std::shared_ptr<Slot>& slot, const std::array<LaneTask, 2>& tasks)
{
    const auto count = static_cast<unsigned>(tasks.size());
    if (battle_jobs_.fetch_add(count) > max_battle_jobs - count)
    {
        battle_jobs_.fetch_sub(count);
        return false;
    }
    for (const auto& task : tasks)
    {
        net::post(battles_, [this, room = std::weak_ptr<Slot>(slot), task]
        {
            auto result = simulate_lane(task);
            if (auto target = room.lock())
            {
                net::post(target->strand, [this, room, result]
                {
                    if (auto live = room.lock())
                        live->room.complete_battle(result);
                    battle_jobs_.fetch_sub(1);
                });
            }
            else
            {
                battle_jobs_.fetch_sub(1);
            }
        });
    }
    return true;
}

void Directory::sweep()
{
    sync_directory();
    std::lock_guard guard(lock_);
    const auto now = Clock::now();
    std::erase_if(
        identities_,
        [now](const auto& item) { return item.second.expiry <= now; }
    );
    std::erase_if(
        slots_,
        [now](const auto& item)
        {
            auto s = item.second;
            if (s->state == Slot::retired &&
                s->deadline != Clock::time_point::max())
                return now >= s->deadline;
            if (s->state == Slot::reserved && now >= s->deadline)
            {
                s->state = Slot::retired;
                s->deadline = now + 120s;
            }
            else if (s->state == Slot::live || s->state == Slot::activating)
            {
                s->deadline = Clock::time_point::max();
                net::post(
                    s->strand,
                    [s]
                    {
                        s->room.expire();
                        if (s->room.closed())
                            s->state = Slot::retired;
                    }
                );
            }
            else if (s->state == Slot::retired)
                s->deadline = now + 120s;
            return false;
        }
    );
}
} // namespace gp
