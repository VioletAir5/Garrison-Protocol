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

Room::Room(std::string id, std::string code, Mode mode)
    : id_(std::move(id)), code_(std::move(code)), game_(make_gameplay(mode))
{
}

Room::Json Room::view(const Member& member) const
{
    return game_->view(member.seat, member.watched_lane);
}

void Room::emit(const Member& member, Json event) const
{
    if (member.sink)
    {
        auto stream = id_ + "-" + std::to_string(member.epoch);
        if (member.subscription)
            stream += "-" + std::to_string(member.subscription);
        event["stream"] = std::move(stream);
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

void Room::snapshot(const Member& member) const
{
    emit(member, {{"op", "snapshot"}, {"view", view(member)}, {"chat_tail", chat_}});
}

void Room::update(const Member& member) const
{
    emit(member, {{"op", "update"}, {"view", view(member)}});
}

void Room::update_all() const
{
    for (const auto& [actor, member] : members_)
        update(member);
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
        if (player)
        {
            Seat seat = occupied_[0] ? 1 : 0;
            occupied_[seat] = true;
            member.seat = seat;
        }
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
             {"role", member.seat ? "player" : "spectator"}};
    if (op != "resume")
    {
        ack["command_id"] = request.at("command_id");
        if (!prior)
            remember(actor, command, ack, now);
    }
    member.sink(std::move(ack));
    snapshot(member);
    if (old)
        old({{"op", "replaced"}});
    return member.epoch;
}

bool Room::apply(const std::string& actor, Epoch epoch, const Json& request, Time now, const SubmitBattles& submit)
{
    expire(now);
    auto it = members_.find(actor);
    if (it == members_.end() || it->second.epoch != epoch || !it->second.sink)
        return false;
    auto& member = it->second;
    auto reject = [&](const std::string& code) {
        member.sink(error(request, code));
        return true;
    };
    const auto op = text(request, "op");
    if (!valid(request, id_) || op == "resume")
        return reject("bad_message");
    if (!member.seat && op != "leave" && op != "watch.lane")
        return reject("forbidden");
    if (member.seat && op == "watch.lane")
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
    if (op == "watch.lane")
    {
        const auto lane = bounded_number(request, "lane", 1);
        if (game_->mode() != Mode::garrison || !lane)
            return reject("bad_message");
        ack["lane"] = *lane;
        confirm();
        if (member.watched_lane != static_cast<Seat>(*lane))
        {
            member.watched_lane = static_cast<Seat>(*lane);
            ++member.subscription;
            snapshot(member);
        }
        return true;
    }
    if (!request.contains("round") || !request.at("round").is_number_integer())
        return reject("bad_message");
    const auto round = game_->round();
    if (request.at("round") != round)
        return reject("stale_round");
    if (op == "ready" && players_ != 2)
        return reject("not_ready");

    const bool both_online = players_ == 2 && std::all_of(
        members_.begin(), members_.end(), [](const auto& entry) {
            const Member& seat = entry.second;
            return !seat.seat || seat.sink;
        });
    const auto effect = game_->apply(*member.seat, request, both_online, submit);
    if (!effect.error.empty())
        return reject(std::string(effect.error));

    ack["applied_round"] = round;
    confirm();
    if (effect.round_advanced)
        broadcast({{"op", "round.advanced"}, {"round", game_->round()}});
    if (effect.views == GameplayEffect::all_views)
        update_all();
    else if (effect.views == GameplayEffect::private_view)
        update(member);
    return true;
}

void Room::complete_battle(const LaneResult& result, Time now)
{
    expire(now);
    if (closed_)
        return;
    switch (game_->complete(result))
    {
    case BattleProgress::ignored:
        return;
    case BattleProgress::phase:
        update_all();
        return;
    case BattleProgress::lane:
        for (const auto& [actor, member] : members_)
        {
            if (member.seat.value_or(member.watched_lane) == result.lane)
                update(member);
        }
        return;
    }
}

void Room::detach(const std::string& actor, Epoch epoch, Time now)
{
    auto it = members_.find(actor);
    if (it == members_.end() || it->second.epoch != epoch || !it->second.sink)
        return;
    it->second.sink = {};
    if (it->second.seat)
        game_->disconnect(*it->second.seat);
    it->second.deadline = now + 60s;
}

void Room::remove(const std::string& actor)
{
    const auto seat = members_.at(actor).seat;
    members_.erase(actor);
    if (!seat)
        return;
    occupied_[*seat] = false;
    if (--players_ == 0)
    {
        closed_ = true;
        broadcast({{"op", "room.closed"}});
        members_.clear();
        return;
    }
    game_->remove(*seat);
    update_all();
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
