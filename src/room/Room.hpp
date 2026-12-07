#pragma once

#include "room/Gameplay.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

namespace gp
{
// The caller serializes all entry points on this room's executor.
// A sink only enqueues data. It must not call back into the room.
class Room
{
public:
    using Json = nlohmann::json;
    using Sink = std::function<void(Json)>;
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Epoch = std::uint64_t;

    Room(std::string id, std::string code, Mode mode = Mode::counter);

    // Sends the receipt and snapshot. Zero means no live binding.
    Epoch attach(const std::string& actor, const Json& request,
                 Sink sink, Time now = Clock::now());
    // False means the caller no longer has a live binding.
    bool apply(const std::string& actor, Epoch epoch,
               const Json& request, Time now = Clock::now(),
               const SubmitBattles& submit = {});
    void complete_battle(const LaneResult& result, Time now = Clock::now());
    void detach(const std::string& actor, Epoch epoch, Time now = Clock::now());
    void expire(Time now = Clock::now());
    bool closed() const { return closed_; }

private:
    struct Member
    {
        std::string id;
        std::optional<Seat> seat;
        Epoch epoch{};
        Sink sink;
        Time deadline{};
        Seat watched_lane{};
        std::uint64_t subscription{};
    };

    struct Receipt
    {
        Time expires;
        Json command;
        Json reply;
    };

    Json view(const Member& member) const;
    void emit(const Member& member, Json event) const;
    void broadcast(const Json& event) const;
    void snapshot(const Member& member) const;
    void update(const Member& member) const;
    void update_all() const;
    void remove(const std::string& actor);
    const Receipt* previous(const std::string& actor, const Json& command) const;
    bool full(const std::string& actor) const;
    void remember(const std::string& actor, Json command, Json reply, Time now);

    std::string id_;
    std::string code_;
    std::unique_ptr<Gameplay> game_;
    std::array<bool, 2> occupied_{};
    std::map<std::string, Member> members_;
    std::map<std::string, std::deque<Receipt>> receipts_;
    std::deque<Json> chat_;
    std::size_t players_{};
    std::uint64_t next_member_{};
    Epoch next_epoch_{};
    std::uint64_t next_chat_{};
    bool closed_{};
};
} // namespace gp
