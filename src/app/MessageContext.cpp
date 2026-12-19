#include "app/MessageContext.hpp"

#include <stdexcept>
#include <utility>

namespace app
{
MessageContext::MessageContext(
    const protocol::Message& message,
    const SessionContext& session,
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
