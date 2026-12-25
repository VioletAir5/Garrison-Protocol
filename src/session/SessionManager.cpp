#include "session/SessionManager.hpp"

#include <utility>

namespace session
{
SessionManager::Player SessionManager::create(
    std::string playerId, std::string name, std::string token
)
{
    if (playerId.empty() || token.empty() ||
        m_sessions.contains(playerId) || m_tokenIndex.contains(token))
        return {};

    auto player = std::make_shared<PlayerSession>(
        std::move(playerId),
        std::move(name),
        std::move(token)
    );
    m_sessions.emplace(player->playerId(), player);
    try
    {
        m_tokenIndex.emplace(player->token(), player->playerId());
    }
    catch (...)
    {
        m_sessions.erase(player->playerId());
        throw;
    }
    return player;
}

SessionManager::Player
SessionManager::findById(const std::string& playerId) const
{
    const auto it = m_sessions.find(playerId);
    return it == m_sessions.end() ? nullptr : it->second;
}

SessionManager::Player
SessionManager::findByToken(const std::string& token) const
{
    const auto it = m_tokenIndex.find(token);
    return it == m_tokenIndex.end() ? nullptr : findById(it->second);
}

SessionManager::Player SessionManager::resume(
    const std::string& token,
    const Connection& connection,
    TimePoint now,
    bool noReplace,
    Capabilities caps
)
{
    auto player = findByToken(token);
    if (!connection || !player || player->expired(now) ||
        (noReplace && player->connection()))
        return {};

    (void)player->bind(connection, caps);
    return player;
}

std::size_t SessionManager::cleanupExpired(
    TimePoint now, const ExpiryHandler& onExpire
)
{
    return std::erase_if(
        m_sessions,
        [&](const auto& entry)
        {
            const auto& player = entry.second;
            if (!player->expired(now))
                return false;
            if (onExpire)
                onExpire(player->playerId());
            m_tokenIndex.erase(player->token());
            return true;
        }
    );
}
} // namespace session
