#include "app/RoomBroadcaster.hpp"

#include <utility>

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
    const room::Room& room, const room::PlayerId& exclude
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

        auto* stream = player.viewStream(id, target.epoch);
        if (!stream)
            continue; // Never downgrade a missing stream to legacy.
        auto frame = body;
        const auto seq = stream->nextSeq();
        stampView(frame, *stream, false);
        if (m_enqueue(target.connection, frame.dump()))
        {
            stream->commit(seq);
            ++result.queued;
        }
        else
        {
            player.endViewStream(target.epoch);
            ++result.failed;
        }
    }

    return result;
}
} // namespace app
