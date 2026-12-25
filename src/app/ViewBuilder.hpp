#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "game/CounterState.hpp"
#include "session/SessionManager.hpp"

namespace room
{
class Room;
}

namespace app
{
using ViewFrames = std::vector<nlohmann::json>;

// Trusted inputs only. These operations filter before sequence
// numbers are assigned. A null state means the room has no active
// game.
[[nodiscard]] ViewFrames snapshotViews(
    const room::Room& room,
    const session::SessionManager& sessions,
    const session::PlayerSession& viewer,
    const game::CounterState* game = nullptr
);

[[nodiscard]] ViewFrames gameViews(
    const room::Room& room,
    const session::PlayerSession& viewer,
    const game::CounterState& state,
    game::Change change,
    const std::string& actor
);
} // namespace app
