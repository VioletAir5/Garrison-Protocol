#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

#include <boost/asio/io_context.hpp>

#include "net/WebSocketSession.hpp"

#include "app/RoomBroadcaster.hpp"
#include "app/RoomState.hpp"

namespace
{
using Connection = app::RoomBroadcaster::Connection;

void check(bool ok, const char* what)
{
    if (!ok)
        throw std::runtime_error(what);
}

// No network I/O. Compare real connection identities; replace only
// the final queue operation with a recording callback.
struct Fixture
{
    net::io_context io;
    session::SessionManager sessions;
    room::Room lobby{1, "A123"};
    room::Room other{2, "B234"};

    Connection connect(const std::string& id)
    {
        auto conn = std::make_shared<WebSocketSession>(
            beast::tcp_stream(io)
        );
        auto player = sessions.findById(id);
        if (!player)
            player = sessions.create(id, id, "private-" + id);
        (void)player->bind(conn);
        return conn;
    }

    Connection alice = connect("Alice");
    Connection bob = connect("Bob");
    Connection viewer = connect("Viewer");
    Connection outsider = connect("Outsider");

    std::vector<Connection> attempts;
    std::vector<std::string> frames;
    enum class Failure
    {
        None,
        FullQueue,
        ReturnFalse
    };
    Failure firstFailure = Failure::None;
    app::RoomBroadcaster broadcaster{
        sessions,
        [this](const Connection& conn, const std::string& frame)
        {
            attempts.push_back(conn);
            if (attempts.size() == 1 &&
                firstFailure == Failure::ReturnFalse)
                return false;
            if (firstFailure == Failure::FullQueue)
            {
                // No io.run(): the first queue cannot drain.
                if (attempts.size() == 1)
                {
                    for (std::size_t i = 0;
                         i < WebSocketSession::MAX_QUEUE_SIZE;
                         ++i)
                        conn->send(std::string("x"));
                }
                if (!conn->tryEnqueue(frame))
                    return false;
            }
            frames.push_back(frame);
            return true;
        }};

    Fixture()
    {
        using enum room::JoinAs;
        using enum room::RoomResult;
        check(
            lobby.join("Bob", Player) == Ok &&
                lobby.join("Viewer", Spectator) == Ok &&
                lobby.join("Alice", Player) == Ok &&
                other.join("Outsider", Player) == Ok,
            "fixture setup"
        );
    }

    void audience()
    {
        auto targets = broadcaster.recipients(lobby, "Alice");
        check(
            targets.size() == 2 &&
                std::ranges::count(
                    targets,
                    bob,
                    &app::RoomBroadcaster::DeliveryTarget::connection
                ) == 1 &&
                std::ranges::count(
                    targets,
                    viewer,
                    &app::RoomBroadcaster::DeliveryTarget::connection
                ) == 1,
            "only Bob and Viewer should receive Alice's update"
        );
        const auto elsewhere = broadcaster.recipients(other);
        check(
            elsewhere.size() == 1 &&
                elsewhere.front().connection == outsider,
            "no exclusion should reach every online member"
        );
        check(attempts.empty(), "selection must not send");
    }

    void reconnect()
    {
        auto player = sessions.findById("Bob");
        const auto old = player->epoch();
        auto replacement = connect("Bob");
        auto watch = sessions.findById("Viewer");
        const auto now = session::PlayerSession::Clock::now();
        check(!player->disconnect(old, now), "stale close accepted");
        check(
            watch->disconnect(watch->epoch(), now),
            "viewer disconnect"
        );
        check(
            lobby.join("Missing", room::JoinAs::Spectator) ==
                room::RoomResult::Ok,
            "missing session fixture"
        );
        auto targets = broadcaster.recipients(lobby, "Alice");
        check(
            targets.size() == 1 &&
                targets.front().connection == replacement &&
                targets.front().epoch == player->epoch(),
            "use Bob's new connection, ignore offline or missing "
            "sessions"
        );
    }

    void publish()
    {
        auto result = broadcaster.publish(lobby, "Alice");
        check(
            result.queued == 2 && result.failed == 0 &&
                frames.size() == 2,
            "two state frames expected"
        );
        check(
            std::count(attempts.begin(), attempts.end(), bob) == 1 &&
                std::count(
                    attempts.begin(),
                    attempts.end(),
                    viewer
                ) == 1,
            "incorrect delivery targets"
        );
        check(frames[0] == frames[1], "public views differ");
        auto state = nlohmann::json::parse(frames.front());
        check(
            state == app::roomState(lobby, sessions) &&
                state.at("t") == "room.state" &&
                !state.contains("rid") &&
                frames[0].find("private-") == std::string::npos,
            "invalid public frame"
        );

        attempts.clear();
        frames.clear();
        check(lobby.leave("Alice") == room::RoomResult::Ok, "leave");
        auto after = broadcaster.publish(lobby);
        check(
            after.queued == 2 && frames.size() == 2 &&
                nlohmann::json::parse(frames.front())
                    .at("seats")
                    .at(1)
                    .is_null(),
            "leave must publish the new state"
        );
    }

    void rejectedView()
    {
        auto player = sessions.findById("Bob");
        const auto epoch = player->bind(bob, {.view = true});
        auto* stream = player->beginViewStream("r1", epoch);
        check(stream != nullptr, "missing stream");
        stream->commit(1);
        check(
            sessions.findById("Viewer")
                ->disconnect(1, session::PlayerSession::Clock::now()),
            "offline"
        );
        firstFailure = Failure::ReturnFalse;
        auto result = broadcaster.publish(lobby, "Alice");
        check(
            result.failed == 1 && !player->viewStream("r1", epoch),
            "failed stream survived"
        );
        (void)broadcaster.publish(lobby, "Alice");
        check(
            attempts.size() == 1,
            "failed stream downgraded to legacy"
        );
    }

    void queueFailure()
    {
        checkFailure(Failure::FullQueue);
        check(
            attempts.back()->tryEnqueue("next"),
            "healthy peer was closed"
        );
    }

    void queueRejected()
    {
        checkFailure(Failure::ReturnFalse);
    }

    void checkFailure(Failure failure)
    {
        firstFailure = failure;
        auto result = broadcaster.publish(lobby, "Alice");
        check(
            attempts.size() == 2 &&
                attempts.front() != attempts.back() &&
                frames.size() == 1 && result.queued == 1 &&
                result.failed == 1,
            "one rejected connection must not interrupt another"
        );
        check(
            lobby.size() == 3,
            "a queue error must not remove members"
        );
    }
};
} // namespace

int main(int argc, char** argv)
{
    struct Step
    {
        std::string_view id;
        const char* name;
        void (Fixture::*run)();
    };
    const Step steps[] = {
        {"1", "audience", &Fixture::audience},
        {"2", "reconnect", &Fixture::reconnect},
        {"3", "publish", &Fixture::publish},
        {"4", "queueFailure", &Fixture::queueFailure},
        {"5", "queueRejected", &Fixture::queueRejected},
        {"6", "rejectedView", &Fixture::rejectedView}};
    bool matched = false;
    for (const auto& step : steps)
    {
        if (argc > 1 && step.id != argv[1])
            continue;
        matched = true;
        try
        {
            Fixture f;
            (f.*step.run)();
            std::cout << "[PASS] " << step.id << " " << step.name
                      << '\n';
        }
        catch (const std::exception& error)
        {
            std::cerr << "[FAIL] " << step.id << " " << step.name
                      << " | " << error.what() << '\n';
            return 1;
        }
    }
    if (!matched)
        std::cerr << "Usage: broadcast_test [1-6]\n";
    return matched ? 0 : 2;
}
