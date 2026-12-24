#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "protocol/Message.hpp"
#include "protocol/MessageDecoder.hpp"

#include "session/PlayerSession.hpp"

namespace app
{
// Only the connection owner establishes this binding.
struct SessionContext
{
    std::string playerId;
    protocol::CommandPolicy
        commands = protocol::CommandPolicy::Legacy;
    bool view = false;
    bool counter = false;
    bool chat = false;

    std::weak_ptr<WebSocketSession> connection;
    std::weak_ptr<session::PlayerSession> player;
    session::PlayerSession::Epoch epoch = 0;

    [[nodiscard]] bool disconnect();
};

class MessageContext;
using Handler = std::function<void(MessageContext&)>;
using HandlerChain = std::vector<Handler>;

// One synchronous invocation. Do not capture this context in a posted
// task.
class MessageContext
{
public:
    MessageContext(const MessageContext&) = delete;
    MessageContext& operator=(const MessageContext&) = delete;

    const protocol::Message& message() const
    {
        return m_message;
    }
    const SessionContext& session() const
    {
        return m_session;
    }

    // Only hello may commit a server-confirmed binding.
    void bindPlayer(
        const std::shared_ptr<session::PlayerSession>& player,
        protocol::CommandPolicy commands
    );
    void next();
    void abort()
    {
        m_aborted = true;
    }
    bool isAborted() const
    {
        return m_aborted;
    }

    void reply(nlohmann::json response);
    void push(nlohmann::json event);
    void error(std::string code, std::string message);
    void abortWithError(std::string code, std::string message);

private:
    friend class MessageRouter;
    MessageContext(
        const protocol::Message& message,
        SessionContext& session,
        const HandlerChain& chain
    );

    const protocol::Message& m_message;
    SessionContext& m_session;
    const HandlerChain& m_chain;
    std::size_t m_index = 0;
    bool m_aborted = false;
    std::optional<nlohmann::json> m_response;
    std::vector<nlohmann::json> m_pushes;
};
} // namespace app
