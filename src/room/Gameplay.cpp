#include "room/Gameplay.hpp"

#include <algorithm>

namespace gp
{
std::optional<Mode> parse_mode(std::string_view name)
{
    if (name == "counter")
        return Mode::counter;
    if (name == "garrison")
        return Mode::garrison;
    return {};
}

std::string_view mode_name(Mode mode)
{
    return mode == Mode::counter ? "counter" : "garrison";
}

std::optional<int> bounded_number(const nlohmann::json& request, const char* key, int maximum)
{
    const auto value = request.find(key);
    if (value == request.end())
        return {};
    if (value->is_number_unsigned())
    {
        const auto number = value->get<std::uint64_t>();
        if (number <= static_cast<std::uint64_t>(maximum))
            return static_cast<int>(number);
    }
    else if (value->is_number_integer())
    {
        const auto number = value->get<std::int64_t>();
        if (number >= 0 && number <= maximum)
            return static_cast<int>(number);
    }
    return {};
}

LaneResult simulate_lane(const LaneTask& task)
{
    return {task.round, task.id, task.lane, std::max(0, task.threat - task.guard)};
}

namespace
{
class Counter final : public Gameplay
{
    std::array<std::uint64_t, 2> count_{};
    std::array<bool, 2> ready_{};
    std::uint64_t round_ = 1;

public:
    Mode mode() const override { return Mode::counter; }
    std::uint64_t round() const override { return round_; }

    Json view(std::optional<Seat> player, Seat) const override
    {
        Json result{{"round", round_}};
        if (player)
            result["self"] = {{"count", count_[*player]}, {"ready", ready_[*player]}};
        return result;
    }

    GameplayEffect apply(Seat player, const Json& request, bool both_online,
                         const SubmitBattles&) override
    {
        if (request.at("op") == "counter.add")
        {
            ++count_[player];
            ready_[player] = false;
            return {{}, GameplayEffect::private_view};
        }
        if (request.at("op") != "ready")
            return {"bad_message"};
        if (ready_[player])
            return {};
        ready_[player] = true;
        if (both_online && ready_[0] && ready_[1])
        {
            ++round_;
            ready_ = {};
            return {{}, GameplayEffect::all_views, true};
        }
        return {{}, GameplayEffect::private_view};
    }

    void disconnect(Seat player) override { ready_[player] = false; }

    void remove(Seat player) override
    {
        count_[player] = 0;
        ready_ = {};
        ++round_;
    }
};

class Garrison final : public Gameplay
{
    enum class Phase { prepare, battle, defense, settled };
    static constexpr int budget = 5;
    static constexpr int max_support = 2;
    static constexpr int final_wave = 3;

    Phase phase_ = Phase::prepare;
    std::uint64_t round_ = 1, next_task_ = 0;
    int wave_ = 1, base_ = 3, damage_ = 0;
    std::array<int, 2> guard_{};
    std::array<bool, 2> ready_{};
    std::array<std::optional<int>, 2> support_{}, remaining_{};
    std::array<std::uint64_t, 2> expected_{};

    bool over() const { return base_ == 0 || (phase_ == Phase::settled && wave_ == final_wave); }
    int threat(Seat lane) const { return wave_ + 2 + static_cast<int>(lane); }

    std::string_view phase_name() const
    {
        switch (phase_)
        {
        case Phase::prepare: return "prepare";
        case Phase::battle: return "battle";
        case Phase::defense: return "defense";
        case Phase::settled: return "settled";
        }
        return {};
    }

    void begin_round()
    {
        ++round_;
        phase_ = Phase::prepare;
        guard_ = {};
        ready_ = {};
        support_ = {};
        remaining_ = {};
        expected_ = {};
        damage_ = 0;
    }

    GameplayEffect ready(Seat player, bool both_online, const SubmitBattles& submit)
    {
        if (phase_ != Phase::prepare && phase_ != Phase::settled)
            return {"wrong_phase"};
        if (ready_[player])
            return {};
        ready_[player] = true;
        if (!both_online || !ready_[1 - player])
            return {{}, GameplayEffect::private_view};

        if (phase_ == Phase::settled)
        {
            ++wave_;
            begin_round();
            return {{}, GameplayEffect::all_views};
        }

        const std::array<LaneTask, 2> tasks{{
            {round_, ++next_task_, 0, threat(0), guard_[0]},
            {round_, ++next_task_, 1, threat(1), guard_[1]}
        }};
        if (!submit || !submit(tasks))
        {
            ready_[player] = false;
            return {"busy"};
        }
        expected_ = {tasks[0].id, tasks[1].id};
        ready_ = {};
        phase_ = Phase::battle;
        return {{}, GameplayEffect::all_views};
    }

