#include "session/PlayerSession.hpp"

#include <stdexcept>
#include <utility>

namespace session
{
PlayerSession::PlayerSession(
    std::string playerId, std::string name, std::string token
)
    : m_playerId(std::move(playerId))
    , m_name(std::move(name))
    , m_token(std::move(token))
{
}

PlayerSession::Epoch PlayerSession::bind(const Connection& connection)
{
    if (!connection)
        throw std::invalid_argument("cannot bind a null connection");
    m_connection = connection;
    m_disconnectedAt.reset();
    return ++m_epoch;
}

bool PlayerSession::isCurrent(Epoch epoch) const
{
    return epoch != 0 && epoch == m_epoch && !m_connection.expired();
}

bool PlayerSession::disconnect(Epoch epoch, TimePoint now)
{
    // The socket may already be gone when its close callback runs.
    if (epoch == 0 || epoch != m_epoch || m_disconnectedAt)
        return false;

    m_connection.reset();
    m_disconnectedAt = now;
    return true;
}

bool PlayerSession::expired(TimePoint now) const
{
    return m_disconnectedAt && now - *m_disconnectedAt >= GracePeriod;
}
} // namespace session
