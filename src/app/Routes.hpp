#pragma once

#include <cstddef>
#include <string>

#include "app/MessageRouter.hpp"
#include "session/PlayerSession.hpp"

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
[[nodiscard]] Handler makeHelloHandler(
    session::SessionManager& sessions, const room::RoomManager& rooms
);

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
    Handler order;
};

class RoomBroadcaster;

// Room commands, connection closes and expiry all run on one IO
// thread.
class RoomRoutes
{
public:
    RoomRoutes(
        session::SessionManager& sessions,
        room::RoomManager& rooms,
        const RoomBroadcaster& broadcaster
    )
        : m_sessions(sessions)
        , m_rooms(rooms)
        , m_broadcaster(broadcaster)
    {
    }

    [[nodiscard]] RouteHandlers
    handlers(std::size_t capacity = 2) const;
    void disconnect(SessionContext& context) const;
    void cleanupExpired(session::PlayerSession::TimePoint now) const;

private:
    void presenceChanged(const std::string& id) const;

    session::SessionManager& m_sessions;
    room::RoomManager& m_rooms;
    const RoomBroadcaster& m_broadcaster;
};

[[nodiscard]] MessageRouter makeRouter(
    const RouteHandlers& handlers = {}, bool logMessages = false
);
} // namespace app
