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

PlayerSession::Epoch
PlayerSession::bind(const Connection& connection, Capabilities caps)
{
    if (!connection)
        throw std::invalid_argument("cannot bind a null connection");
    m_stream.reset();
    m_caps = caps;
    m_connection = connection;
    m_disconnectedAt.reset();
    return ++m_epoch;
}

ViewStream*
PlayerSession::beginViewStream(const std::string& roomId, Epoch epoch)
{
    if (!isCurrent(epoch) || !m_caps.view)
        return nullptr;
    // The serial is not reset by rebind or leave. The prefix keeps
    // two different players' first streams distinct.
    auto id = "s" + m_playerId + "-" +
              std::to_string(++m_streamSerial);
    return &m_stream.emplace(roomId, std::move(id), epoch);
}

ViewStream*
PlayerSession::viewStream(const std::string& roomId, Epoch epoch)
{
    if (!isCurrent(epoch) || !m_stream ||
        !m_stream->matches(roomId, epoch))
        return nullptr;
    return &*m_stream;
}

void PlayerSession::endViewStream(Epoch epoch)
{
    if (epoch == m_epoch)
        m_stream.reset();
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

    m_stream.reset();
    m_caps = {};
    m_connection.reset();
    m_disconnectedAt = now;
    return true;
}

bool PlayerSession::expired(TimePoint now) const
{
    return m_disconnectedAt && now - *m_disconnectedAt >= GracePeriod;
}
} // namespace session
