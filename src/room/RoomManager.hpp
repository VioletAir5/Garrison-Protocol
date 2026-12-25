#pragma once

#include <cstddef>
#include <optional>
#include <unordered_map>

#include "room/room.hpp"

namespace room
{
// Only this owner may mutate managed rooms and their indexes.
class RoomManager
{
public:
    [[nodiscard]] std::size_t size() const
    {
        return m_rooms.size();
    }

    // Inputs are server-confirmed player IDs and normalized room
    // codes. After a successful create, findByPlayer(creator) gives
    // the new room.
    [[nodiscard]] RoomResult createRoom(
        const PlayerId& creator,
        std::size_t capacity = 2,
        Mode mode = Mode::Coop
    );
    [[nodiscard]] game::Outcome
    play(const PlayerId& id, const game::Order& order);
    void presence(const PlayerId& id, bool connected);
    [[nodiscard]] RoomResult joinRoom(
        const PlayerId& playerId, const RoomCode& code, JoinAs as
    );
    [[nodiscard]] RoomResult leaveRoom(const PlayerId& playerId);

    // Synchronous, read-only borrows. Do not hold across leaveRoom().
    [[nodiscard]] const Room* findRoom(RoomID id) const;
    [[nodiscard]] const Room* findByCode(const RoomCode& code) const;
    [[nodiscard]] const Room* findByPlayer(const PlayerId& playerId
    ) const;

private:
    [[nodiscard]] std::optional<RoomCode> generateRoomCode() const;

    RoomID m_nextRoomID = 1;
    std::unordered_map<RoomID, Room> m_rooms;
    std::unordered_map<RoomCode, RoomID> m_codeIndex;
    std::unordered_map<PlayerId, RoomID> m_playerRooms;
};
} // namespace room
