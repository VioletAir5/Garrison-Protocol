#include <string>
#include <utility>

#include "app/Routes.hpp"
#include "room/RoomManager.hpp"
#include "session/SessionManager.hpp"

namespace app
{
namespace
{
using room::RoomResult;
using Json = nlohmann::json;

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

RouteHandlers makeRoomHandlers(
    session::SessionManager& sessions,
    room::RoomManager& rooms,
    std::size_t capacity
)
{
    RouteHandlers handlers;
    handlers.hello = [hello = makeHelloHandler(sessions),
                      &rooms,
                      &sessions](MessageContext& ctx)
    {
        hello(ctx);
        if (ctx.isAborted())
            return;
        if (const auto* room = rooms.findByPlayer(
                ctx.session().playerId
            ))
            ctx.push(roomState(*room, sessions));
    };

    auto sync = [&rooms, &sessions](MessageContext& ctx)
    {
        const auto* room = rooms.findByPlayer(ctx.session().playerId);
        if (!room)
            return reject(ctx, RoomResult::NotInRoom);
        ctx.push(roomState(*room, sessions));
        ctx.reply({{"t", "ok"}});
    };
    handlers.resync = sync;
    handlers.createRoom = legacyWrite(
        [&rooms, capacity, sync](MessageContext& ctx)
        {
            const auto result = rooms.createRoom(
                ctx.session().playerId,
                capacity
            );
            if (result != RoomResult::Ok)
                return reject(ctx, result);
            sync(ctx);
        }
    );

    auto enter = [&rooms, sync](room::JoinAs role)
    {
        return legacyWrite(
            [&rooms, role, sync](MessageContext& ctx)
            {
                const auto& fields = ctx.message().fields;
                const auto& code = fields.at("code")
                                       .get_ref<const std::string&>();
                const auto result = rooms.joinRoom(
                    ctx.session().playerId,
                    code,
                    role
                );
                if (result != RoomResult::Ok)
                    return reject(ctx, result);
                sync(ctx);
            }
        );
    };
    handlers.joinRoom = enter(room::JoinAs::Player);
    handlers.spectate = enter(room::JoinAs::Spectator);
    handlers.leaveRoom = legacyWrite(
        [&rooms](MessageContext& ctx)
        {
            const auto& id = ctx.session().playerId;
            const auto result = rooms.leaveRoom(id);
            if (result != RoomResult::Ok)
                return reject(ctx, result);
            ctx.reply({{"t", "ok"}});
        }
    );
    return handlers;
}
} // namespace app
