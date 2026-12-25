#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace game
{
using Round = std::uint64_t;

struct PlayerState
{
    std::uint64_t counter = 0;
    bool ready = false;
    bool connected = true;
};

// Read-only input to projection. The room owns seats. Index private
// data by identity so a replacement cannot inherit the old occupant.
struct CounterState
{
    std::uint32_t roomId;
    Round round = 1;
    std::unordered_map<std::string, PlayerState> players;
};

// Describes what changed, without JSON or network dependencies.
enum class Change
{
    None,
    ActorOnly,
    Everyone
};
} // namespace game
