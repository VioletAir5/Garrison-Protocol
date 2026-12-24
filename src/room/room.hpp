#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "room/RoomMember.hpp"

namespace room
{
using RoomID = std::uint32_t;
using RoomCode = std::string;

enum class RoomResult
{
    Ok,
    AlreadyInRoom,
    RoomFull,
    NotInRoom,
    RoomNotFound,
    NoFreeCode,
    NoFreeId
};

class Room
{
public:
    Room(RoomID roomID, RoomCode code)
        : m_roomID(roomID)
        , m_code(std::move(code))
    {
    }

    Room(const Room&) = delete;
    Room& operator=(const Room&) = delete;

    [[nodiscard]] RoomID id() const
    {
        return m_roomID;
    }
    [[nodiscard]] const RoomCode& code() const
    {
        return m_code;
    }
    [[nodiscard]] bool isEmpty() const
    {
        return m_members.empty();
    }
    [[nodiscard]] std::size_t size() const
    {
        return m_members.size();
    }

    // Borrowed until this member leaves or the room is destroyed.
    [[nodiscard]] const RoomMember*
    findMember(const PlayerId& playerId) const;
    [[nodiscard]] bool contains(const PlayerId& playerId) const
    {
        return findMember(playerId) != nullptr;
    }

    // Full means both player seats are occupied. Spectators can still
    // join.
    [[nodiscard]] bool isFull() const
    {
        return !nextSeat();
    }

    [[nodiscard]] RoomResult
    join(const PlayerId& playerId, JoinAs as);
    [[nodiscard]] RoomResult leave(const PlayerId& playerId);

private:
    [[nodiscard]] std::optional<Seat> nextSeat() const;

    RoomID m_roomID;
    RoomCode m_code;
    std::unordered_map<PlayerId, RoomMember> m_members;
};
} // namespace room