    GameplayEffect defend(Seat player, const Json& request)
    {
        if (phase_ != Phase::defense)
            return {"wrong_phase"};
        if (support_[player])
            return {"already_committed"};
        const int maximum = std::min(max_support, budget - guard_[player]);
        const auto amount = bounded_number(request, "amount", maximum);
        if (!amount)
            return {"bad_message"};

        support_[player] = *amount;
        if (!support_[1 - player])
            return {{}, GameplayEffect::private_view};

        damage_ = std::min(base_, std::max(0, *remaining_[0] + *remaining_[1] -
                                              *support_[0] - *support_[1]));
        base_ -= damage_;
        phase_ = Phase::settled;
        return {{}, GameplayEffect::all_views};
    }

public:
    Mode mode() const override { return Mode::garrison; }
    std::uint64_t round() const override { return round_; }

    Json view(std::optional<Seat> player, Seat watched_lane) const override
    {
        const Seat lane = player.value_or(watched_lane);
        Json route{{"id", lane}, {"threat", threat(lane)}};
        if (remaining_[lane])
            route["remaining"] = *remaining_[lane];

        Json result{{"mode", "garrison"}, {"round", round_}, {"wave", wave_},
                    {"total_waves", final_wave}, {"phase", phase_name()},
                    {"base", base_}, {"lane", std::move(route)}};
        if (phase_ == Phase::settled)
        {
            result["damage"] = damage_;
            result["outcome"] = base_ == 0 ? "lost" : wave_ == final_wave ? "won" : "ongoing";
        }
        if (player)
        {
            const int reserve = budget - guard_[lane];
            Json own{{"guard", guard_[lane]}, {"reserve", reserve}, {"budget", budget},
                     {"support_limit", std::min(max_support, reserve)}, {"ready", ready_[lane]}};
            if (support_[lane])
                own["support"] = *support_[lane];
            result["self"] = std::move(own);
            if (phase_ == Phase::defense)
                result["total_remaining"] = *remaining_[0] + *remaining_[1];
        }
        return result;
    }

    GameplayEffect apply(Seat player, const Json& request, bool both_online,
                         const SubmitBattles& submit) override
    {
        if (over())
            return {"game_over"};
        const auto& op = request.at("op");
        if (op == "ready")
            return ready(player, both_online, submit);
        if (op == "defense.commit")
            return defend(player, request);
        if (op != "guard.set")
            return {"bad_message"};
        if (phase_ != Phase::prepare)
            return {"wrong_phase"};
        const auto guard = bounded_number(request, "amount", budget);
        if (!guard)
            return {"bad_message"};
        guard_[player] = *guard;
        ready_[player] = false;
        return {{}, GameplayEffect::private_view};
    }

    BattleProgress complete(const LaneResult& result) override
    {
        if (phase_ != Phase::battle || result.round != round_ ||
            result.lane >= expected_.size() || expected_[result.lane] != result.id ||
            remaining_[result.lane].has_value() ||
            result.remaining < 0 || result.remaining > threat(result.lane))
            return BattleProgress::ignored;
        remaining_[result.lane] = result.remaining;
        if (remaining_[0] && remaining_[1])
        {
            phase_ = Phase::defense;
            return BattleProgress::phase;
        }
        return BattleProgress::lane;
    }

    void disconnect(Seat player) override { ready_[player] = false; }

    void remove(Seat player) override
    {
        if (over())
        {
            // A replacement must not inherit the departed player's choices.
            guard_[player] = 0;
            ready_[player] = false;
            support_[player].reset();
            return;
        }
        if (phase_ == Phase::settled)
            ++wave_;
        begin_round();
    }
};
} // namespace

std::unique_ptr<Gameplay> make_gameplay(Mode mode)
{
    if (mode == Mode::garrison)
        return std::make_unique<Garrison>();
    return std::make_unique<Counter>();
}
} // namespace gp
