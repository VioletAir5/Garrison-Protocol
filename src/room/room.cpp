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
    for (Seat i = 0; i < m_taken.size(); ++i)
    {
        if (!m_taken[i])
            return i;
    }
    return std::nullopt;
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
    m_taken[*seat] = true;
    return RoomResult::Ok;
}

RoomResult Room::leave(const PlayerId& playerId)
{
    auto it = m_members.find(playerId);
    if (it == m_members.end())
        return RoomResult::NotInRoom;

    if (const auto* player = it->second.participant())
        m_taken[player->seat] = false;
    m_members.erase(it);
    return RoomResult::Ok;
}
} // namespace room
