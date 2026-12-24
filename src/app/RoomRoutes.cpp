#include <string>
#include <unordered_set>
#include <utility>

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

void reject(MessageContext& ctx, RoomResult result)
{
    switch (result)
    {
    case RoomResult::AlreadyInRoom:
        return ctx.abortWithError(
            "ALREADY_IN_ROOM",
            "already in a room"
        );
    case RoomResult::RoomFull:
        return ctx.abortWithError("ROOM_FULL", "room full");
    case RoomResult::RoomNotFound:
        return ctx.abortWithError("ROOM_NOT_FOUND", "room not found");
    case RoomResult::NotInRoom:
        return ctx.abortWithError("NOT_IN_ROOM", "not in a room");
    case RoomResult::NoFreeCode:
    case RoomResult::NoFreeId:
        return ctx.abortWithError("ROOM_LIMIT", "no room available");
    default:
        return ctx.abortWithError(
            "INTERNAL",
            "room operation failed"
        );
    }
}

// A command ID is a promise of deduplication. Until cmd.v1 is
// negotiated, do not accept extended writes as legacy commands.
Handler legacyWrite(Handler handler)
{
    return [handler = std::move(handler)](MessageContext& ctx)
    {
        if (ctx.message().fields.contains("gp"))
            return ctx.abortWithError(
                "BAD_MSG",
                "cmd.v1 not negotiated"
            );
        handler(ctx);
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
        presenceChanged(context.playerId);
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
            (void)m_broadcaster.publish(*room);
    }
}

RouteHandlers RoomRoutes::handlers(std::size_t capacity) const
{
    RouteHandlers handlers;
    handlers.hello =
        [*this,
         hello = makeHelloHandler(m_sessions)](MessageContext& ctx)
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
            ctx.push(roomState(*room, m_sessions));
            if (wasOffline)
                presenceChanged(id);
        }
    };

    auto sync = [*this](MessageContext& ctx) -> const room::Room*
    {
        const auto& id = ctx.session().playerId;
        const auto* room = m_rooms.findByPlayer(id);
        if (!room)
        {
            reject(ctx, RoomResult::NotInRoom);
            return nullptr;
        }
        ctx.push(roomState(*room, m_sessions));
        ctx.reply({{"t", "ok"}});
        return room;
    };
    handlers.resync = sync;
    handlers.createRoom = legacyWrite(
        [*this, capacity, sync](MessageContext& ctx)
        {
            const auto result = m_rooms.createRoom(
                ctx.session().playerId,
                capacity
            );
            if (result != RoomResult::Ok)
                return reject(ctx, result);
            sync(ctx);
        }
    );

    auto enter = [*this, sync](room::JoinAs role)
    {
        return legacyWrite(
            [*this, role, sync](MessageContext& ctx)
            {
                const auto& fields = ctx.message().fields;
                const auto& code = fields.at("code")
                                       .get_ref<const std::string&>();
                const auto& id = ctx.session().playerId;
                const auto result = m_rooms.joinRoom(id, code, role);
                if (result != RoomResult::Ok)
                    return reject(ctx, result);
                if (const auto* room = sync(ctx))
                    (void)m_broadcaster.publish(*room, id);
            }
        );
    };
    handlers.joinRoom = enter(room::JoinAs::Player);
    handlers.spectate = enter(room::JoinAs::Spectator);
    handlers.leaveRoom = legacyWrite(
        [*this](MessageContext& ctx)
        {
            const auto& id = ctx.session().playerId;
            const auto* before = m_rooms.findByPlayer(id);
            if (!before)
                return reject(ctx, RoomResult::NotInRoom);
            const auto roomId = before->id();
            const auto result = m_rooms.leaveRoom(id);
            if (result != RoomResult::Ok)
                return reject(ctx, result);
            ctx.reply({{"t", "ok"}});
            if (const auto* remaining = m_rooms.findRoom(roomId))
                (void)m_broadcaster.publish(*remaining);
        }
    );
    return handlers;
}
} // namespace app
