#include "app/RoomState.hpp"

#include <stdexcept>
#include <utility>

#include "app/MessageContext.hpp"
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
    const session::SessionManager& sessions
)
{
    auto frame = roomState(room, sessions);
    const auto& peer = ctx.session();
    if (!peer.capabilities().view)
        return ctx.push(std::move(frame));

    auto player = peer.player.lock();
    auto* stream = player ? player->beginViewStream(
                                instanceId(room),
                                peer.epoch
                            )
                          : nullptr;
    if (!stream)
        throw std::logic_error("view binding lost");

    // This synchronous handler queues the snapshot after welcome/ok.
    // A later send failure closes the binding and discards the
    // stream.
    stampView(frame, *stream, true);
    ctx.push(std::move(frame));
    stream->commit(1);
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
        {"mode", "coop"},
        {"seats", std::move(seats)},
        {"spectatorCount", spectators}};
}
} // namespace app
