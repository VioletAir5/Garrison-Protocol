#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace game
{
enum class Tower
{
    Bolt,
    Mortar,
    Frost,
    Rail
};
struct Spec
{
    const char* key;
    int cost;
    int damage;
    int period;
    int reach;
};
inline constexpr std::array<Spec, 4> Arsenal{
    {{"bolt", 2, 2, 1, 2},
     {"mortar", 4, 5, 3, 3},
     {"frost", 3, 2, 2, 3},
     {"rail", 4, 6, 3, 4}}};
const Spec& spec(Tower tower);

struct Unit
{
    Tower kind;
    int tier = 1;
    bool operator==(const Unit&) const = default;
};

struct Line
{
    static constexpr int Relay = 4;
    static constexpr int Bench = 5;
    static constexpr int Slots = 9;
    bool connected = true;
    bool ready = false;
    bool frozen = false;
    int gold = 9;
    std::array<std::optional<Tower>, 3> offers{};
    std::array<std::optional<Unit>, Slots> slots{};
    bool operator==(const Line&) const = default;
};

struct Wave
{
    int enemies;
    int hp;
    int armor;
    int bossHp;
};
inline constexpr std::array<Wave, 6> Waves{
    {{4, 8, 0, 0},
     {5, 12, 0, 0},
     {6, 14, 1, 24},
     {7, 21, 1, 0},
     {8, 28, 1, 0},
     {9, 30, 2, 58}}};

struct LaneReport
{
    int localKills = 0;
    int saved = 0;
    int damage = 0;
    bool operator==(const LaneReport&) const = default;
};

struct Report
{
    int round;
    int hpBefore;
    int hpAfter;
    std::vector<LaneReport> lanes;
    int localTicks = 0;
    int relayTicks = 0;
    bool operator==(const Report&) const = default;
};

enum class Phase
{
    Prep,
    Won,
    Lost,
    Aborted
};
enum class Action
{
    Buy,
    Move,
    Sell,
    Reroll,
    Freeze,
    Ready
};
struct Order
{
    Action action;
    std::uint64_t round;
    int from = -1;
    int to = -1;
    bool value = false;
};
enum class Outcome
{
    Private,
    Team,
    NoChange,
    BadSeat,
    Offline,
    Over,
    StaleRound,
    Locked,
    BadSlot,
    Empty,
    Poor,
    Full
};

// One bounded, synchronous state machine. The room maps identity to
// seat. The game never accepts player IDs, gold or damage from a
// client.
class Garrison
{
public:
    Garrison(std::uint32_t seed, std::size_t capacity);
    [[nodiscard]] bool join(std::size_t seat);
    void leave(std::size_t seat);
    void presence(std::size_t seat, bool connected);
    [[nodiscard]] Outcome apply(std::size_t seat, const Order& order);
    [[nodiscard]] Phase phase() const
    {
        return m_phase;
    }
    [[nodiscard]] Wave currentWave() const;
    [[nodiscard]] int round() const
    {
        return m_round;
    }
    [[nodiscard]] int hp() const
    {
        return m_hp;
    }
    [[nodiscard]] const auto& lines() const
    {
        return m_lines;
    }
    [[nodiscard]] const auto& history() const
    {
        return m_history;
    }

private:
    void deal(std::size_t seat);
    void resolve();
    Phase m_phase{Phase::Prep};
    int m_round{1};
    int m_hp;
    std::vector<std::optional<Line>> m_lines;
    std::vector<std::uint32_t> m_rng;
    std::vector<Report> m_history;
};
} // namespace game
