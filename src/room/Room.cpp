#include "room/Room.hpp"

#include <algorithm>
#include <utility>

namespace gp
{
namespace
{
using Json = Room::Json;
using namespace std::chrono_literals;

std::string text(const Json& object, const char* key)
{
    auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

Json error(const Json& request, const std::string& code)
{
    return {{"op", "error"}, {"request_id", text(request, "request_id")},
            {"code", code}, {"retryable", code == "busy" || code == "not_ready"}};
}

Json identity(Json request, const std::string& room)
{
    request.erase("request_id");
    request["room_id"] = room;
    return request;
}

bool valid(const Json& request, const std::string& room)
{
    const auto rid = text(request, "request_id");
    const auto cid = text(request, "command_id");
    return !rid.empty() && rid.size() <= 128 &&
           (text(request, "op") == "resume" || (!cid.empty() && cid.size() <= 128)) &&
           (!request.contains("room_id") || text(request, "room_id") == room);
}
} // namespace

Room::Room(std::string id, std::string code)
    : id_(std::move(id)), code_(std::move(code))
{
}

Room::Json Room::view(const Member& member) const
{
    Json result{{"round", round_}};
    if (member.player)
    {
        result["self"] = {{"count", member.count}, {"ready", member.ready}};
    }
    return result;
}

void Room::emit(const Member& member, Json event) const
{
    if (member.sink)
    {
        event["stream"] = id_ + "-" + std::to_string(member.epoch);
        member.sink(std::move(event));
    }
}

void Room::broadcast(const Json& event) const
{
    for (const auto& [actor, member] : members_)
    {
        emit(member, event);
    }
}

const Room::Receipt* Room::previous(const std::string& actor, const Json& command) const
{
    auto history = receipts_.find(actor);
    if (history != receipts_.end())
    {
        for (const auto& entry : history->second)
        {
            if (entry.command.at("command_id") == command.at("command_id"))
                return &entry;
        }
    }
    return nullptr;
}

bool Room::full(const std::string& actor) const
{
    auto it = receipts_.find(actor);
    return it == receipts_.end() ? receipts_.size() >= 128 : it->second.size() >= 256;
}

void Room::remember(const std::string& actor, Json command, Json reply, Time now)
{
    receipts_[actor].push_back({now + 120s, std::move(command), std::move(reply)});
}

Room::Epoch Room::attach(const std::string& actor, const Json& request,
                         Sink sink, Time now)
{
    expire(now);
    auto reject = [&](const char* code) -> Epoch {
        sink(error(request, code));
        return 0;
    };
    const auto op = text(request, "op");
    if (!valid(request, id_) || actor.empty())
        return reject("bad_message");
    if (op != "create" && op != "join" && op != "watch" &&
        op != "resume" && op != "leave")
        return reject("bad_message");

    auto it = members_.find(actor);
    const Json command = identity(request, id_);
    const auto* prior = op == "resume" ? nullptr : previous(actor, command);
    if (prior && prior->command != command)
        return reject("id_conflict");
    if (op == "leave" && prior)
    {
        Json reply = prior->reply;
        reply["request_id"] = request.at("request_id");
        sink(std::move(reply));
        return 0;
    }
    if (closed_)
        return reject("room_gone");
    if (op == "resume" || prior)
    {
        if (it == members_.end() ||
            (prior && prior->reply.at("member") != it->second.id))
            return reject("resume_expired");
    }
    else
    {
        if (op == "leave")
            return reject("not_bound");
        if (it != members_.end())
            return reject("already_joined");
        if ((op == "create") != (players_ == 0))
            return reject(op == "create" ? "already_created" : "not_ready");
        const bool player = op != "watch";
        if (player ? players_ >= 2 : members_.size() - players_ >= 16)
            return reject("room_full");
        if (full(actor))
            return reject("busy");
        Member member{};
        member.player = player;
        member.id = "m" + std::to_string(++next_member_);
        it = members_.emplace(actor, std::move(member)).first;
        if (player)
            ++players_;
    }

    Member& member = it->second;
    auto old = std::move(member.sink);
    member.epoch = ++next_epoch_;
    member.sink = std::move(sink);
    Json ack{{"op", "ok"}, {"request_id", request.at("request_id")},
             {"room_id", id_}, {"code", code_}, {"member", member.id},
             {"role", member.player ? "player" : "spectator"}};
    if (op != "resume")
    {
        ack["command_id"] = request.at("command_id");
        if (!prior)
            remember(actor, command, ack, now);
    }
    member.sink(std::move(ack));
    emit(member, {{"op", "snapshot"}, {"view", view(member)}, {"chat_tail", chat_}});
    if (old)
        old({{"op", "replaced"}});
    return member.epoch;
}

bool Room::apply(const std::string& actor, Epoch epoch, const Json& request, Time now)
{
    expire(now);
    auto it = members_.find(actor);
    if (it == members_.end() || it->second.epoch != epoch || !it->second.sink)
        return false;
    auto& member = it->second;
    auto reject = [&](const char* code) {
        member.sink(error(request, code));
        return true;
    };
    const auto op = text(request, "op");
    if (!valid(request, id_) || op == "resume")
        return reject("bad_message");
    if (!member.player && op != "leave")
        return reject("forbidden");
    const Json command = identity(request, id_);
    if (auto prior = previous(actor, command))
    {
        if (prior->command != command)
            return reject("id_conflict");
        auto reply = prior->reply;
        reply["request_id"] = request.at("request_id");
        member.sink(std::move(reply));
        return true;
    }
    if (full(actor))
        return reject("busy");
    Json ack{{"op", "ok"}, {"request_id", request.at("request_id")},
             {"command_id", request.at("command_id")}};
    auto confirm = [&] {
        remember(actor, command, ack, now);
        member.sink(std::move(ack));
    };
    if (op == "leave")
    {
        ack["left"] = id_;
        confirm();
        remove(actor);
        return false;
    }
    if (op == "chat")
    {
        auto body = text(request, "text");
        if (body.empty() || body.size() > 256)
            return reject("bad_message");
        ack["chat_id"] = ++next_chat_;
        confirm();
        chat_.push_back({{"chat_id", next_chat_}, {"from", member.id}, {"text", body}});
        if (chat_.size() > 32)
            chat_.pop_front();
        Json event = chat_.back();
        event["op"] = "chat.event";
        broadcast(event);
        return true;
    }
    if (op != "counter.add" && op != "ready")
        return reject("bad_message");
    if (!request.contains("round") || !request.at("round").is_number_integer())
        return reject("bad_message");
    if (request.at("round") != round_)
        return reject("stale_round");
    if (op == "ready" && players_ != 2)
        return reject("not_ready");

    ack["applied_round"] = round_;
    if (op == "counter.add")
    {
        ++member.count;
        member.ready = false;
    }
    else if (member.ready)
    {
        confirm();
        return true;
    }
    else
    {
        member.ready = true;
    }
    const bool advance = member.ready && std::all_of(
        members_.begin(), members_.end(), [](const auto& entry) {
            const Member& seat = entry.second;
            return !seat.player || (seat.ready && seat.sink);
        });
    if (!advance)
    {
        confirm();
        emit(member, {{"op", "update"}, {"view", view(member)}});
        return true;
    }
    ++round_;
    for (auto& [name, seat] : members_)
        seat.ready = false;
    confirm();
    broadcast({{"op", "round.advanced"}, {"round", round_}});
    for (const auto& [name, seat] : members_)
        emit(seat, {{"op", "update"}, {"view", view(seat)}});
    return true;
}

void Room::detach(const std::string& actor, Epoch epoch, Time now)
{
    auto it = members_.find(actor);
    if (it == members_.end() || it->second.epoch != epoch || !it->second.sink)
        return;
    it->second.sink = {};
    it->second.ready = false;
    it->second.deadline = now + 60s;
}

void Room::remove(const std::string& actor)
{
    bool player = members_.at(actor).player;
    members_.erase(actor);
    if (!player)
        return;
    if (--players_ == 0)
    {
        closed_ = true;
        broadcast({{"op", "room.closed"}});
        members_.clear();
        return;
    }
    ++round_;
    for (auto& [name, seat] : members_)
    {
        seat.ready = false;
        emit(seat, {{"op", "update"}, {"view", view(seat)}});
    }
}

void Room::expire(Time now)
{
    for (;;)
    {
        auto it = std::find_if(members_.begin(), members_.end(), [&](const auto& entry) {
            return !entry.second.sink && now >= entry.second.deadline;
        });
        if (it == members_.end())
            break;
        auto actor = it->first;
        remove(actor);
    }
    std::erase_if(receipts_, [now](const auto& entry) {
        return entry.second.back().expires <= now;
    });
    for (auto& [name, history] : receipts_)
    {
        while (!history.empty() && history.front().expires <= now)
            history.pop_front();
    }
}
} // namespace gp
