#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

#include <nlohmann/json.hpp>

namespace gp
{
enum class Mode { counter, garrison };
using Seat = std::size_t;

std::optional<Mode> parse_mode(std::string_view name);
std::string_view mode_name(Mode mode);
std::optional<int> bounded_number(const nlohmann::json& request, const char* key, int maximum);

struct LaneTask
{
    std::uint64_t round, id;
    Seat lane;
    int threat, guard;
};

struct LaneResult
{
    std::uint64_t round, id;
    Seat lane;
    int remaining;
};

LaneResult simulate_lane(const LaneTask& task);
using SubmitBattles = std::function<bool(const std::array<LaneTask, 2>&)>;

struct GameplayEffect
{
    enum Views { unchanged, private_view, all_views };
    std::string_view error;
    Views views = unchanged;
    bool round_advanced = false;
};

enum class BattleProgress { ignored, lane, phase };

class Gameplay
{
public:
    using Json = nlohmann::json;
    virtual ~Gameplay() = default;

    virtual Mode mode() const = 0;
    virtual std::uint64_t round() const = 0;
    virtual Json view(std::optional<Seat> player, Seat watched_lane) const = 0;
    virtual GameplayEffect apply(Seat player, const Json& request, bool both_online,
                                 const SubmitBattles& submit) = 0;
    virtual void disconnect(Seat player) = 0;
    virtual void remove(Seat player) = 0;
    virtual BattleProgress complete(const LaneResult&) { return BattleProgress::ignored; }
};

std::unique_ptr<Gameplay> make_gameplay(Mode mode);
} // namespace gp
