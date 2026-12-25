#include <functional>
#include <string>
#include <unordered_set>
#include <utility>

#include "app/GarrisonOrders.hpp"
#include "app/GarrisonViews.hpp"
#include "app/RoomBroadcaster.hpp"
#include "app/RoomState.hpp"
#include "app/Routes.hpp"
#include "room/RoomManager.hpp"
#include "session/SessionManager.hpp"

namespace app
{
namespace
{
using room::RoomResult;

using session::Receipt;

Receipt failure(RoomResult result)
{
    switch (result)
    {
    case RoomResult::AlreadyInRoom:
        return {"ALREADY_IN_ROOM", "already in a room"};
    case RoomResult::MatchClosed:
        return {"MATCH_CLOSED", "match has started"};
    case RoomResult::RoomFull:
        return {"ROOM_FULL", "room full"};
    case RoomResult::RoomNotFound:
        return {"ROOM_NOT_FOUND", "room not found"};
    case RoomResult::NotInRoom:
        return {"NOT_IN_ROOM", "not in a room"};
    case RoomResult::NoFreeCode:
    case RoomResult::NoFreeId:
        return {"ROOM_LIMIT", "no room available"};
    default:
        return {"INTERNAL", "room operation failed"};
    }
}

// MessageRouter adds the current rid after this step, even on replay.
void respond(MessageContext& ctx, const Receipt& receipt)
{
    nlohmann::json reply = {{"t", "ok"}};
    if (!receipt.code.empty())
    {
        ctx.abort();
        reply = {
            {"t", "error"},
            {"code", receipt.code},
            {"msg", receipt.message}};
    }
    if (ctx.session().commandPolicy() ==
        protocol::CommandPolicy::Required)
    {
        const auto& fields = ctx.message().fields;
        if (fields.contains("gp"))
            reply["gp"]["commandId"] = fields.at("gp").at("commandId"
            );
        if (!receipt.roomId.empty())
            reply["gp"]["roomId"] = receipt.roomId;
        if (!receipt.reason.empty())
            reply["gp"]["reason"] = receipt.reason;
    }
    ctx.reply(std::move(reply));
}

// requireAuth has verified the current connection epoch. Look up
// the receipt before resolving a reusable code or checking
// membership.
Handler roomWrite(std::function<Receipt(MessageContext&)> write)
{
    return [write = std::move(write)](MessageContext& ctx)
    {
        const auto& msg = ctx.message();
        if (ctx.session().commandPolicy() ==
            protocol::CommandPolicy::Legacy)
        {
            if (msg.fields.contains("gp"))
                return ctx.abortWithError(
                    "BAD_MSG",
                    "cmd.v1 not negotiated"
                );
            return respond(ctx, write(ctx));
        }
        auto player = ctx.session().player.lock();
        if (!player)
            return ctx.abortWithError("BAD_MSG", "session expired");
        const auto& gp = msg.fields.at("gp");
        const auto& id = gp.at("commandId")
                             .get_ref<const std::string&>();
        // Only decoded, normalized fields are compared. rid, unknown
        // fields and client-supplied identities never reach this key.
        const auto result = player->receipts().run(
            id,
            msg.type + msg.fields.dump(),
            session::PlayerSession::Clock::now(),
            [&] { return write(ctx); }
        );
        respond(ctx, result);
    };
}
} // namespace

void RoomRoutes::presenceChanged(const std::string& id) const
{
    const auto* room = m_rooms.findByPlayer(id);
    if (!room)
        return;
    // Retained spectators still count. Only seats expose connected.
    const auto* member = room->findMember(id);
    if (member && member->participant())
        (void)m_broadcaster.publish(*room, id);
}

void RoomRoutes::disconnect(SessionContext& context) const
{
    if (context.disconnect())
    {
        m_rooms.presence(context.playerId, false);
        presenceChanged(context.playerId);
    }
}

void RoomRoutes::cleanupExpired(session::PlayerSession::TimePoint now
) const
{
    // Remove all expired members before publishing once per room.
    std::unordered_set<room::RoomID> changed;
    m_sessions.cleanupExpired(
        now,
        [this, &changed](const std::string& id)
        {
            if (const auto* room = m_rooms.findByPlayer(id))
            {
                const auto roomId = room->id();
                if (m_rooms.leaveRoom(id) == RoomResult::Ok)
                    changed.insert(roomId);
            }
        }
    );
    for (auto roomId : changed)
    {
        if (const auto* room = m_rooms.findRoom(roomId))
            (void)m_broadcaster.publish(*room, {}, Audience::Both);
    }
}

RouteHandlers RoomRoutes::handlers(std::size_t capacity) const
{
    RouteHandlers handlers;
    handlers.hello =
        [*this, hello = makeHelloHandler(m_sessions, m_rooms)](
            MessageContext& ctx
        )
    {
        const auto& fields = ctx.message().fields;
        bool wasOffline = false;
        if (auto token = fields.find("token"); token != fields.end())
        {
            const auto& key = token->get_ref<const std::string&>();
            auto prior = m_sessions.findByToken(key);
            wasOffline = prior && prior->disconnectedAt();
        }

        hello(ctx);
        if (ctx.isAborted())
            return;
        const auto& id = ctx.session().playerId;
        if (const auto* room = m_rooms.findByPlayer(id))
        {
            m_rooms.presence(id, true);
            pushRoomSnapshot(ctx, *room, m_sessions);
            if (wasOffline)
                presenceChanged(id);
        }
    };

    auto sync = [*this](MessageContext& ctx, bool notify) -> Receipt
    {
        const auto& id = ctx.session().playerId;
        const auto* room = m_rooms.findByPlayer(id);
        if (!room)
            return failure(RoomResult::NotInRoom);
        pushRoomSnapshot(ctx, *room, m_sessions);
        if (notify)
            (void)m_broadcaster.publish(*room, id);
        return {.roomId = instanceId(*room)};
    };
    handlers.resync = [sync](MessageContext& ctx)
    { respond(ctx, sync(ctx, false)); };
    handlers.createRoom = roomWrite(
        [*this, capacity, sync](MessageContext& ctx)
        {
            const auto& fields = ctx.message().fields;
            const bool game = fields.at("mode") == "garrison";
            if (game && !ctx.session().capabilities().garrison)
                return Receipt{"BAD_MSG", "garrison.v1 required"};
            const auto result = m_rooms.createRoom(
                ctx.session().playerId,
                game ? fields.at("players").get<std::size_t>()
                     : capacity,
                game ? room::Mode::Garrison : room::Mode::Coop
            );
            if (result != RoomResult::Ok)
                return failure(result);
            return sync(ctx, false);
        }
    );

    auto enter = [*this, sync](room::JoinAs role)
    {
        return roomWrite(
            [*this, role, sync](MessageContext& ctx)
            {
                const auto& fields = ctx.message().fields;
                const auto& code = fields.at("code")
                                       .get_ref<const std::string&>();
                const auto* target = m_rooms.findByCode(code);
                if (target && target->match() &&
                    !ctx.session().capabilities().garrison)
                    return Receipt{"BAD_MSG", "garrison.v1 required"};
                const auto result = m_rooms.joinRoom(
                    ctx.session().playerId,
                    code,
                    role
                );
                if (result != RoomResult::Ok)
                    return failure(result);
                return sync(ctx, true);
            }
        );
    };
    handlers.joinRoom = enter(room::JoinAs::Player);
    handlers.spectate = enter(room::JoinAs::Spectator);
    handlers.leaveRoom = roomWrite(
        [*this](MessageContext& ctx) -> Receipt
        {
            const auto& id = ctx.session().playerId;
            const auto* before = m_rooms.findByPlayer(id);
            if (!before)
                return failure(RoomResult::NotInRoom);
            const auto& fields = ctx.message().fields;
            if (fields.contains("gp") &&
                fields.at("gp").at("roomId") != instanceId(*before))
                return {"ROOM_NOT_FOUND", "room instance changed"};
            const auto roomId = before->id();
            const auto result = m_rooms.leaveRoom(id);
            if (result != RoomResult::Ok)
                return failure(result);
            if (auto player = ctx.session().player.lock())
                player->endViewStream(ctx.session().epoch);
            if (const auto* remaining = m_rooms.findRoom(roomId))
                (void)m_broadcaster.publish(
                    *remaining, {}, Audience::Both
                );
            return {};
        }
    );
    handlers.order = roomWrite(
        [*this](MessageContext& ctx)
        { return playOrder(ctx, m_rooms, m_broadcaster); }
    );
    return handlers;
}
} // namespace app
