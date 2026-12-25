#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "session/CommandReceipts.hpp"
#include "session/ViewStream.hpp"

class WebSocketSession;

namespace session
{
class PlayerSession
{
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Epoch = std::uint64_t;
    using Connection = std::shared_ptr<WebSocketSession>;

    static constexpr std::chrono::seconds GracePeriod{60};

    PlayerSession(
        std::string playerId, std::string name, std::string token
    );
    PlayerSession(const PlayerSession&) = delete;
    PlayerSession& operator=(const PlayerSession&) = delete;

    [[nodiscard]] const std::string& playerId() const
    {
        return m_playerId;
    }
    [[nodiscard]] const std::string& name() const
    {
        return m_name;
    }
    [[nodiscard]] const std::string& token() const
    {
        return m_token;
    }
    [[nodiscard]] Epoch epoch() const
    {
        return m_epoch;
    }
    [[nodiscard]] Connection connection() const
    {
        return m_connection.lock();
    }
    [[nodiscard]] std::optional<TimePoint> disconnectedAt() const
    {
        return m_disconnectedAt;
    }

    // Receipts belong to this identity and survive a socket change.
    [[nodiscard]] CommandReceipts& receipts()
    {
        return m_receipts;
    }

    // 由连接所有者保存返回值，后续操作和关闭回调都携带它。
    [[nodiscard]] Epoch
    bind(const Connection& connection, Capabilities caps = {});
    [[nodiscard]] Capabilities capabilities() const
    {
        return m_caps;
    }

    // Synchronous borrows only. A bind, leave or resync replaces the
    // stream.
    [[nodiscard]] ViewStream*
    beginViewStream(const std::string& roomId, Epoch epoch);
    [[nodiscard]] ViewStream*
    viewStream(const std::string& roomId, Epoch epoch);
    void endViewStream(Epoch epoch);
    [[nodiscard]] bool isCurrent(Epoch epoch) const;
    [[nodiscard]] bool disconnect(Epoch epoch, TimePoint now);
    [[nodiscard]] bool expired(TimePoint now) const;

private:
    std::string m_playerId;
    std::string m_name;
    std::string m_token;
    std::weak_ptr<WebSocketSession> m_connection;
    CommandReceipts m_receipts;
    Capabilities m_caps;
    std::optional<ViewStream> m_stream;
    std::uint64_t m_streamSerial = 0;
    Epoch m_epoch{0};
    std::optional<TimePoint> m_disconnectedAt;
};
} // namespace session
