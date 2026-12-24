#include "app/RoomBroadcaster.hpp"

#include <utility>

#include "app/RoomState.hpp"

namespace app
{
std::vector<RoomBroadcaster::Connection> RoomBroadcaster::recipients(
    const room::Room& room, const room::PlayerId& exclude
) const
{
    // 1. 只看这个房间的成员。玩家和观众都能收到公开状态。
    // 2. 过滤发起人、已离线或没有会话的成员。接管后只发给新连接。
    std::vector<RoomBroadcaster::Connection> connections;
    for (const auto& [id, member] : room.members())
    {
        if (id == exclude)
            continue;
        if (auto player = m_sessions.findById(id))
        {
            if (auto connection = player->connection())
                connections.push_back(std::move(connection));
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

    const auto frame = roomState(room, m_sessions).dump();
    for (const auto& connection : targets)
    {
        if (m_enqueue(connection, frame))
            ++result.queued;
        else
            ++result.failed;
    }

    return result;
}
} // namespace app
