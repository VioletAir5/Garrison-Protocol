#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "protocol/Message.hpp"
#include "protocol/MessageDecoder.hpp"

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
    void error(std::string code, std::string message);
    void abortWithError(std::string code, std::string message);

private:
    friend class MessageRouter;
    MessageContext(
        const protocol::Message& message,
        const SessionContext& session,
        const HandlerChain& chain
    );

    const protocol::Message& m_message;
    const SessionContext& m_session;
    const HandlerChain& m_chain;
    std::size_t m_index = 0;
    bool m_aborted = false;
    std::optional<nlohmann::json> m_response;
};
} // namespace app
