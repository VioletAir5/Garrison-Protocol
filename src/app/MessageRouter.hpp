#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "app/MessageContext.hpp"

namespace app
{
class MessageRouter;

// Registration only. A group inherits a snapshot of its parent's
// chain.
class RouterGroup
{
public:
    void use(Handler middleware);
    void on(std::string type, Handler handler) const;
    [[nodiscard]] RouterGroup group(std::string prefix) const;

private:
    friend class MessageRouter;
    RouterGroup(
        MessageRouter& router, std::string prefix, HandlerChain chain
    );

    MessageRouter& m_router;
    std::string m_prefix;
    HandlerChain m_chain;
};

class MessageRouter
{
public:
    void use(Handler middleware);
    void on(std::string type, Handler handler);
    [[nodiscard]] RouterGroup group(std::string prefix) &;

    // Frames for this connection in wire order: reply, then pushes.
    [[nodiscard]] std::vector<std::string>
    route(std::string_view text, SessionContext& session) const;

private:
    friend class RouterGroup;
    HandlerChain m_global;
    std::unordered_map<std::string, HandlerChain> m_routes;
};
} // namespace app
