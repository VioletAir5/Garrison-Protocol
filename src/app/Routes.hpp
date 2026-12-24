#pragma once

#include <cstddef>

#include "app/MessageRouter.hpp"

namespace room
{
class RoomManager;
}

namespace session
{
class SessionManager;
}

namespace app
{
[[nodiscard]] Handler
makeHelloHandler(session::SessionManager& sessions);

// Bind individual operations as their business modules become
// available.
struct RouteHandlers
{
    Handler hello;
    Handler createRoom;
    Handler joinRoom;
    Handler leaveRoom;
    Handler spectate;
    Handler resync;
    Handler ready;
    Handler increment;
    Handler sendChat;
};

[[nodiscard]] RouteHandlers makeRoomHandlers(
    session::SessionManager& sessions,
    room::RoomManager& rooms,
    std::size_t capacity = 2
);

[[nodiscard]] MessageRouter makeRouter(
    const RouteHandlers& handlers = {}, bool logMessages = false
);
} // namespace app
