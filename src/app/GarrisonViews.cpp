#include "app/GarrisonViews.hpp"

#include <stdexcept>
#include <utility>

#include "room/room.hpp"

namespace app
{
namespace
{
using Json = nlohmann::json;
const char* phaseName(game::Phase phase)
{
    switch (phase)
    {
    case game::Phase::Prep:
        return "PREP";
    case game::Phase::Won:
        return "WON";
    case game::Phase::Lost:
        return "LOST";
    case game::Phase::Aborted:
        return "ABORTED";
    }
    throw std::logic_error("unknown match phase");
}

Json teamView(const game::Garrison& match)
{
    auto history = Json::array();
    for (const auto& report : match.history())
    {
        auto lanes = Json::array();
        for (const auto& lane : report.lanes)
            lanes.push_back(
                {{"kills", lane.localKills},
                 {"saved", lane.saved},
                 {"damage", lane.damage}}
            );
        history.push_back(
            {{"round", report.round},
             {"before", report.hpBefore},
             {"after", report.hpAfter},
             {"lanes", std::move(lanes)},
             {"laneTicks", report.localTicks},
             {"relayTicks", report.relayTicks}}
        );
    }
    const auto& wave = game::Waves.at(match.round() - 1);
    int ready = 0;
    for (const auto& line : match.lines())
        if (line && line->ready)
            ++ready;
    return {
        {"t", "m.public"},
        {"phase", phaseName(match.phase())},
        {"round", match.round()},
        {"rounds", game::Waves.size()},
        {"hp", match.hp()},
        {"maxHp", 5 * match.lines().size()},
        {"readyCount", ready},
        {"history", std::move(history)},
        {"wave",
         {{"enemies", wave.enemies},
          {"hp", wave.hp},
          {"armor", wave.armor},
          {"bossHp", wave.bossHp}}}};
}

Json ownView(
    const game::Garrison& match,
    const room::PlayerId& id,
    const game::Line& line
)
{
    auto units = Json::array();
    for (const auto& unit : line.slots)
    {
        if (unit)
            units.push_back(
                {{"kind", game::spec(unit->kind).key},
                 {"tier", unit->tier}}
            );
        else
            units.push_back(nullptr);
    }
    auto offers = Json::array();
    for (const auto& offer : line.offers)
    {
        if (offer)
            offers.push_back(game::spec(*offer).key);
        else
            offers.push_back(nullptr);
    }
    auto arsenal = Json::object();
    for (const auto& item : game::Arsenal)
        arsenal[item.key] = {
            {"cost", item.cost},
            {"damage", item.damage},
            {"period", item.period},
            {"reach", item.reach}};
    return {
        {"t", "m.private"},
        {"playerId", id},
        {"round", match.round()},
        {"gold", line.gold},
        {"ready", line.ready},
        {"frozen", line.frozen},
        {"offers", std::move(offers)},
        {"slots", std::move(units)},
        {"arsenal", std::move(arsenal)}};
}
} // namespace

ViewFrames garrisonViews(
    const room::Room& room,
    const session::PlayerSession& viewer,
    Audience audience
)
{
    const auto* match = room.match();
    const auto* member = room.findMember(viewer.playerId());
    const auto caps = viewer.capabilities();
    if (!match || !member || !caps.garrison || !caps.commands ||
        !caps.view)
        return {};
    ViewFrames result;
    if (audience != Audience::Private)
        result.push_back(teamView(*match));
    if (audience != Audience::Public && member->participant())
    {
        const auto& line = match->lines().at(
            member->participant()->seat
        );
        if (line)
            result.push_back(ownView(*match, viewer.playerId(), *line)
            );
    }
    return result;
}
} // namespace app
