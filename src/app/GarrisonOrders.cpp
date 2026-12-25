#include "app/GarrisonOrders.hpp"

#include <stdexcept>
#include <utility>

#include "app/GarrisonViews.hpp"
#include "app/MessageContext.hpp"
#include "app/RoomBroadcaster.hpp"
#include "app/RoomState.hpp"
#include "room/RoomManager.hpp"

namespace app
{
namespace
{
game::Order orderFrom(const protocol::Message& msg)
{
    const auto& fields = msg.fields;
    const auto round = fields.at("gp").at("round").get<std::uint64_t>(
    );
    using enum game::Action;
    if (msg.type == "g.ready")
        return {Ready, round, -1, -1, fields.at("ready").get<bool>()};
    const auto& op = fields.at("op");
    if (op == "buy")
        return {Buy, round, fields.at("from").get<int>()};
    if (op == "move")
        return {
            Move,
            round,
            fields.at("from").get<int>(),
            fields.at("to").get<int>()};
    if (op == "sell")
        return {Sell, round, fields.at("from").get<int>()};
    if (op == "freeze")
        return {
            Freeze,
            round,
            -1,
            -1,
            fields.at("value").get<bool>()};
    if (op == "reroll")
        return {Reroll, round};
    throw std::logic_error("unvalidated order");
}
} // namespace

session::Receipt playOrder(
    MessageContext& ctx,
    room::RoomManager& rooms,
    const RoomBroadcaster& broadcaster
)
{
    const auto& peer = ctx.session();
    const auto& id = peer.playerId;
    const auto* room = rooms.findByPlayer(id);
    if (!room)
        return {"NOT_IN_ROOM", "not in a room"};
    const auto instance = instanceId(*room);
    if (ctx.message().fields.at("gp").at("roomId") != instance)
        return {"ROOM_NOT_FOUND", "room instance changed"};
    if (!room->match())
        return {"WRONG_MODE", "not a garrison room"};
    const auto* member = room->findMember(id);
    if (!member || !member->participant())
        return {"SPECTATOR", "read only"};
    auto player = peer.player.lock();
    auto* stream = player ? player->viewStream(instance, peer.epoch)
                          : nullptr;
    if (!stream)
        return {"BAD_MSG", "resync required"};

    const auto result = rooms.play(id, orderFrom(ctx.message()));
    using enum game::Outcome;
    switch (result)
    {
    case BadSeat:
        return {"NOT_IN_ROOM", "invalid seat"};
    case Offline:
        return {"OFFLINE", "offline"};
    case Over:
        return {"MATCH_OVER", "game over"};
    case StaleRound:
        return {"WRONG_PHASE", "round changed", {}, "STALE_ROUND"};
    case Locked:
        return {"LOCKED", "cancel ready first"};
    case BadSlot:
        return {"BAD_SLOT", "invalid slot"};
    case Empty:
        return {"EMPTY", "empty slot"};
    case Poor:
        return {"NO_GOLD", "not enough gold"};
    case Full:
        return {"BENCH_FULL", "bench full"};
    case NoChange:
        return {};
    case Team:
    case Private:
        break;
    }

    // The actor's response is encoded before these pushes. A failed
    // peer queue must not roll back the command or repeat combat.
    const auto audience = result == Team ? Audience::Both
                                         : Audience::Private;
    for (auto& frame : garrisonViews(*room, *player, audience))
    {
        const auto seq = stream->nextSeq();
        stampView(frame, *stream, false);
        ctx.push(std::move(frame));
        stream->commit(seq);
    }
    if (result == Team)
        (void)broadcaster.publishTeam(*room, id);
    return {};
}
} // namespace app
