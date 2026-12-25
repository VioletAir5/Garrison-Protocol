#include "game/Garrison.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <utility>

namespace game
{
const Spec& spec(Tower tower)
{
    return Arsenal.at(static_cast<std::size_t>(tower));
}

Garrison::Garrison(std::uint32_t seed, std::size_t capacity)
    : m_hp(0)
{
    if (!capacity || capacity > 4)
        throw std::invalid_argument("garrison capacity");
    m_hp = 5 * static_cast<int>(capacity);
    m_lines.resize(capacity);
    m_history.reserve(Waves.size());
    for (std::uint32_t i = 0; i < capacity; ++i)
        m_rng.push_back(seed ^ ((i + 1) * 0x9e3779b9u));
}

Wave Garrison::currentWave() const
{
    auto wave = Waves.at(m_round - 1);
    // Larger teams share more relay guns. Only scale the final wave,
    // using the original seat count even if someone later leaves.
    if (m_round == static_cast<int>(Waves.size()))
    {
        const int extra = static_cast<int>(m_lines.size()) - 1;
        wave.hp += 9 * extra;
        wave.bossHp += 18 * extra;
    }
    return wave;
}

void Garrison::deal(std::size_t seat)
{
    // Independent streams: a teammate's reroll cannot change your
    // shop.
    auto& rng = m_rng.at(seat);
    for (auto& offer : m_lines.at(seat)->offers)
    {
        rng = rng * 1664525u + 1013904223u;
        offer = static_cast<Tower>(rng >> 30);
    }
}

bool Garrison::join(std::size_t seat)
{
    if (seat >= m_lines.size() || m_lines[seat] ||
        m_phase != Phase::Prep || !m_history.empty())
        return false;
    auto& line = m_lines[seat].emplace();
    // All players can try a known opening, later offers use their own
    // stream.
    line.offers = {Tower::Bolt, Tower::Frost, Tower::Rail};
    return true;
}

void Garrison::leave(std::size_t seat)
{
    if (seat >= m_lines.size() || !m_lines[seat])
        return;
    m_lines[seat].reset();
    if (m_phase != Phase::Prep)
        return;
    if (!m_history.empty())
        m_phase = Phase::Aborted;
    for (auto& line : m_lines)
        if (line)
            line->ready = false;
}

void Garrison::presence(std::size_t seat, bool connected)
{
    auto& line = m_lines.at(seat);
    if (!line)
        return;
    line->connected = connected;
    if (!connected)
        line->ready = false;
}

Outcome Garrison::apply(std::size_t seat, const Order& order)
{
    using enum Outcome;
    if (seat >= m_lines.size() || !m_lines[seat])
        return BadSeat;
    if (m_phase != Phase::Prep)
        return Over;
    if (order.round != static_cast<std::uint64_t>(m_round))
        return StaleRound;
    auto& line = *m_lines[seat];
    if (!line.connected)
        return Offline;
    if (line.ready && order.action != Action::Ready)
        return Locked;

    auto slot = [](int i) { return i >= 0 && i < Line::Slots; };
    switch (order.action)
    {
    case Action::Buy:
    {
        if (order.from < 0 ||
            order.from >= static_cast<int>(line.offers.size()))
            return BadSlot;
        auto& offer = line.offers[order.from];
        if (!offer)
            return Empty;
        const int cost = spec(*offer).cost;
        if (line.gold < cost)
            return Poor;
        auto free = std::find(
            line.slots.begin() + Line::Bench,
            line.slots.end(),
            std::nullopt
        );
        if (free == line.slots.end())
            return Full;
        free->emplace(Unit{*offer});
        line.gold -= cost;
        offer.reset();
        return Private;
    }
    case Action::Move:
    {
        if (!slot(order.from) || !slot(order.to) ||
            order.from == order.to)
            return BadSlot;
        auto& src = line.slots[order.from];
        auto& dst = line.slots[order.to];
        if (!src)
            return Empty;
        if (src == dst && src->tier < 3)
        {
            ++dst->tier;
            src.reset();
        }
        else
            std::swap(src, dst);
        return Private;
    }
    case Action::Sell:
    {
        if (!slot(order.from))
            return BadSlot;
        auto& src = line.slots[order.from];
        if (!src)
            return Empty;
        line.gold += (spec(src->kind).cost * (1 << (src->tier - 1))) /
                     2;
        src.reset();
        return Private;
    }
    case Action::Reroll:
        if (line.gold < 1)
            return Poor;
        --line.gold;
        deal(seat);
        line.frozen = false;
        return Private;
    case Action::Freeze:
        if (line.frozen == order.value)
            return NoChange;
        line.frozen = order.value;
        return Private;
    case Action::Ready:
        if (line.ready == order.value)
            return NoChange;
        line.ready = order.value;
        if (std::all_of(
                m_lines.begin(),
                m_lines.end(),
                [](const auto& l)
                { return l && l->connected && l->ready; }
            ))
            resolve();
        return Team;
    }
    throw std::logic_error("unknown action");
}

namespace
{
struct Enemy
{
    std::size_t lane;
    int spawn;
    int hp;
    int armor;
    int damage;
    int position = 0;
    int slowed = 0;
    bool escaped = false;
};

struct Gun
{
    Unit unit;
    int center;
    int cooldown = 0;
};

// Parallel lanes are simulated separately. A bounded number of
// enemies, a fixed path and half-speed as the slowest speed bound the
// tick count.
int fight(
    std::vector<Enemy>& enemies, std::vector<Gun>& guns, int length
)
{
    if (enemies.empty())
        return 0;
    const int limit = enemies.back().spawn + length * 2 + 1;
    for (int tick = 0; tick < limit; ++tick)
    {
        auto alive = [tick](const Enemy& e)
        { return e.spawn <= tick && e.hp > 0 && !e.escaped; };
        for (auto& gun : guns)
        {
            if (gun.cooldown > 0)
            {
                --gun.cooldown;
                continue;
            }
            const auto& weapon = spec(gun.unit.kind);
            Enemy* target = nullptr;
            // Stable scan breaks position ties by spawn order.
            for (auto& e : enemies)
                if (alive(e) &&
                    std::abs(e.position - gun.center) <=
                        weapon.reach &&
                    (!target || e.position > target->position))
                    target = &e;
            if (!target)
                continue;
            const int power = weapon.damage *
                              (1 << (gun.unit.tier - 1));
            const auto kind = gun.unit.kind;
            for (auto& e : enemies)
            {
                if (!alive(e))
                    continue;
                if (&e != target &&
                    (kind != Tower::Mortar ||
                     std::abs(e.position - target->position) > 2))
                    continue;
                e.hp -= std::max(
                    1,
                    power - (kind == Tower::Rail ? 0 : e.armor)
                );
                if (kind == Tower::Frost)
                    e.slowed = 4;
            }
            gun.cooldown = weapon.period - 1;
        }
        for (auto& e : enemies)
        {
            if (!alive(e))
                continue;
            if (!e.slowed || tick % 2 == 1)
                ++e.position;
            if (e.slowed > 0)
                --e.slowed;
            e.escaped = e.position >= length;
        }
        if (std::none_of(
                enemies.begin(),
                enemies.end(),
                [](const Enemy& e) { return e.hp > 0 && !e.escaped; }
            ))
            return tick + 1;
    }
    throw std::logic_error("wave exceeded movement bound");
}
} // namespace

void Garrison::resolve()
{
    const auto wave = currentWave();
    Report report{
        m_round,
        m_hp,
        m_hp,
        std::vector<LaneReport>(m_lines.size())};
    std::vector<Enemy> leaks;
    std::vector<Gun> relay;

    for (std::size_t seat = 0; seat < m_lines.size(); ++seat)
    {
        const auto& line = *m_lines[seat];
        std::vector<Gun> guns;
        for (int i = 0; i < Line::Relay; ++i)
            if (line.slots[i])
                guns.push_back({*line.slots[i], 1 + i * 3});
        if (line.slots[Line::Relay])
            relay.push_back({*line.slots[Line::Relay], 3});

        std::vector<Enemy> enemies;
        for (int i = 0; i < wave.enemies; ++i)
        {
            const bool boss = wave.bossHp && i == wave.enemies - 1;
            enemies.push_back(
                {seat,
                 i * 3,
                 boss ? wave.bossHp : wave.hp,
                 wave.armor,
                 boss ? 3 : 1}
            );
        }
        report.localTicks = std::max(
            report.localTicks,
            fight(enemies, guns, 12)
        );
        for (const auto& e : enemies)
        {
            if (!e.escaped)
                ++report.lanes[seat].localKills;
            else
                leaks.push_back(
                    {seat,
                     static_cast<int>(leaks.size()),
                     e.hp,
                     e.armor,
                     e.damage}
                );
        }
    }

    report.relayTicks = fight(leaks, relay, 7);
    for (const auto& e : leaks)
    {
        if (e.escaped)
        {
            report.lanes[e.lane].damage += e.damage;
            report.hpAfter = std::max(0, report.hpAfter - e.damage);
        }
        else
            ++report.lanes[e.lane].saved;
    }
    m_hp = report.hpAfter;
    m_history.push_back(std::move(report));
    if (!m_hp)
        m_phase = Phase::Lost;
    else if (m_round == static_cast<int>(Waves.size()))
        m_phase = Phase::Won;
    else
        ++m_round;
    for (std::size_t seat = 0; seat < m_lines.size(); ++seat)
    {
        auto& line = *m_lines[seat];
        line.ready = false;
        if (m_phase == Phase::Prep)
        {
            line.gold += 6 + (m_history.back().lanes[seat].damage == 0
                                  ? 1
                                  : 0);
            if (!line.frozen)
                deal(seat);
            line.frozen = false;
        }
    }
}
} // namespace game
