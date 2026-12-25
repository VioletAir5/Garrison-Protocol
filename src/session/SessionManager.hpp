#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include "session/PlayerSession.hpp"

namespace session
{
// 由同一个 io_context 线程串行访问。
class SessionManager
{
public:
    using Player = std::shared_ptr<PlayerSession>;
    using Connection = PlayerSession::Connection;
    using TimePoint = PlayerSession::TimePoint;

    // 由调用方提供服务端签发的身份，重复 ID 或 token 返回空指针。
    [[nodiscard]] Player
    create(std::string playerId, std::string name, std::string token);
    [[nodiscard]] Player findById(const std::string& playerId) const;
    [[nodiscard]] Player findByToken(const std::string& token) const;

    // 失败时返回空指针，不能创建新身份或破坏已有绑定。
    [[nodiscard]] Player resume(
        const std::string& token,
        const Connection& connection,
        TimePoint now,
        bool noReplace = false,
        Capabilities caps = {}
    );

    // 同时清理两张索引，返回移除的会话数。
    using ExpiryHandler = std::function<void(const std::string&)>;
    std::size_t
    cleanupExpired(TimePoint now, const ExpiryHandler& onExpire = {});

private:
    std::unordered_map<std::string, Player> m_sessions;
    std::unordered_map<std::string, std::string> m_tokenIndex;
};
} // namespace session
