#include "app/RoomState.hpp"

#include <utility>

#include "room/room.hpp"
#include "session/SessionManager.hpp"

namespace app
{
using Json = nlohmann::json;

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
