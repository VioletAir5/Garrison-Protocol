#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/asio/io_context.hpp>

#include "net/WebSocketSession.hpp"

#include "app/RoomBroadcaster.hpp"
#include "app/Routes.hpp"
#include "room/RoomManager.hpp"
#include "session/SessionManager.hpp"

namespace
{
using app::MessageRouter;
using app::SessionContext;
using Json = nlohmann::json;
using app::MessageContext;

void check(bool ok, const char* reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

Json request(
    const MessageRouter& router,
    SessionContext peer,
    std::string_view frame
)
{
    auto reply = router.route(frame, peer);
    check(reply.size() == 1, "expected one response");
    return Json::parse(reply.front());
}

constexpr auto join =
    R"({"t":"room.join","rid":0,"code":"a7k2","playerId":"fake"})";
constexpr auto ready =
    R"({"t":"g.ready","rid":6,"ready":true,"gp":{"roomId":"r","round":1,"commandId":"a"}})";
constexpr auto chat =
    R"({"t":"gp.chat.send","rid":7,"text":"你好","gp":{"roomId":"r","commandId":"b"}})";

// Keep real bindings alive while testing routing without network I/O.
struct Peers
{
    net::io_context io;
    session::SessionManager players;
    std::vector<session::PlayerSession::Connection> connections;

    SessionContext
    bind(SessionContext peer, session::Capabilities caps = {})
    {
        auto connection = std::make_shared<WebSocketSession>(
            beast::tcp_stream(io)
        );
        connections.push_back(connection);
        auto player = players.create(
            peer.playerId,
            "test",
            "token-" + peer.playerId
        );
        peer.epoch = player->bind(connection, caps);
        peer.player = player;
        peer.connection = connection;
        return peer;
    }
};

void roomRoutes()
{
    Peers peers;
    room::RoomManager rooms;
    std::vector<app::RoomBroadcaster::Connection> targets;
    const app::RoomBroadcaster broadcaster(
        peers.players,
        [&](const auto& conn, const std::string&)
        {
            targets.push_back(conn);
            return false; // A rejection must not undo the command.
        }
    );
    const app::RoomRoutes routes(peers.players, rooms, broadcaster);
    const auto router = app::makeRouter(routes.handlers());
    auto a = peers.bind({"a"});
    auto b = peers.bind({"b"});
    auto frames = router.route(
        R"({"t":"room.create","rid":0,"mode":"coop","playerId":"b"})",
        a
    );
    check(
        frames.size() == 2,
        "create must send reply and room state"
    );
    check(
        Json::parse(frames[0]) == Json{{"t", "ok"}, {"rid", 0}},
        "ack before state"
    );
    const auto state = Json::parse(frames[1]);
    check(
        state.at("t") == "room.state" && !state.contains("rid") &&
            state.at("seats").at(0).at("playerId") == "a",
        "untrusted creator"
    );
    const auto code = state.at("code").get<std::string>();
    auto enter = Json{
        {"t", "room.join"},
        {"code", code},
        {"playerId", "a"}};
    frames = router.route(enter.dump(), b);
    check(
        frames.size() == 1 &&
            Json::parse(frames[0]).at("seats").at(1).at("playerId") ==
                "b",
        "rid-less join must still send state"
    );
    check(
        request(router, b, enter.dump()).at("code") ==
            "ALREADY_IN_ROOM",
        "duplicate membership"
    );
    auto old = a;
    auto player = peers.players.findById("a");
    auto replacement = std::make_shared<WebSocketSession>(
        beast::tcp_stream(peers.io)
    );
    a.connection = replacement;
    a.epoch = player->bind(replacement);
    check(
        request(router, old, R"({"t":"room.leave"})").at("msg") ==
            "session replaced",
        "stale connection left the room"
    );
    routes.disconnect(old);
    check(
        targets.size() == 1 &&
            targets.front() == peers.connections[0],
        "only a successful join should notify the host"
    );
    check(
        router.route(R"({"t":"room.leave"})", a).empty() &&
            !rooms.findByPlayer("a"),
        "current connection failed to leave"
    );
    check(
        request(router, b, R"({"t":"room.leave","rid":2})").at("t") ==
                "ok" &&
            !rooms.findByCode(code),
        "room was not reclaimed"
    );
    check(
        targets.size() == 2 && targets.back() == peers.connections[1],
        "only the remaining member should see the departure"
    );
}

void expiryBroadcast()
{
    using namespace std::chrono_literals;
    using room::RoomResult;
    Peers peers;
    room::RoomManager rooms;
    auto a = peers.bind({"a"});
    auto b = peers.bind({"b"});
    auto watcher = peers.bind({"viewer"});
    check(rooms.createRoom("a") == RoomResult::Ok, "create");
    const auto code = rooms.findByPlayer("a")->code();
    check(
        rooms.joinRoom("b", code, room::JoinAs::Player) ==
                RoomResult::Ok &&
            rooms.joinRoom("viewer", code, room::JoinAs::Spectator) ==
                RoomResult::Ok,
        "join"
    );
    std::vector<Json> updates;
    const app::RoomBroadcaster broadcaster(
        peers.players,
        [&](const auto& conn, const std::string& frame)
        {
            if (conn == watcher.connection.lock())
                updates.push_back(Json::parse(frame));
            return true;
        }
    );
    const app::RoomRoutes routes(peers.players, rooms, broadcaster);
    routes.disconnect(a);
    routes.disconnect(b);
    routes.disconnect(b);
    const auto lastClose = *peers.players.findById("b")
                                ->disconnectedAt();
    routes.cleanupExpired(lastClose);
    check(
        updates.size() == 2 &&
            !updates.back()["seats"][1]["connected"].get<bool>(),
        "duplicate close or premature expiry"
    );
    routes.cleanupExpired(lastClose + 60s);
    check(
        updates.size() == 3 &&
            updates.back().at("seats") ==
                Json::array({nullptr, nullptr}) &&
            updates.back().at("spectatorCount") == 1,
        "one final snapshot per affected room"
    );
    routes.disconnect(watcher);
    routes.cleanupExpired(lastClose + 121s);
    check(
        rooms.size() == 0 && updates.size() == 3,
        "empty room retained"
    );
}

void dispatchByType()
{
    int calls = 0;
    // Probe which handler ran, without creating rooms or
    // authenticating clients.
    const auto probe = [&](std::string group)
    {
        return [&, group](MessageContext& ctx)
        {
            ++calls;
            const auto& msg = ctx.message();
            ctx.reply(
                {{"t", "ok"},
                 {"rid", 999},
                 {"group", group},
                 {"type", msg.type},
                 {"player", ctx.session().playerId},
                 {"fields", msg.fields}}
            );
        };
    };
    const auto router = app::makeRouter(
        {.hello = probe("hello"),
         .createRoom = probe("room.create"),
         .joinRoom = probe("room.join"),
         .leaveRoom = probe("room.leave"),
         .spectate = probe("room.spectate"),
         .resync = probe("resync"),
         .ready = probe("ready"),
         .increment = probe("inc"),
         .sendChat = probe("chat")}
    );

    const SessionContext guest;
    Peers peers;
    auto legacy = peers.bind({"p1"});
    const auto full = peers.bind(
        {"p2"},
        {.commands = true,
         .view = true,
         .counter = true,
         .chat = true}
    );
    auto pong = request(router, guest, R"({"t":"ping","c":123})");
    check(
        pong.at("t") == "pong" && pong.at("c") == 123 &&
            !pong.contains("rid"),
        "anonymous ping"
    );
    check(
        request(router, guest, R"({"t":"hello","rid":1,"name":"A"})")
                .at("group") == "hello",
        "hello"
    );
    auto joined = request(router, legacy, join);
    check(
        joined.at("group") == "room.join" &&
            joined.at("player") == "p1" && joined.at("rid") == 0 &&
            joined.at("fields") == Json{{"code", "A7K2"}},
        "binding, normalized fields, rid"
    );
    for (auto frame :
         {R"({"t":"room.create","mode":"coop","rid":1})",
          R"({"t":"room.spectate","code":"Z123","rid":2})",
          R"({"t":"room.leave","rid":3})"})
        check(
            request(router, legacy, frame).at("group") ==
                Json::parse(frame).at("t"),
            "room dispatch"
        );
    check(
        request(router, full, ready).at("group") == "ready",
        "ready"
    );
    check(
        request(
            router,
            full,
            R"({"t":"gp.counter.inc","rid":8,"gp":{"commandId":"x","roomId":"r","round":2}})"
        )
                .at("group") == "inc",
        "inc"
    );
    check(request(router, full, chat).at("group") == "chat", "chat");
    check(
        request(router, full, R"({"t":"state.resync","rid":4})")
                .at("group") == "resync",
        "resync"
    );
    check(
        router.route(R"({"t":"room.leave"})", legacy).empty(),
        "rid-less ok must not send a frame"
    );
    check(calls == 10, "exactly one handler per valid request");

    const auto partial = peers.bind(
        {"p3"},
        {.commands = true, .view = true, .chat = true}
    );
    for (auto result :
         {request(router, guest, join),
          request(router, full, join),
          request(router, partial, ready),
          request(router, legacy, chat),
          request(router, full, "{"),
          request(router, full, R"({"t":"room.unknown","rid":9})")})
        check(result.at("code") == "BAD_MSG", "rejection");
    check(
        request(router, SessionContext{"p1"}, join).at("msg") ==
            "session replaced",
        "id alone must not authorize"
    );
    check(calls == 10, "rejected messages reached handlers");
}

void errors()
{
    app::RouteHandlers handlers;
    handlers.joinRoom = [](MessageContext&)
    { throw std::runtime_error("secret"); };
    handlers.leaveRoom = [](MessageContext& ctx)
    {
        ctx.reply(
            {{"t", "error"}, {"code", "NOT_IN_ROOM"}, {"rid", 88}}
        );
    };
    const auto router = app::makeRouter(handlers);
    Peers peers;
    auto peer = peers.bind({"p1"});
    auto failed = request(router, peer, join);
    check(
        failed.at("code") == "INTERNAL" && failed.at("rid") == 0 &&
            failed.dump().find("secret") == std::string::npos,
        "handler exception"
    );
    auto denied = request(router, peer, R"({"t":"room.leave"})");
    check(
        denied.at("code") == "NOT_IN_ROOM" && !denied.contains("rid"),
        "rid-less error"
    );
    auto missing = request(
        router,
        peer,
        R"({"t":"state.resync","rid":2})"
    );
    check(
        missing.at("code") == "BAD_MSG" && missing.at("rid") == 2,
        "missing handler"
    );
}

void middlewareOrder()
{
    MessageRouter router;
    std::string trace;
    auto around = [&](char before, char after)
    {
        return [&, before, after](MessageContext& ctx)
        {
            trace += before;
            ctx.next();
            trace += after;
        };
    };

    router.use(around('A', 'a'));
    auto auth = router.group("");
    auth.use(around('B', 'b'));
    auto room = auth.group("room");
    room.use(around('C', 'c'));
    room.on(
        "join",
        [&](MessageContext& ctx)
        {
            trace += 'J';
            ctx.reply({{"t", "ok"}});
        }
    );
    // Registration snapshots: a later use() cannot alter existing
    // chains.
    room.use(around('D', 'd'));
    room.on(
        "leave",
        [&](MessageContext& ctx)
        {
            trace += 'L';
            ctx.reply({{"t", "ok"}});
        }
    );
    auth.group("state").on(
        "resync",
        [&](MessageContext& ctx)
        {
            trace += 'S';
            ctx.reply({{"t", "ok"}});
        }
    );
    router.on(
        "ping",
        [&](MessageContext& ctx)
        {
            trace += 'P';
            ctx.reply({{"t", "pong"}});
        }
    );

    SessionContext peer{"p"};
    request(router, peer, join);
    check(
        trace == "ABCJcba",
        "onion order and registration snapshot"
    );
    trace.clear();
    request(router, peer, R"({"t":"room.leave","rid":1})");
    check(trace == "ABCDLdcba", "later middleware");
    trace.clear();
    request(router, peer, R"({"t":"state.resync","rid":2})");
    check(trace == "ABSba", "sibling isolation");
    trace.clear();
    request(router, peer, R"({"t":"ping","c":1})");
    check(trace == "APa", "public route isolation");
}

void abortAndIsolation()
{
    MessageRouter router;
    int reached = 0;
    int after = 0;
    router.use(
        [&](MessageContext& ctx)
        {
            ctx.next();
            ++after;
        }
    );
    router.use(
        [](MessageContext& ctx)
        {
            if (ctx.session().playerId.empty())
            {
                ctx.abortWithError("BAD_MSG", "denied");
                ctx.next();
            }
            // As in Gin, a plain return allows pending handlers to
            // run.
        }
    );
    router.on(
        "room.join",
        [&](MessageContext& ctx)
        {
            ++reached;
            ctx.reply({{"t", "ok"}});
        }
    );
    auto denied = request(router, {}, join);
    check(
        denied.at("msg") == "denied" && reached == 0 && after == 1,
        "abort must still unwind"
    );
    auto ok = request(router, SessionContext{"p"}, join);
    check(
        ok.at("t") == "ok" && reached == 1 && after == 2,
        "abort must stay local"
    );

    MessageRouter silent;
    silent.use([](MessageContext& ctx) { ctx.abort(); });
    silent.on("room.join", [&](MessageContext&) { ++reached; });
    SessionContext guest;
    check(
        silent.route(join, guest).empty() && reached == 1,
        "silent abort"
    );
}

void registrationAndErrors()
{
    MessageRouter router;
    auto room = router.group("room");
    room.on(
        "join",
        [](MessageContext& ctx) {
            ctx.reply({{"t", "ok"}});
        }
    );
    bool duplicate = false;
    try
    {
        router.on("room.join", [](MessageContext&) {});
    }
    catch (const std::logic_error&)
    {
        duplicate = true;
    }
    check(
        duplicate && request(router, {}, join).at("t") == "ok",
        "duplicate route replaced original"
    );
    bool invalid = false;
    try
    {
        room.use({});
    }
    catch (const std::invalid_argument&)
    {
        invalid = true;
    }
    check(invalid, "empty middleware");
    check(
        request(router, {}, R"({"t":"ping","c":1})").at("msg") ==
            "unsupported request",
        "unregistered type"
    );
    router.on(
        "ping",
        [](MessageContext& ctx)
        {
            ctx.reply({{"t", "pong"}});
            ctx.reply({{"t", "pong"}});
        }
    );
    check(
        request(router, {}, R"({"t":"ping","c":1})").at("code") ==
            "INTERNAL",
        "double reply"
    );
    router.on("hello", [](MessageContext&) {});
    check(
        request(router, {}, R"({"t":"hello","name":"A"})")
                .at("code") == "INTERNAL",
        "missing reply"
    );
}
} // namespace

int main()
{
    try
    {
        roomRoutes();
        expiryBroadcast();
        dispatchByType();
        errors();
        middlewareOrder();
        abortAndIsolation();
        registrationAndErrors();
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
