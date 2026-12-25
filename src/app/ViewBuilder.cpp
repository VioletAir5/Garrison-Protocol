#include "app/ViewBuilder.hpp"

#include <iterator>

#include "app/GarrisonViews.hpp"
#include "app/RoomState.hpp"
#include "room/room.hpp"

namespace app
{
ViewFrames gameViews(
    const room::Room& room,
    const session::PlayerSession& viewer,
    const game::CounterState& state,
    game::Change change,
    const std::string& actor
)
{
    const auto caps = viewer.capabilities();
    const auto& id = viewer.playerId();
    const auto* member = room.findMember(id);
    if (!member || state.roomId != room.id() || !caps.view ||
        change == game::Change::None)
        return {};

    ViewFrames frames;
    if (change == game::Change::Everyone)
        frames.push_back(
            {{"t", "m.public"},
             {"phase", "PREP"},
             {"round", state.round}}
        );
    else if (actor != id)
        return {};

    // The actor selects the audience. Only the authenticated viewer
    // selects which private row can be read.
    if (!member->participant() || !caps.commands || !caps.counter)
        return frames;
    const auto own = state.players.find(id);
    if (own == state.players.end())
        return frames;
    frames.push_back(
        {{"t", "m.private"},
         {"playerId", id},
         {"round", state.round},
         {"ready", own->second.ready},
         {"gp", {{"counter", own->second.counter}}}}
    );
    return frames;
}

ViewFrames snapshotViews(
    const room::Room& room,
    const session::SessionManager& sessions,
    const session::PlayerSession& viewer,
    const game::CounterState* game
)
{
    if (!room.contains(viewer.playerId()))
        return {};
    ViewFrames frames{roomState(room, sessions)};
    if (room.match())
    {
        for (auto& frame :
             garrisonViews(room, viewer, Audience::Both))
            frames.push_back(std::move(frame));
    }
    else if (game)
    {
        auto more = gameViews(
            room,
            viewer,
            *game,
            game::Change::Everyone,
            {}
        );
        frames.insert(
            frames.end(),
            std::make_move_iterator(more.begin()),
            std::make_move_iterator(more.end())
        );
    }
    return frames;
}
} // namespace app
