#pragma once
#include "session/CommandReceipts.hpp"

namespace room
{
class RoomManager;
}
namespace app
{
class MessageContext;
class RoomBroadcaster;
[[nodiscard]] session::Receipt playOrder(
    MessageContext& ctx,
    room::RoomManager& rooms,
    const RoomBroadcaster& broadcaster
);
} // namespace app
