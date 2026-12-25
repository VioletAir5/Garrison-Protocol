#include "room/RoomManager.hpp"

#include <string_view>

namespace room
{
const Room* RoomManager::findRoom(RoomID id) const
{
    const auto it = m_rooms.find(id);
    return it == m_rooms.end() ? nullptr : &it->second;
}

const Room* RoomManager::findByCode(const RoomCode& code) const
{
    const auto it = m_codeIndex.find(code);
    return it == m_codeIndex.end() ? nullptr : findRoom(it->second);
}

const Room* RoomManager::findByPlayer(const PlayerId& playerId) const
{
    const auto it = m_playerRooms.find(playerId);
    return it == m_playerRooms.end() ? nullptr : findRoom(it->second);
}

std::optional<RoomCode> RoomManager::generateRoomCode() const
{
    constexpr std::string_view
        alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    constexpr auto base = alphabet.size();
    constexpr auto capacity = base * base * base * base;
    if (m_codeIndex.size() >= capacity)
        return std::nullopt;

    // The four-digit code may wrap. Skip codes still in use.
    auto candidate = m_nextRoomID % capacity;
    RoomCode code(4, '0');
    for (std::size_t i = 0; i <= m_codeIndex.size(); ++i)
    {
        auto value = candidate;
        for (auto digit = code.rbegin(); digit != code.rend();
             ++digit)
        {
            *digit = alphabet[value % base];
            value /= base;
        }
        if (!m_codeIndex.contains(code))
            return code;

        candidate = (candidate + 1) % capacity;
    }
    return std::nullopt;
}

RoomResult RoomManager::createRoom(
    const PlayerId& creator, std::size_t capacity, Mode mode
)
{
    if (capacity == 0 || (mode == Mode::Garrison && capacity > 4))
        return RoomResult::InvalidCapacity;
    if (m_playerRooms.contains(creator))
        return RoomResult::AlreadyInRoom;

    // Unsigned wrap to zero marks exhaustion. Never reuse an ID.
    if (m_nextRoomID == 0)
        return RoomResult::NoFreeId;

    const auto code = generateRoomCode();
    if (!code)
        return RoomResult::NoFreeCode;

    const auto id = m_nextRoomID;
    auto [it, created] = m_rooms.try_emplace(
        id,
        id,
        *code,
        capacity,
        mode
    );
    if (!created)
        return RoomResult::NoFreeId;

    try
    {
        const auto result = it->second.join(creator, JoinAs::Player);
        if (result != RoomResult::Ok)
        {
            m_rooms.erase(it);
            return result;
        }

        m_codeIndex.emplace(*code, id);
        m_playerRooms.emplace(creator, id);
    }
    catch (...)
    {
        // Roll back even if allocating the last index entry failed.
        m_codeIndex.erase(*code);
        m_rooms.erase(it);
        throw;
    }

    ++m_nextRoomID;
    return RoomResult::Ok;
}

RoomResult RoomManager::joinRoom(
    const PlayerId& playerId, const RoomCode& code, JoinAs as
)
{
    if (m_playerRooms.contains(playerId))
        return RoomResult::AlreadyInRoom;

    const auto it = m_codeIndex.find(code);
    if (it == m_codeIndex.end())
        return RoomResult::RoomNotFound;

    auto& room = m_rooms.at(it->second);
    const auto result = room.join(playerId, as);
    if (result != RoomResult::Ok)
        return result;

    try
    {
        m_playerRooms.emplace(playerId, room.id());
    }
    catch (...)
    {
        (void)room.leave(playerId);
        throw;
    }
    return RoomResult::Ok;
}

RoomResult RoomManager::leaveRoom(const PlayerId& playerId)
{
    const auto membership = m_playerRooms.find(playerId);
    if (membership == m_playerRooms.end())
        return RoomResult::NotInRoom;

    const auto id = membership->second;
    auto& room = m_rooms.at(id);
    const auto result = room.leave(membership->first);
    if (result != RoomResult::Ok)
        return result;

    m_playerRooms.erase(membership);
    if (room.isEmpty())
    {
        m_codeIndex.erase(room.code());
        m_rooms.erase(id);
    }
    return RoomResult::Ok;
}
game::Outcome
RoomManager::play(const PlayerId& id, const game::Order& order)
{
    const auto it = m_playerRooms.find(id);
    if (it == m_playerRooms.end())
        return game::Outcome::BadSeat;
    return m_rooms.at(it->second).play(id, order);
}

void RoomManager::presence(const PlayerId& id, bool connected)
{
    if (const auto it = m_playerRooms.find(id);
        it != m_playerRooms.end())
        m_rooms.at(it->second).presence(id, connected);
}
} // namespace room
