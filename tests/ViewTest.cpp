#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "net/WebSocketSession.hpp"

#include "app/MessageRouter.hpp"
#include "app/RoomBroadcaster.hpp"
#include "app/RoomState.hpp"
#include "app/ViewBuilder.hpp"

namespace
{
using Json = nlohmann::json;
using Frames = std::vector<Json>;

void check(bool ok, const char* why)
{
    if (!ok)
        throw std::runtime_error(why);
}

void projections()
{
    net::io_context io;
    session::SessionManager sessions;
    room::Room room{7, "A123"};
    const session::Capabilities full{
        .commands = true,
        .view = true,
        .counter = true};
    using Connection = session::PlayerSession::Connection;
    std::unordered_map<std::string, Connection> sockets;
    auto bind = [&](const std::string& id,
                    room::JoinAs role,
                    session::Capabilities caps)
    {
        check(room.join(id, role) == room::RoomResult::Ok, "join");
        auto player = sessions.create(id, id, "secret-" + id);
        auto& conn = sockets[id];
        conn = std::make_shared<WebSocketSession>(beast::tcp_stream(io
        ));
        app::SessionContext ctx{id};
        ctx.connection = conn;
        ctx.player = player;
        ctx.epoch = player->bind(conn, caps);
        return ctx;
    };

    auto a = bind("alice", room::JoinAs::Player, full);
    auto b = bind("bob", room::JoinAs::Player, full);
    auto c = bind("watcher", room::JoinAs::Spectator, full);
    auto legacy = bind("legacy", room::JoinAs::Spectator, {});

    // Read-side inputs only. No game command is executed or
    // simulated.
    game::CounterState state{
        7,
        3,
        {{"alice", {17, true}},
         {"bob", {42, false}},
         {"watcher", {999, true}}}};
    app::MessageRouter router;
    router.on(
        "state.resync",
        [&](app::MessageContext& ctx)
        {
            app::pushRoomSnapshot(ctx, room, sessions, &state);
            ctx.reply({{"t", "ok"}});
        }
    );

    std::unordered_map<std::string, std::string> streams;
    auto sync = [&](app::SessionContext& ctx, std::size_t size)
    {
        auto wire = router.route(
            R"({"t":"state.resync","rid":9})",
            ctx
        );
        check(
            wire.size() == size + 1 &&
                Json::parse(wire[0]) == Json{{"t", "ok"}, {"rid", 9}},
            "snapshot ack or length"
        );
        Frames frames;
        for (std::size_t i = 1; i < wire.size(); ++i)
        {
            check(
                wire[i].find("secret-") == std::string::npos,
                "token leaked"
            );
            auto frame = Json::parse(wire[i]);
            if (size == 1)
                check(!frame.contains("gp"), "legacy got extensions");
            else
            {
                const auto& gp = frame.at("gp");
                if (i == 1)
                    streams[ctx.playerId] = gp.at("stream");
                check(
                    gp.at("seq") == i && gp.at("roomId") == "r7" &&
                        gp.at("stream") == streams.at(ctx.playerId) &&
                        gp.value("snapshotEnd", false) == (i == size),
                    "snapshot numbering"
                );
            }
            frames.push_back(frame);
        }
        check(
            frames.front().at("t") == "room.state",
            "missing baseline"
        );
        return frames;
    };

    auto alice = sync(a, 3);
    auto bob = sync(b, 3);
    auto watch = sync(c, 2);
    (void)sync(legacy, 1);
    check(
        alice[2]["playerId"] == "alice" &&
            alice[2]["gp"]["counter"] == 17 &&
            alice[2]["ready"] == true &&
            bob[2]["playerId"] == "bob" &&
            bob[2]["gp"]["counter"] == 42 && bob[2]["ready"] == false,
        "private rows"
    );
    for (auto frame : watch)
    {
        check(
            !frame.contains("ready") &&
                !frame["gp"].contains("counter"),
            "spectator secret"
        );
        frame.erase("gp");
        if (frame["t"] == "room.state")
            check(
                frame == app::roomState(room, sessions),
                "room metadata changed"
            );
        else
            check(
                frame ==
                    Json{
                        {"t", "m.public"},
                        {"round", 3},
                        {"phase", "PREP"}},
                "public fields"
            );
    }

    std::unordered_map<Connection, Frames> sent;
    app::RoomBroadcaster broadcaster(
        sessions,
        [&](const Connection& conn, const std::string& wire)
        {
            sent[conn].push_back(Json::parse(wire));
            return true;
        }
    );
    using enum game::Change;
    check(
        !broadcaster.publishGame(room, state, None, "alice").queued,
        "noop"
    );
    check(
        !broadcaster.publishGame(room, state, ActorOnly, "watcher")
             .queued,
        "private spectator"
    );
    check(
        broadcaster.publishGame(room, state, ActorOnly, "alice")
                    .queued == 1 &&
            sent.size() == 1 &&
            sent.at(sockets["alice"])[0]["gp"]["seq"] == 4,
        "private routing"
    );

    check(
        broadcaster.publishGame(room, state, Everyone, "bob")
                .queued == 5,
        "round fanout"
    );
    auto& af = sent.at(sockets["alice"]);
    auto& bf = sent.at(sockets["bob"]);
    auto& cf = sent.at(sockets["watcher"]);
    check(
        af.size() == 3 && af[1]["gp"]["seq"] == 5 &&
            af[2]["gp"]["counter"] == 17 && bf.size() == 2 &&
            bf[0]["gp"]["seq"] == 4 && bf[1]["gp"]["counter"] == 42 &&
            cf.size() == 1 && cf[0]["gp"]["seq"] == 3 &&
            cf[0]["t"] == "m.public" &&
            !sent.contains(sockets["legacy"]),
        "filtered seq or recipient"
    );
    state.roomId = 99;
    check(
        !broadcaster.publishGame(room, state, Everyone, "bob").queued,
        "cross-room projection"
    );
    state.roomId = 7;
    check(room.leave("alice") == room::RoomResult::Ok, "leave");
    check(
        app::snapshotViews(room, sessions, *a.player.lock(), &state)
            .empty(),
        "departed viewer"
    );
    auto replacement = bind("newcomer", room::JoinAs::Player, full);
    check(
        sync(replacement, 2).back().at("t") == "m.public",
        "reused seat inherited private data"
    );
}
} // namespace

int main()
{
    try
    {
        projections();
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
