#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "room/room.hpp"
#include "session/SessionManager.hpp"

namespace app
{
struct BroadcastResult
{
    std::size_t queued = 0;
    std::size_t failed = 0;
};

// One synchronous call on the existing io thread. Never cache
// sockets.
class RoomBroadcaster
{
public:
    using Connection = session::PlayerSession::Connection;
    // The transport converts send failures to false. True only
    // means queued, not delivered.
    using Enqueue = std::function<
        bool(const Connection&, const std::string&)>;

    RoomBroadcaster(
        const session::SessionManager& sessions, Enqueue enqueue
    )
        : m_sessions(sessions)
        , m_enqueue(std::move(enqueue))
    {
    }

    struct DeliveryTarget
    {
        session::SessionManager::Player player;
        Connection connection;
        session::PlayerSession::Epoch epoch;
    };

    // Exclude a player only if its own route already sends the state.
    [[nodiscard]] std::vector<DeliveryTarget> recipients(
        const room::Room& room, const room::PlayerId& exclude = {}
    ) const;

    [[nodiscard]] BroadcastResult publish(
        const room::Room& room, const room::PlayerId& exclude = {}
    ) const;

private:
    const session::SessionManager& m_sessions;
    Enqueue m_enqueue;
};
} // namespace app
