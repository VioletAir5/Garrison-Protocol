#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "game/CounterState.hpp"

namespace game
{
enum class Error
{
    None,
    AlreadyJoined,
    Full,
    NotPlaying,
    Offline,
    StaleRound
};

struct Result
{
    Error error;
    Change change;
};

// Pure, synchronous rules for one room. Room confirms membership and
// identity first. The game never receives a socket, token or JSON.
class CounterGame
{
public:
    CounterGame(std::uint32_t roomId, std::size_t capacity);

    [[nodiscard]] const CounterState& state() const
    {
        return m_state;
    }

    [[nodiscard]] Result join(const std::string& playerId);
    [[nodiscard]] Result
    increment(const std::string& playerId, Round round);
    [[nodiscard]] Result
    setReady(const std::string& playerId, Round round, bool ready);
    [[nodiscard]] Result
    setConnected(const std::string& playerId, bool connected);
    [[nodiscard]] Result leave(const std::string& playerId);

private:
    CounterState m_state;
    std::size_t m_capacity;
};
} // namespace game
