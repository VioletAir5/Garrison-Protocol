#pragma once

#include "app/MessageRouter.hpp"

namespace app
{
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

[[nodiscard]] MessageRouter makeRouter(
    const RouteHandlers& handlers = {}, bool logMessages = false
);
} // namespace app
