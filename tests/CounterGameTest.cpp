#include "game/CounterGame.hpp"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace
{
using game::Change;
using game::CounterGame;
using game::Error;
using game::Result;

void check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

void expect(Result actual, Error error, Change change)
{
    check(actual.error == error, "unexpected error code");
    check(actual.change == change, "unexpected audience");
}

void addPair(CounterGame& game)
{
    expect(game.join("a"), Error::None, Change::None);
    expect(game.join("b"), Error::None, Change::None);
}

void join()
{
    CounterGame game(7, 2);
    addPair(game);
    expect(game.join("a"), Error::AlreadyJoined, Change::None);
    expect(game.join("c"), Error::Full, Change::None);
    const auto& s = game.state();
    check(
        s.round == 1 && s.roomId == 7 && s.players.size() == 2,
        "initial roster"
    );
    for (auto id : {"a", "b"})
    {
        const auto& p = s.players.at(id);
        check(
            p.counter == 0 && !p.ready && p.connected,
            "initial player state"
        );
    }
}

void increment()
{
    CounterGame game(7, 2);
    addPair(game);
    expect(
        game.increment("unknown", 1),
        Error::NotPlaying,
        Change::None
    );
    expect(game.increment("a", 2), Error::StaleRound, Change::None);
    expect(game.increment("a", 1), Error::None, Change::ActorOnly);
    expect(game.join("a"), Error::AlreadyJoined, Change::None);
    const auto& s = game.state();
    check(
        s.players.at("a").counter == 1 &&
            s.players.at("b").counter == 0 && s.players.size() == 2 &&
            s.round == 1,
        "increment affected another player or round"
    );
}

void ready()
{
    CounterGame game(7, 2);
    addPair(game);
    expect(
        game.setReady("unknown", 1, true),
        Error::NotPlaying,
        Change::None
    );
    expect(
        game.setReady("a", 1, true),
        Error::None,
        Change::ActorOnly
    );
    expect(game.setReady("a", 1, true), Error::None, Change::None);
    check(
        game.state().players.at("a").ready &&
            !game.state().players.at("b").ready,
        "ready is a value, not a toggle"
    );
    expect(
        game.setReady("a", 1, false),
        Error::None,
        Change::ActorOnly
    );
    check(!game.state().players.at("a").ready, "cancel");
    expect(
        game.setReady("a", 1, true),
        Error::None,
        Change::ActorOnly
    );
    expect(game.increment("a", 1), Error::None, Change::ActorOnly);
    check(
        !game.state().players.at("a").ready &&
            game.state().round == 1,
        "increment cancels ready"
    );
}

void advance()
{
    for (auto first : {std::string("a"), std::string("b")})
    {
        const auto second = first == "a" ? "b" : "a";
        CounterGame game(7, 2);
        addPair(game);
        expect(
            game.increment(first, 1),
            Error::None,
            Change::ActorOnly
        );
        expect(
            game.setReady(first, 1, true),
            Error::None,
            Change::ActorOnly
        );
        expect(
            game.setReady(second, 1, true),
            Error::None,
            Change::Everyone
        );
        expect(
            game.setReady(second, 1, true),
            Error::StaleRound,
            Change::None
        );
        expect(
            game.increment(first, 1),
            Error::StaleRound,
            Change::None
        );
        const auto& s = game.state();
        check(
            s.round == 2 && !s.players.at(first).ready &&
                !s.players.at(second).ready &&
                s.players.at(first).counter == 1,
            "one advance, clear readiness, preserve counter"
        );
    }
}

void reconnect()
{
    CounterGame game(7, 2);
    addPair(game);
    expect(game.increment("a", 1), Error::None, Change::ActorOnly);
    expect(
        game.setReady("a", 1, true),
        Error::None,
        Change::ActorOnly
    );
    expect(game.setConnected("a", false), Error::None, Change::None);
    expect(game.increment("a", 1), Error::Offline, Change::None);
    expect(game.setReady("a", 1, true), Error::Offline, Change::None);
    expect(game.increment("b", 1), Error::None, Change::ActorOnly);
    expect(
        game.setReady("b", 1, true),
        Error::None,
        Change::ActorOnly
    );
    const auto& s = game.state();
    check(
        !s.players.at("a").connected && !s.players.at("a").ready &&
            s.round == 1,
        "offline barrier"
    );
    expect(game.setConnected("a", true), Error::None, Change::None);
    check(
        s.players.at("a").connected &&
            s.players.at("a").counter == 1 && s.players.at("b").ready,
        "restore without changing peer"
    );
    expect(
        game.setReady("a", 1, true),
        Error::None,
        Change::Everyone
    );
    check(s.round == 2, "resumed advance");
}

void replace()
{
    CounterGame game(7, 2);
    addPair(game);
    expect(game.increment("a", 1), Error::None, Change::ActorOnly);
    expect(
        game.setReady("b", 1, true),
        Error::None,
        Change::ActorOnly
    );
    expect(game.leave("a"), Error::None, Change::Everyone);
    expect(game.leave("a"), Error::NotPlaying, Change::None);
    const auto& s = game.state();
    check(
        !s.players.contains("a") && !s.players.at("b").ready &&
            s.round == 2,
        "invalidate old round once"
    );
    expect(game.join("c"), Error::None, Change::None);
    check(
        s.players.at("c").counter == 0,
        "seat reuse leaked counter"
    );
    expect(
        game.setReady("b", 1, true),
        Error::StaleRound,
        Change::None
    );
}

void capacity()
{
    CounterGame game(7, 4);
    addPair(game);
    expect(
        game.setReady("a", 1, true),
        Error::None,
        Change::ActorOnly
    );
    expect(
        game.setReady("b", 1, true),
        Error::None,
        Change::ActorOnly
    );
    check(game.state().round == 1, "must wait for unoccupied seats");
    for (auto id : {"c", "d"})
        expect(game.join(id), Error::None, Change::None);
    expect(
        game.setReady("c", 1, true),
        Error::None,
        Change::ActorOnly
    );
    expect(
        game.setReady("d", 1, true),
        Error::None,
        Change::Everyone
    );
    check(game.state().round == 2, "four-player advance");
}
} // namespace

int main(int argc, char** argv)
{
    struct Step
    {
        std::string_view id;
        const char* name;
        void (*run)();
    };
    const Step steps[] = {
        {"1", "join", join},
        {"2", "increment", increment},
        {"3", "ready", ready},
        {"4", "advance", advance},
        {"5", "reconnect", reconnect},
        {"6", "replace", replace},
        {"7", "capacity", capacity}};
    bool matched = false;
    int failed = 0;
    for (const auto& step : steps)
    {
        if (argc > 1 && step.id != argv[1])
            continue;
        matched = true;
        try
        {
            step.run();
            std::cout << "[PASS] " << step.id << " " << step.name
                      << '\n';
        }
        catch (const std::exception& e)
        {
            ++failed;
            std::cerr << "[FAIL] " << step.id << " " << step.name
                      << " | " << e.what() << '\n';
        }
    }
    if (!matched)
    {
        std::cerr << "usage: counter_game_test [1-7]\n";
        return 2;
    }
    return failed ? 1 : 0;
}
