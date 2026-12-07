#pragma once
#include "room/Room.hpp"
#include <mutex>
#include <optional>

namespace gp
{
// The active write is held separately but charged until complete().
class Outbox
{
public:
    using Json = Room::Json;
    enum Result
    {
        wake,
        queued,
        overflow,
        sealed
    };
    static constexpr std::size_t max_bytes = 128 * 1024,
                                 max_frames = 64;

    Result offer(Json message)
    {
        const auto cost = message.dump().size() +
                          32; // space for the wire sequence
        std::lock_guard guard(lock_);
        if (sealed_)
            return sealed;
        const bool merge = !pending_.empty() &&
                           message.at("op") == "update" &&
                           pending_.back().body.at("op") ==
                               "update" &&
                           pending_.back().body.at("stream") ==
                               message.at("stream");
        const auto total = bytes_ + cost -
                           (merge ? pending_.back().cost : 0);
        if (total > max_bytes ||
            (!merge && pending_.size() + (active_ != 0) >= max_frames
            ))
        {
            sealed_ = true;
            return overflow;
        }
        if (merge)
            pending_.pop_back();
        bytes_ = total;
        pending_.push_back({std::move(message), cost});
        if (awake_)
            return queued;
        awake_ = true;
        return wake;
    }
    std::optional<Json> next()
    {
        std::lock_guard guard(lock_);
        if (pending_.empty())
        {
            awake_ = false;
            return {};
        }
        auto message = std::move(pending_.front());
        pending_.pop_front();
        active_ = message.cost;
        return std::move(message.body);
    }
    void complete()
    {
        std::lock_guard guard(lock_);
        bytes_ -= active_;
        active_ = 0;
    }

private:
    struct Frame
    {
        Json body;
        std::size_t cost;
    };
    std::mutex lock_;
    std::deque<Frame> pending_;
    std::size_t bytes_{}, active_{};
    bool awake_{}, sealed_{};
};
} // namespace gp
