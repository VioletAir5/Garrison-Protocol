#include "app/MessageContext.hpp"

#include <stdexcept>
#include <utility>

namespace app
{
session::Capabilities SessionContext::capabilities() const
{
    const auto current = player.lock();
    if (!current || !current->isCurrent(epoch))
        return {};
    return current->capabilities();
}

protocol::CommandPolicy SessionContext::commandPolicy() const
{
    return capabilities().commands ? protocol::CommandPolicy::Required
                                   : protocol::CommandPolicy::Legacy;
}

bool SessionContext::disconnect()
{
    if (auto current = player.lock())
        return current->disconnect(
            epoch,
            session::PlayerSession::Clock::now()
        );
    return false;
}

void MessageContext::bindPlayer(
    const std::shared_ptr<session::PlayerSession>& player
)
{
    if (m_message.type != "hello" || !m_session.playerId.empty() ||
        !player || !player->isCurrent(player->epoch()) ||
        player->connection() != m_session.connection.lock())
        throw std::logic_error("invalid session binding");

    m_session.playerId = player->playerId();
    m_session.player = player;
    m_session.epoch = player->epoch();
}

MessageContext::MessageContext(
    const protocol::Message& message,
    SessionContext& session,
    const HandlerChain& chain
)
    : m_message(message)
    , m_session(session)
    , m_chain(chain)
{
}

void MessageContext::next()
{
    // Advance before calling: a nested next() resumes at the next
    // handler.
    while (!m_aborted && m_index < m_chain.size())
    {
        const auto& handler = m_chain[m_index++];
        handler(*this);
    }
}

void MessageContext::reply(nlohmann::json response)
{
    if (m_response)
        throw std::logic_error("duplicate message reply");
    m_response = std::move(response);
}

void MessageContext::push(nlohmann::json event)
{
    if (!event.is_object() || !event.contains("t") ||
        !event.at("t").is_string() || event.contains("rid"))
        throw std::logic_error("invalid push");
    m_pushes.push_back(std::move(event));
}

void MessageContext::error(std::string code, std::string message)
{
    reply(
        {{"t", "error"},
         {"code", std::move(code)},
         {"msg", std::move(message)}}
    );
}

void MessageContext::abortWithError(
    std::string code, std::string message
)
{
    abort();
    error(std::move(code), std::move(message));
}
} // namespace app
