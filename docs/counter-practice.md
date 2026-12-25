# CounterGame 手写起点

## 回来先做一件事

打开 [CounterGame.cpp](../src/game/CounterGame.cpp)，只实现 `CounterGame::join`。构造函数、容量、只读状态和测试入口已准备好。先读 [CounterGameTest.cpp](../tests/CounterGameTest.cpp) 的 `join()`，预测每次调用后玩家表的内容。

在已经配置过的 WSL 仓库中执行以下命令。无需启动服务器。

```sh
cd "$HOME/Garrison Protocol"
cmake --build build --target counter_game_test -j 2
./build/counter_game_test 1
```

初次运行会报 `[FAIL] 1 join | TODO CounterGame::join`。当前五个函数都显式抛出未实现异常，七组测试都会先走到 join。只有你写好对应规则后才应变绿。无编号运行可一次检查全部。默认 CTest 仍单独验证已经可用的框架。

### 第一道题为什么从 join 开始

假设容量为 2，按顺序传入 A、B、A、C。第三次请求时容量已经用尽，A 也已经存在。你需要让调用方能够区分原成员重复加入和新成员进不来。这个区别会直接影响重连和补位。

| 传入 | Error | Change | 成员数量 | 要保护的状态 |
| --- | --- | --- | --- | --- |
| A | None | None | 1 | 新玩家在线，计数为 0，未准备 |
| B | None | None | 2 | A 保持原值 |
| A | AlreadyJoined | None | 2 | 不覆盖 A 的现有数据 |
| C | Full | None | 2 | 查找失败不能顺带插入 C |

在调试器里观察 `m_state.players.size()`、`m_state.round` 和 `m_capacity`。第 1 项通过后再运行第 2 项。

## 为什么有 Room::join，还需要 CounterGame::join

Room 决定身份能否进房、坐哪个席位、是否观战。只有已取得参战席位的身份才进入 CounterGame。后者维护本场的计数、局内准备和可参与判定的在线状态。观众不应占用玩法记录。进入和退出在将来的同一个房间串行操作中完成，两个模块都确认后才能对外发布。

- [CounterGame.hpp](../src/game/CounterGame.hpp) 给出五个入口、失败原因和只读查询。
- [CounterState.hpp](../src/game/CounterState.hpp) 只存一份玩法状态。用玩家身份查私有数据。房间的席位编号会复用。
- 当前 RoomMember 里的 `Participant::ready` 是旧占位字段。局内准备以 `game::PlayerState::ready` 为准，不在两处同步写入，也不放到公开席位表里。
- Result 分开说明操作有没有成功、哪些玩法视图需要更新。入场成功的 Change 仍为 None，房间层会负责新成员快照和席位广播。
- 路由已经处理命令 ID 和连接代次。CounterGame 只判断业务输入和轮号。相同命令 ID 重试由回执层截住，新命令带着过期轮号才进入玩法的 StaleRound 分支。

## 按用例推进

| 编号 | 要实现的入口 | 验收目标 |
| --- | --- | --- |
| 1 | join | 容量、重复进入、初始记录，保持第 1 轮 |
| 2 | increment | 未参战、过期轮次不改变状态。成功只增加本人的计数，返回 ActorOnly |
| 3 | setReady 与 increment | 允许取消，重复设置不反转。加计数会清本人准备 |
| 4 | setReady 的回合判定 | 两种先后顺序都只前进一轮。清所有准备、保留计数、返回 Everyone。旧轮命令不再生效 |
| 5 | setConnected | 掉线保留计数并清本人准备。另一人仍能操作。离线玩家不能写入，恢复不会自动准备 |
| 6 | leave | 主动退出与到期复用同一路径。移除本人，旧轮失效，清剩余准备。重复离开不重复推进，补位者从零开始 |
| 7 | 容量扩展 | 可选的四席练习，四席都有人、在线且准备才推进。不要把人数写死为 2 |

第 4 项检查两个串行顺序，不包含真实网络并发。第 6 项测试的是还有成员留下时的情形。房间最终如何销毁仍由 RoomManager 控制。这里沿用现有服务保留仅有观众的房间，直到最后一名成员离开。

## 写完规则后再接入服务

此处是接线计划，目前没有向客户端宣告 counter.v1。联调页不会凭空显示计数和准备结果。

1. 每个 Room 按值拥有一份 CounterGame，使用该房间的实例 ID 和容量。在房间成员变更、当前绑定断线和恢复中同步推进玩法。退房失败时不能先清掉玩法记录。
2. 在已确认 cmd.v1 和 view.v1 的前提下协商 counter.v1。复用 `Routes.cpp` 中的 `g.ready`、`gp.counter.inc`，进入现有回执检查，确认实例、参与者角色和请求轮次。玩家身份来自服务端绑定。
3. 新订阅把真实 `state()` 交给 `pushRoomSnapshot` 的最后一个参数。成功写入按 Result.change 调用 `RoomBroadcaster::publishGame`。错误和重复命令不新增状态帧。发送失败只清理对应订阅。
4. 为页面添加真实玩法按钮。用两名玩家和一个观众检查原始消息。验证两人同时准备、重发、旧轮次、重连补快照、观众越权、仅本人收到计数。全部完成后再把玩法用例纳入默认 CTest。

更多已实现的视图设计与验收见[视图演化记录](view-evolution.md)。
