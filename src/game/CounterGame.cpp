#include "game/CounterGame.hpp"

#include <stdexcept>

namespace game
{
CounterGame::CounterGame(std::uint32_t roomId, std::size_t capacity)
    : m_state{roomId, 1, {}}
    , m_capacity(capacity)
{
    if (roomId == 0 || (capacity != 2 && capacity != 4))
        throw std::invalid_argument("invalid counter room");
}

// Handwritten exercise. Run ./build/counter_game_test 1 first.
// Replace each explicit failure only when implementing that rule.
Result CounterGame::join(const std::string& playerId)
{
    // TODO 1: 参与者入场。重复加入不能重置已有状态。
    throw std::logic_error("TODO CounterGame::join");
}

Result
CounterGame::increment(const std::string& playerId, Round round)
{
    // TODO 2: 成员、在线状态和轮次校验。成功时只影响本人。
    throw std::logic_error("TODO CounterGame::increment");
}

Result CounterGame::setReady(
    const std::string& playerId, Round round, bool ready
)
{
    // TODO 3–4: 设置准备状态，并判断这次操作能否完成一轮。
    throw std::logic_error("TODO CounterGame::setReady");
}

Result
CounterGame::setConnected(const std::string& playerId, bool connected)
{
    // TODO 5: 短暂掉线和恢复。保留期由会话层计时。
    throw std::logic_error("TODO CounterGame::setConnected");
}

Result CounterGame::leave(const std::string& playerId)
{
    // TODO 6: 主动退出和保留期到期共用这个入口。
    throw std::logic_error("TODO CounterGame::leave");
}
} // namespace game
