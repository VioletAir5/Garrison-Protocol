#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace game
{
struct CounterState;
}

namespace room
{
class Room;
}

namespace session
{
class SessionManager;
class ViewStream;
} // namespace session

namespace app
{
class MessageContext;
[[nodiscard]] std::string instanceId(const room::Room& room);
void stampView(
    nlohmann::json& frame,
    const session::ViewStream& stream,
    bool snapshotEnd
);
void pushRoomSnapshot(
    MessageContext& ctx,
    const room::Room& room,
    const session::SessionManager& sessions,
    const game::CounterState* game = nullptr
);

// Both resync and broadcast use this public view. No rid or secrets.
[[nodiscard]] nlohmann::json roomState(
    const room::Room& room, const session::SessionManager& sessions
);
} // namespace app
