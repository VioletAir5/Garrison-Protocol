#include "app/RoomState.hpp"

#include <stdexcept>
#include <utility>

#include "app/MessageContext.hpp"
#include "app/ViewBuilder.hpp"
#include "room/room.hpp"
#include "session/SessionManager.hpp"

namespace app
{
using Json = nlohmann::json;

std::string instanceId(const room::Room& room)
{
    return "r" + std::to_string(room.id());
}

void stampView(
    Json& frame, const session::ViewStream& stream, bool snapshotEnd
)
{
    if (stream.nextSeq() > session::ViewStream::MaxSeq)
        throw std::overflow_error("view sequence exhausted");
    auto& gp = frame["gp"];
    gp["roomId"] = stream.roomId();
    gp["stream"] = stream.id();
    gp["seq"] = stream.nextSeq();
    if (snapshotEnd)
        gp["snapshotEnd"] = true;
}

void pushRoomSnapshot(
    MessageContext& ctx,
    const room::Room& room,
    const session::SessionManager& sessions,
    const game::CounterState* game
)
{
    const auto& peer = ctx.session();
    const auto player = peer.player.lock();
    if (!player || !player->isCurrent(peer.epoch))
        throw std::logic_error("snapshot binding lost");
    auto frames = snapshotViews(room, sessions, *player, game);
    if (frames.empty())
        throw std::logic_error("snapshot requires membership");
    if (!player->capabilities().view)
        return ctx.push(std::move(frames.front()));

    auto* stream = player->beginViewStream(
        instanceId(room),
        peer.epoch
    );
    if (!stream)
        throw std::logic_error("view binding lost");

    // Stage the complete batch on the current IO thread. The router
    // emits welcome/ok first. A failed send tears down this binding.
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const auto seq = stream->nextSeq();
        stampView(frames[i], *stream, i + 1 == frames.size());
        ctx.push(std::move(frames[i]));
        stream->commit(seq);
    }
}

// Public room metadata only. Never serialize a PlayerSession or
// Participant directly. The spectator count keeps the frame bounded.
Json roomState(
    const room::Room& room, const session::SessionManager& sessions
)
{
    Json seats = Json::array();
    for (std::size_t i = 0; i < room.capacity(); ++i)
        seats.push_back(nullptr);

    std::size_t spectators = 0;
    for (const auto& [id, member] : room.members())
    {
        const auto* participant = member.participant();
        if (!participant)
        {
            ++spectators;
            continue;
        }
        auto player = sessions.findById(id);
        seats.at(participant->seat) = {
            {"seat", participant->seat},
            {"playerId", id},
            {"name", player ? player->name() : ""},
            {"connected", player && player->connection()}};
    }
    return {
        {"t", "room.state"},
        {"code", room.code()},
        {"mode", room.match() ? "garrison" : "coop"},
        {"seats", std::move(seats)},
        {"spectatorCount", spectators}};
}
} // namespace app
