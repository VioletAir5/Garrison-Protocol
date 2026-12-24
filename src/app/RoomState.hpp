#pragma once

#include <nlohmann/json.hpp>

namespace room
{
class Room;
}

namespace session
{
class SessionManager;
}

namespace app
{
// Both resync and broadcast use this public view. No rid or secrets.
[[nodiscard]] nlohmann::json roomState(
    const room::Room& room, const session::SessionManager& sessions
);
} // namespace app
