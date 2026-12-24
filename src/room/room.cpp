#include "room/room.hpp"

#include <optional>

#include "room/RoomMember.hpp"

namespace room
{
const RoomMember* Room::findMember(const PlayerId& playerId) const
{
    auto it = m_members.find(playerId);

    return it == m_members.end() ? nullptr : &it->second;
}

std::optional<Seat> Room::nextSeat() const
{
    bool firstTaken = false;
    bool secondTaken = false;
    for (const auto& [id, member] : m_members)
    {
        const auto* player = member.participant();
        if (!player)
            continue;

        if (player->seat == Seat::First)
            firstTaken = true;
        else
            secondTaken = true;

        if (firstTaken && secondTaken)
            return std::nullopt;
    }

    return firstTaken ? Seat::Second : Seat::First;
}

RoomResult Room::join(const PlayerId& playerId, JoinAs as)
{
    if (contains(playerId))
        return RoomResult::AlreadyInRoom;

    if (as == JoinAs::Spectator)
    {
        m_members.try_emplace(playerId, playerId, Spectator{});
        return RoomResult::Ok;
    }

    const auto seat = nextSeat();
    if (!seat)
        return RoomResult::RoomFull;

    m_members.try_emplace(playerId, playerId, Participant{*seat});
    return RoomResult::Ok;
}

RoomResult Room::leave(const PlayerId& playerId)
{
    return m_members.erase(playerId) == 0 ? RoomResult::NotInRoom
                                          : RoomResult::Ok;
}
} // namespace room
