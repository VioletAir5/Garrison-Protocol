#include "game/Garrison.hpp"

#include <iostream>
#include <stdexcept>

namespace
{
using namespace game;
using enum Action;

void check(bool value, const char* reason)
{
    if (!value)
        throw std::runtime_error(reason);
}

Outcome
act(Garrison& game,
    std::size_t seat,
    Action action,
    int from = -1,
    int to = -1,
    bool value = true)
{
    return game.apply(
        seat,
        {action,
         static_cast<std::uint64_t>(game.round()),
         from,
         to,
         value}
    );
}

void buy(Garrison& game, std::size_t seat, int offer, int to)
{
    check(act(game, seat, Buy, offer) == Outcome::Private, "buy");
    check(act(game, seat, Move, 5, to) == Outcome::Private, "deploy");
}

void economy()
{
    Garrison game(77, 1);
    check(game.join(0) && !game.join(0), "duplicate");
    const auto& line = *game.lines()[0];
    const auto before = line;
    check(
        act(game, 0, Buy, 3) == Outcome::BadSlot &&
            act(game, 0, Move, 8, 1) == Outcome::Empty &&
            act(game, 0, Sell, -1) == Outcome::BadSlot &&
            act(game, 0, Move, 2, 9) == Outcome::BadSlot &&
            line == before,
        "illegal mutation"
    );
    buy(game, 0, 0, 0);
    check(act(game, 0, Buy, 0) == Outcome::Empty, "empty offer");
    buy(game, 0, 2, 1);
    check(
        act(game, 0, Move, 0, 1) == Outcome::Private &&
            line.slots[0]->kind == Tower::Rail,
        "swap"
    );
    check(
        act(game, 0, Sell, 0) == Outcome::Private && line.gold == 5,
        "refund"
    );
    while (line.gold)
        (void)act(game, 0, Reroll);
    const auto broke = line;
    check(
        act(game, 0, Reroll) == Outcome::Poor &&
            act(game, 0, Buy, 0) == Outcome::Poor && line == broke,
        "poor"
    );
}

void inventory()
{
    bool merged = false;
    bool full = false;
    for (unsigned seed = 1; seed <= 16; ++seed)
    {
        Garrison g(seed, 1);
        check(g.join(0), "join inventory");
        buy(g, 0, 0, 1);
        (void)act(g, 0, Reroll);
        for (int i = 0; i < 3; ++i)
            if (g.lines()[0]->offers[i] == Tower::Bolt)
            {
                buy(g, 0, i, 1);
                check(
                    g.lines()[0]->slots[1]->tier == 2 &&
                        !g.lines()[0]->slots[5],
                    "merge did not consume source"
                );
                merged = true;
                break;
            }
        Garrison bench(seed, 1);
        check(bench.join(0), "bench join");
        for (int i = 0; i < 3; ++i)
            check(
                act(bench, 0, Buy, i) == Outcome::Private,
                "bench buy"
            );
        (void)act(bench, 0, Ready);
        (void)act(bench, 0, Buy, 0);
        const auto before = *bench.lines()[0];
        const auto result = act(bench, 0, Buy, 1);
        check(
            before == *bench.lines()[0],
            "full or poor purchase mutated inventory"
        );
        if (result == Outcome::Full)
            full = true;
    }
    check(full && merged, "missing deterministic inventory scenario");
}

void outcome()
{
    Garrison empty(2, 1);
    check(empty.join(0), "solo");
    (void)act(empty, 0, Ready);
    check(empty.hp() == 1 && empty.round() == 2, "first leak");
    check(empty.apply(0, {Ready, 1}) == Outcome::StaleRound, "stale");
    (void)act(empty, 0, Ready);
    check(
        empty.phase() == Phase::Lost && empty.hp() == 0 &&
            act(empty, 0, Buy, 0) == Outcome::Over &&
            empty.history().size() == 2,
        "loss"
    );
}

void cooperation()
{
    Garrison team(3, 2);
    check(team.join(0), "first join");
    buy(team, 0, 2, 4);
    (void)act(team, 0, Freeze, -1, -1, true);
    const auto frozen = team.lines()[0]->offers;
    (void)act(team, 0, Ready);
    check(
        team.round() == 1 && act(team, 0, Buy, 0) == Outcome::Locked,
        "barrier"
    );
    check(team.join(1), "second join");
    team.presence(0, false);
    check(act(team, 0, Ready) == Outcome::Offline, "disconnect");
    (void)act(team, 1, Ready);
    check(team.round() == 1, "offline barrier");
    team.presence(0, true);
    (void)act(team, 0, Ready);
    const auto& r = team.history().at(0);
    check(
        team.round() == 2 && r.relayTicks > 0 &&
            r.lanes[0].saved + r.lanes[1].saved > 0 &&
            team.hp() > 2 && team.lines()[0]->offers == frozen &&
            !team.lines()[0]->frozen,
        "relay"
    );
    team.leave(1);
    check(
        team.phase() == Phase::Aborted && !team.join(1),
        "late replacement"
    );
}

Garrison campaign(std::uint32_t seed, std::size_t size)
{
    Garrison game(seed, size);
    for (std::size_t s = 0; s < size; ++s)
    {
        check(game.join(s), "join");
        buy(game, s, 0, 1);
        buy(game, s, 1, 2);
        buy(game, s, 2, 3);
    }
    for (int round = 1; round <= 6 && game.phase() == Phase::Prep;
         ++round)
    {
        for (std::size_t s = 0; s < size; ++s)
        {
            const auto& line = *game.lines()[s];
            for (int offer = 0; offer < 3; ++offer)
            {
                if (!line.offers[offer] ||
                    line.gold < spec(*line.offers[offer]).cost)
                    continue;
                int dst = -1;
                for (int slot = 0; slot < 5; ++slot)
                {
                    if (!line.slots[slot])
                        dst = slot;
                    else if (line.slots[slot]->tier == 1 &&
                             line.slots[slot]->kind == line.offers[offer])
                    {
                        dst = slot;
                        break;
                    }
                }
                if (dst >= 0)
                    buy(game, s, offer, dst);
            }
            (void)act(game, s, Ready);
        }
        check(
            game.history().size() == static_cast<std::size_t>(round),
            "exactly once"
        );
    }
    return game;
}
} // namespace
int main()
{
    try
    {
        economy();
        inventory();
        cooperation();
        outcome();
        int wins = 0;
        std::array<int, 4> bySize{};
        for (unsigned seed = 1; seed <= 64; ++seed)
            for (unsigned n = 1; n <= 4; ++n)
            {
                auto a = campaign(seed, n);
                auto b = campaign(seed, n);
                check(
                    a.history() == b.history() &&
                        a.lines() == b.lines(),
                    "non-deterministic run"
                );
                if (a.phase() == Phase::Won)
                {
                    ++wins;
                    ++bySize[n - 1];
                    const auto wave = a.currentWave();
                    check(wave.hp == 30 + 9 * (static_cast<int>(n) - 1) &&
                              wave.bossHp == 2 * wave.hp - 2,
                          "final wave preview");
                }
                if (seed == 1)
                    std::cout << n << " seats, remaining " << a.hp()
                              << '\n';
            }
        std::cout << wins << " wins / 256 scripted campaigns\n";
        for (std::size_t i = 0; i < bySize.size(); ++i)
        {
            std::cout << i + 1 << " seats: " << bySize[i]
                      << " wins / 64 samples" << '\n';
            check(bySize[i] > 0, "no winning strategy for seat count");
        }
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
