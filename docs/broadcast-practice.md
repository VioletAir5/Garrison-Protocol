# 房间广播练习

## 第一件事，先预测每条连接收到什么

Bob 已经在 A123 的 0 号席，Viewer 正在观战。Alice 加入 A123 并坐到 1 号席。Outsider 在 B234。Alice 发来的请求号是 7。

| 连接 | 目标行为 | 原因 |
| --- | --- | --- |
| Alice | `ok(rid=7)`，随后一条 `room.state` | 她的路由已经用 `ctx.push()` 追加了这份状态 |
| Bob | 一条 `room.state` | 同房玩家 |
| Viewer | 一条 `room.state` | 同房观众可以接收公开状态 |
| Outsider | 零条 | 另一间房的成员 |

**当前进度**　表中四种行为都已接入真实的 `/ws` 路由。公开状态不带 `rid`。客户端按 `t` 识别推送，按 `rid` 关联请求与回执。

## 先沿着现有代码走一遍

在 `src/app/RoomRoutes.cpp` 给 `m_rooms.joinRoom(...)` 和 `sync(ctx, true)` 下断点。再看 `src/app/MessageRouter.cpp` 的 `encode()` 和 `src/net/WebSocketSession.cpp` 的 `readLoop()`。回复列表沿 Alice 的调用栈返回，最终执行的是 Alice 的 `send()`。即便调用三次 `ctx.push()`，收件人也只有她。

```mermaid
sequenceDiagram
    participant A as Alice 的连接
    participant R as RoomRoutes
    participant M as RoomManager
    participant B as RoomBroadcaster
    participant S as SessionManager
    participant Q as Bob 和观众各自的队列
    A->>R: room.join rid=7
    R->>M: joinRoom(Alice, A123, Player)
    M-->>R: Ok
    R->>R: 追加 Alice 自己的 ok 和公开状态
    R->>B: publish(room, Alice)
    B->>S: 按同房成员 ID 查当前连接
    S-->>B: Bob 和 Viewer 的连接
    B->>Q: 各自入队一份公开状态
    R-->>A: 先 ok 再 room.state
```

这里只保证各自连接内的顺序。Bob 可能比 Alice 更早看到新状态，两个客户端无需互相等待。

## 设计由哪些问题决定

| 问题 | 已有的信息与职责 |
| --- | --- |
| 谁属于本房间 | `Room::members()` 包含玩家、观众、保留期内的离线成员 |
| 这个身份现在哪条连接有效 | `SessionManager::findById()` 和 `PlayerSession::connection()`。接管后原连接对象可能还活着 |
| 可以发哪些字段 | `src/app/RoomState.cpp` 只组装公开字段，供主动刷新和广播共用 |
| 哪些人还需要这份状态 | `RoomBroadcaster::recipients()` 排除已收到同一份状态的发起人，跳过离线或缺失会话 |
| 谁负责排队和写网络 | 应用层调用入队函数，`WebSocketSession::send()` 保持每个连接只有一个写循环 |

Room 继续按值持有成员。广播器借用会话管理器，业务层传入当前房间。成员列表已经表达了订阅关系，因此无需再维护一张订阅表。选中的连接强引用只在这次同步投递期间存在。每次广播都重新查询，避免把下一次消息送到旧连接。

## 验收

从 `src/app/RoomBroadcaster.cpp` 开始，在 `tests/BroadcastTest.cpp` 找到相应测试。测试用真实对象，通过回调记录收件人和帧内容。第 4 项还会实际填满连接发送队列。整组测试不需要监听端口。

```sh
cmake --build build --target broadcast_test -j 2
./build/broadcast_test 1
```

| 编号 | 函数 | 做到什么就可以通过 |
| --- | --- | --- |
| 1 | `recipients` | Bob 和 Viewer 各出现一次，排除 Alice 和 Outsider。不能依赖哈希表顺序 |
| 2 | `recipients` | Bob 的旧连接仍然存在，但只返回新连接。Viewer 已离线，Missing 无会话，均跳过 |
| 3 | `publish` | 复用 `roomState(room, m_sessions)`，在本次广播中只序列化一次。入队相同的无 rid 公开帧。离开后使用更新后的状态 |
| 4 | `tryEnqueue` | 先填满首个目标的 128 个位置。真实 `send()` 拒绝下一帧，适配器关闭该连接并返回 false，后一个目标仍能发送 |
| 5 | `publish` | 回调直接返回 false 时也继续，最终统计一个成功、一个失败 |

`cmake --build build -j 2` 后运行 `ctest --test-dir build --output-on-failure`，或用 `./build/broadcast_test` 单独执行这五项。路由测试另行验证发送失败不回滚入房、旧连接迟到关闭无效，以及同一批过期成员只触发一次最终快照。

## 方案 B 的分工

在 `main.cpp` 中把 `&WebSocketSession::tryEnqueue` 传给 `RoomBroadcaster`。当广播器调用 `m_enqueue(connection, frame)` 时，实际执行的是 `connection->tryEnqueue(frame)`。每个队列持有独立的字符串，待发和在途合计最多 128 帧、256 KiB。

网络适配器捕获入队异常，关闭这一条连接，返回 `false`。广播器继续投递并分别统计 `queued` 和 `failed`。入队成功只表示本地接收了帧。异步写失败由连接写循环收尾，读循环退出后再走正常的断线处理。房间内已经成功的操作仍然有效，断线成员可在保留期内恢复并取得最新状态。

## 路由触发条件

| 事件 | 调用点 | 要通知谁 |
| --- | --- | --- |
| 建房 | 创建者自己的 sync | 没有其他成员 |
| 加入或观战成功 | `RoomRoutes.cpp` 的 enter 成功分支 | 排除已由 sync 处理的发起人 |
| 主动刷新或失败 | 不触发广播 | 只回请求者。主动刷新调用 `sync(ctx, false)` |
| 主动退出或到期 | 删除前复制 RoomID，删除后重新 findRoom | 房间仍在时通知剩余成员。不要再访问先前借用的房间指针 |
| 玩家断线、重连 | 当前代次断线成功后、恢复绑定后 | 公开的 connected 变化才通知其他人。旧连接迟到关闭无效 |

清理定时器每 5 秒调用一次 `RoomRoutes::cleanupExpired`。同一轮扫描先移除全部到期成员，再按房间 ID 查找仍存在的房间，各发一次最终状态。观众数量包含离线保留中的观众，因此观众掉线或恢复时无需通知其他人，到期移除或主动离开时才通知。

## 如何观察

运行 `./build/room_service`，另开终端执行 `python3 tests/test_websocket.py`。用调试器时可以只跑 `python3 tests/test_websocket.py WebSocketTests.test_room_membership`，长时间停在断点上会超过客户端的 5 秒等待时间。

1. 在 `RoomRoutes.cpp` 的 `sync(ctx, true)` 观察首次加入后的状态和投递目标，在 `respond` 观察回执。使用同一个命令 ID 重试时只执行回执路径。
2. 进入 `RoomBroadcaster::recipients`，比较入房者 ID 和当前成员的连接。在线接管后，旧连接可能仍存活，但查出来的只有新连接。
3. 在 `WebSocketSession::tryEnqueue` 观察不同的 `this` 与相同的 `frame`。回到发起人的 `readLoop` 后，自己的回执和状态才进入自己的发送队列。

以上顺序依赖当前单线程 `io.run()`。将来跨 executor 投递时，需携带并复核身份和连接代次，避免跨异步边界保存 Room 或 MessageContext 的引用。
