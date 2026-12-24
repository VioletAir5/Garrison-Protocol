#pragma once

#include <string>
#include <utility>
#include <variant>

namespace room
{
using PlayerId = std::string;

enum class Seat
{
    First = 0,
    Second = 1
};

struct Participant
{
    Seat seat;
    bool ready = false;
};

struct Spectator
{
};

// This is the requested role. Only Room assigns a seat.
enum class JoinAs
{
    Player,
    Spectator
};

class RoomMember
{
public:
    using Role = std::variant<Participant, Spectator>;

    RoomMember(PlayerId playerId, Role role)
        : m_playerId(std::move(playerId))
        , m_role(std::move(role))
    {
    }

    [[nodiscard]] const PlayerId& playerId() const
    {
        return m_playerId;
    }

    [[nodiscard]] bool isSpectator() const
    {
        return std::holds_alternative<Spectator>(m_role);
    }

    // nullptr for spectators. No separate seat or ready fields.
    [[nodiscard]] const Participant* participant() const
    {
        return std::get_if<Participant>(&m_role);
    }

private:
    PlayerId m_playerId;
    Role m_role;
};
} // namespace room
