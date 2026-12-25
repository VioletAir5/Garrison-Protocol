#include "app/MessageRouter.hpp"

#include <stdexcept>
#include <utility>
#include <variant>

namespace app
{
namespace
{
using Json = nlohmann::json;

Json error(
    const char* reason, const char* code = protocol::DecodeError::code
)
{
    return {{"t", "error"}, {"code", code}, {"msg", reason}};
}

std::vector<std::string> encode(
    Json reply,
    protocol::RequestId rid,
    const std::vector<Json>& pushes = {}
)
{
    if (!reply.is_object() || !reply.contains("t") ||
        !reply.at("t").is_string())
        reply = error("invalid handler reply", "INTERNAL");

    if (rid)
        reply["rid"] = *rid;
    else
        reply.erase("rid");

    std::vector<std::string> frames;
    if (rid || reply.at("t") != "ok")
        frames.push_back(reply.dump());
    if (reply.at("t") != "error")
        for (const auto& event : pushes)
            frames.push_back(event.dump());
    return frames;
}

void append(HandlerChain& chain, Handler handler)
{
    if (!handler)
        throw std::invalid_argument("empty message handler");
    chain.push_back(std::move(handler));
}

std::string
qualify(const std::string& prefix, const std::string& name)
{
    if (name.empty())
        return prefix;
    if (name.front() == '.' || name.back() == '.' ||
        name.find("..") != std::string::npos)
        throw std::invalid_argument("invalid message name: " + name);
    return prefix.empty() ? name : prefix + "." + name;
}
} // namespace

RouterGroup::RouterGroup(
    MessageRouter& router, std::string prefix, HandlerChain chain
)
    : m_router(router)
    , m_prefix(std::move(prefix))
    , m_chain(std::move(chain))
{
}

void RouterGroup::use(Handler middleware)
{
    append(m_chain, std::move(middleware));
}

RouterGroup RouterGroup::group(std::string prefix) const
{
    return RouterGroup(m_router, qualify(m_prefix, prefix), m_chain);
}

void RouterGroup::on(std::string type, Handler handler) const
{
    if (type.empty())
        throw std::invalid_argument("empty message type");
    const auto name = qualify(m_prefix, type);
    auto chain = m_chain;
    append(chain, std::move(handler));
    if (!m_router.m_routes.emplace(name, std::move(chain)).second)
        throw std::logic_error("duplicate message route: " + name);
}

RouterGroup MessageRouter::group(std::string prefix) &
{
    return RouterGroup(*this, qualify("", prefix), m_global);
}

void MessageRouter::use(Handler middleware)
{
    append(m_global, std::move(middleware));
}

void MessageRouter::on(std::string type, Handler handler)
{
    group("").on(std::move(type), std::move(handler));
}

std::vector<std::string> MessageRouter::route(
    std::string_view text, SessionContext& session
) const
{
    auto result = protocol::MessageDecoder::decode(
        text,
        session.commandPolicy()
    );
    if (auto* bad = std::get_if<protocol::DecodeError>(&result))
        return encode(error("invalid message"), bad->requestId);

    const auto& message = std::get<protocol::Message>(result);
    const auto it = m_routes.find(message.type);
    if (it == m_routes.end())
        return encode(
            error("unsupported request"),
            message.requestId
        );

    MessageContext ctx(message, session, it->second);
    try
    {
        ctx.next();
        if (ctx.m_response)
            return encode(
                std::move(*ctx.m_response),
                message.requestId,
                ctx.m_pushes
            );
        if (ctx.isAborted())
            return {};
        return encode(
            error("missing handler reply", "INTERNAL"),
            message.requestId
        );
    }
    catch (...)
    {
        // Last boundary for reply encoding errors and uncaught
        // exceptions.
        return encode(
            error("request failed", "INTERNAL"),
            message.requestId
        );
    }
}
} // namespace app
