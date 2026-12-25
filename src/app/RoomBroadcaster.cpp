#include "app/RoomBroadcaster.hpp"

#include <utility>

#include "app/GarrisonViews.hpp"
#include "app/RoomState.hpp"

namespace app
{
std::vector<RoomBroadcaster::DeliveryTarget>
RoomBroadcaster::recipients(
    const room::Room& room, const room::PlayerId& exclude
) const
{
    // 1. 只看这个房间的成员。玩家和观众都能收到公开状态。
    // 2. 过滤发起人、已离线或没有会话的成员。接管后只发给新连接。
    std::vector<RoomBroadcaster::DeliveryTarget> connections;
    for (const auto& [id, member] : room.members())
    {
        if (id == exclude)
            continue;
        if (auto player = m_sessions.findById(id))
        {
            if (auto connection = player->connection())
                connections.push_back(
                    {player, std::move(connection), player->epoch()}
                );
        }
    }
    return connections;
}

BroadcastResult RoomBroadcaster::publish(
    const room::Room& room, const room::PlayerId& exclude,
    Audience audience
) const
{
    BroadcastResult result;
    const auto targets = recipients(room, exclude);
    if (targets.empty())
        return result;

    const auto id = instanceId(room);
    const auto body = roomState(room, m_sessions);
    std::string legacy;
    for (const auto& target : targets)
    {
        auto& player = *target.player;
        if (!player.isCurrent(target.epoch) ||
            player.connection() != target.connection)
            continue;

        if (!player.capabilities().view)
        {
            if (legacy.empty())
                legacy = body.dump();
            if (m_enqueue(target.connection, legacy))
                ++result.queued;
            else
                ++result.failed;
            continue;
        }

        ViewFrames frames{body};
        if (room.match())
            for (auto& frame :
                 garrisonViews(room, player, audience))
                frames.push_back(std::move(frame));
        deliver(target, id, std::move(frames), result);
    }
    return result;
}

BroadcastResult RoomBroadcaster::publishTeam(
    const room::Room& room, const room::PlayerId& exclude
) const
{
    BroadcastResult result;
    const auto id = instanceId(room);
    for (const auto& target : recipients(room, exclude))
        deliver(
            target,
            id,
            garrisonViews(room, *target.player, Audience::Both),
            result
        );
    return result;
}

BroadcastResult RoomBroadcaster::publishGame(
    const room::Room& room,
    const game::CounterState& state,
    game::Change change,
    const room::PlayerId& actor
) const
{
    BroadcastResult result;
    if (change == game::Change::None || state.roomId != room.id())
        return result;
    const auto id = instanceId(room);
    for (const auto& target : recipients(room))
    {
        auto frames = gameViews(
            room,
            *target.player,
            state,
            change,
            actor
        );
        if (!frames.empty())
            deliver(target, id, std::move(frames), result);
    }
    return result;
}

void RoomBroadcaster::deliver(
    const DeliveryTarget& target,
    const std::string& roomId,
    ViewFrames frames,
    BroadcastResult& result
) const
{
    auto& player = *target.player;
    for (auto& frame : frames)
    {
        auto* stream = player.viewStream(roomId, target.epoch);
        if (!stream || player.connection() != target.connection)
            return;
        const auto seq = stream->nextSeq();
        stampView(frame, *stream, false);
        if (!m_enqueue(target.connection, frame.dump()))
        {
            player.endViewStream(target.epoch);
            ++result.failed;
            return;
        }
        stream->commit(seq);
        ++result.queued;
    }
}
} // namespace app
