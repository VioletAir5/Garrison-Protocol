#include "app/Routes.hpp"

#include <chrono>

#include <spdlog/spdlog.h>

namespace app
{
namespace
{
void logger(MessageContext& ctx)
{
    using namespace std::chrono;
    const auto start = steady_clock::now();
    ctx.next();
    const auto elapsed = duration_cast<microseconds>(
        steady_clock::now() - start
    );
    // Never log credentials or private payloads.
    spdlog::info(
        "route {} {} {}us",
        ctx.message().type,
        ctx.isAborted() ? "aborted" : "completed",
        elapsed.count()
    );
}

void recovery(MessageContext& ctx)
{
    try
    {
        ctx.next();
    }
    catch (...)
    {
        ctx.abortWithError("INTERNAL", "request failed");
    }
}

void requireAuth(MessageContext& ctx)
{
    if (ctx.session().playerId.empty())
        return ctx.abortWithError("BAD_MSG", "hello required");
    const auto& peer = ctx.session();
    auto player = peer.player.lock();
    if (!player || player->playerId() != peer.playerId ||
        !player->isCurrent(peer.epoch) ||
        player->connection() != peer.connection.lock())
        return ctx.abortWithError("BAD_MSG", "session replaced");
    ctx.next();
}

void requireCounter(MessageContext& ctx)
{
    const auto caps = ctx.session().capabilities();
    if (!caps.commands || !caps.view || !caps.counter)
        return ctx.abortWithError("BAD_MSG", "counter.v1 required");
    ctx.next();
}

void requireChat(MessageContext& ctx)
{
    const auto caps = ctx.session().capabilities();
    if (!caps.commands || !caps.view || !caps.chat)
        return ctx.abortWithError("BAD_MSG", "chat.v1 required");
    ctx.next();
}

void ping(MessageContext& ctx)
{
    using namespace std::chrono;
    const auto now = system_clock::now().time_since_epoch();
    ctx.reply(
        {{"t", "pong"},
         {"c", ctx.message().fields.at("c")},
         {"s", duration_cast<milliseconds>(now).count()}}
    );
}

Handler available(const Handler& handler)
{
    if (handler)
        return handler;
    return [](MessageContext& ctx)
    { ctx.abortWithError("BAD_MSG", "unsupported request"); };
}
} // namespace

MessageRouter
makeRouter(const RouteHandlers& handlers, bool logMessages)
{
    MessageRouter router;
    if (logMessages)
        router.use(logger);
    router.use(recovery);

    router.on("ping", ping);
    router.on("hello", available(handlers.hello));

    auto auth = router.group("");
    auth.use(requireAuth);
    auth.on("state.resync", available(handlers.resync));

    auto room = auth.group("room");
    room.on("create", available(handlers.createRoom));
    room.on("join", available(handlers.joinRoom));
    room.on("leave", available(handlers.leaveRoom));
    room.on("spectate", available(handlers.spectate));

    auth.on(
        "g.order",
        [order = available(handlers.order)](MessageContext& ctx)
        {
            if (!ctx.session().capabilities().garrison)
                return ctx.abortWithError(
                    "BAD_MSG",
                    "garrison.v1 required"
                );
            order(ctx);
        }
    );
    auth.on(
        "g.ready",
        [ready = available(handlers.ready),
         order = available(handlers.order)](MessageContext& ctx)
        {
            const auto caps = ctx.session().capabilities();
            if (caps.garrison)
                return order(ctx);
            if (!caps.commands || !caps.view || !caps.counter)
                return ctx.abortWithError(
                    "BAD_MSG",
                    "counter.v1 required"
                );
            ready(ctx);
        }
    );
    auto counter = auth.group("");
    counter.use(requireCounter);
    counter.on("gp.counter.inc", available(handlers.increment));

    auto chat = auth.group("gp.chat");
    chat.use(requireChat);
    chat.on("send", available(handlers.sendChat));
    return router;
}
} // namespace app
