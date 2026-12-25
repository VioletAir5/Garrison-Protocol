# Garrison Protocol

使用 C++20、Boost.Asio 和 Beast 实现独立游戏房间服务。

- [模块职责与状态所有权](docs/modules.md)
- [演化路径和验收步骤](docs/evolution.md)

## 可玩模式 · 烽桥守夜

[玩法、协议、断点路径与回归实验](docs/garrison.md) · [浏览器页面](examples/garrison.html) · [C++ 战斗规则](src/game/Garrison.cpp)

按下方基线构建并启动服务。在项目根目录另开终端执行 `python3 -m http.server 18765 --bind 127.0.0.1 --directory examples`，打开[本地演示](http://127.0.0.1:18765/garrison.html)。默认连接 8080，也可用 [8081 演示入口](http://127.0.0.1:18765/garrison.html?port=8081) 连接以 `GARRISON_PORT=8081` 启动的服务。

选择单人直接开始，或开 2–4 人房并分享房间码。购买武器后点击备战区和目标阵位，全员准备后由服务端结算分路战斗和联防。观众只看公开信息。原有 `coop` 联调房与计数器练习保留。

## 当前手写入口

- [视图演化记录](docs/view-evolution.md) 包含绑定代次、流序号、快照、缺帧恢复、隐私隔离及每一步的复现实验。
- [CounterGame 手写起点](docs/counter-practice.md) 包含接口职责、验收顺序和后续接线位置。先改 [CounterGame.cpp](src/game/CounterGame.cpp) 的 `join`。
- 单独运行 `cmake --build build --target counter_game_test -j 2` 和 `./build/counter_game_test 1`。五个业务入口均留给手写，当前七项练习均未通过。常规 CTest 不包含这组练习，服务不启用 `counter.v1`。

## 基线

本分支提供本机 HTTP 健康检查和 WebSocket 消息解码、路由、心跳、玩家身份恢复和房间管理。凭证由 Linux / WSL 的 `getrandom` 生成。需要 CMake 3.20+、Boost 头文件、spdlog 开发包（Ubuntu 的 `libspdlog-dev`）、支持 C++20 协程的编译器和 Ninja。

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/room_service
```

在另一个终端执行 `curl -i http://127.0.0.1:8080/health`，预期返回 200 和 `{"status":"ok"}`。`master` 分支使用下文的 `t` 消息协议。

## WebSocket 消息解码

服务地址为 `ws://127.0.0.1:8080/ws`。需要 nlohmann/json 3.11 或以上的 3.x 版本。未找到本地包时，CMake 在构建目录下载校验过的 3.11.3。

发送 `{"t":"ping","rid":0,"c":123}` 可收到 `{"t":"pong","rid":0,"c":123,"s":1790000000000}`，其中 s 是回复时的 Unix 毫秒数。非法 JSON 返回 BAD_MSG，连接保持可用。身份确认前的合法房间命令返回 `hello required`。未进房时调用 `state.resync` 或 `room.leave` 返回 `NOT_IN_ROOM`。

### 玩家身份与重连

在连接 A 上发送第一行，保存回复中的 `token`。断开 A，在 60 秒内建立连接 B，把第二行的占位值换成原凭证再发送。

```jsonl
{"t":"hello","rid":1,"name":"阿甲"}
{"t":"hello","rid":2,"name":"阿甲","token":"替换为第一次收到的完整凭证","noReplace":true}
```

- 两次都收到 `welcome`，`playerId` 相同，`resumed` 从 `false` 变成 `true`。昵称允许重复，恢复使用原昵称。凭证只放在握手消息中，避免写入 URL 和日志。
- 原连接仍在线时，`noReplace:true` 会拒绝接管。省略该字段时，新连接可接管，旧连接仍能 ping，受保护命令返回 `session replaced`。每条连接只允许一次成功握手。
- 调试时依次看 `src/app/Hello.cpp`、`PlayerSession::bind()`、`MessageContext::bindPlayer()` 和 `requireAuth()`。连接保存当时的 `epoch`，每次绑定时玩家的代次加一。旧连接的关闭回调无法撤销新绑定。
- 服务端检测到断线后开始计时，满 60 秒拒绝恢复，每 5 秒清理一次过期索引。凭证无效、过期或受在线保护时均返回 `resume rejected`。进程重启后原身份失效。
- 恢复成功且仍在房间时，先收到 `welcome`，再收到原房间的 `room.state`。服务端按请求独立确认 `cmd.v1` 和 `view.v1`。恢复时若同时携带 `gp.roomId` 和 token，须协商 `view.v1`，且房间实例必须匹配。暂不支持 `claimAt`。

### 两个客户端联调

运行 `./build/room_service` 时，旧版 `coop` 联调房默认有两个参战席位。四人测试用 `GARRISON_ROOM_CAPACITY=4 ./build/room_service`。容量由服务端设置，支持 2 和 4。观众不占席位。

连接 A 依次发送两条消息，等待 `welcome` 后再建房。

```jsonl
{"t":"hello","name":"Alice","rid":1}
{"t":"room.create","mode":"coop","rid":2}
```

建房成功后收到两帧。玩家 ID 和房码以下面的示例值代替。

```jsonl
{"t":"ok","rid":2}
{"t":"room.state","code":"0001","mode":"coop","seats":[{"seat":0,"playerId":"p1","name":"Alice","connected":true},null],"spectatorCount":0}
```

连接 B 先握手，再用 A 收到的实际房码加入。观战时把 `room.join` 换成 `room.spectate`。

```jsonl
{"t":"hello","name":"Bob","rid":1}
{"t":"room.join","code":"0001","rid":2}
```

- B 先收到 `ok(rid=2)`，再收到一条 `room.state`。A 和同房其他在线成员自动收到同一份公开状态，不带 `rid`。A 仍可发送 `{"t":"state.resync","rid":3}` 单独刷新。
- B 用 `{"t":"room.leave","rid":4}` 主动退出。B 只收到 `ok`，剩余成员自动收到更新后的 `room.state`。最后一名成员退出才销毁房间，观众也算成员。
- 玩家断开连接时保留席位并推送 `connected=false`。恢复后推送 `connected=true`。在线接管和观众保留期内的断线重连都不会改变公开状态。离线满 60 秒不能恢复，随后一次 5 秒周期的清理会释放席位。进程重启后房间和身份均丢失。
- 未协商 `cmd.v1` 时，省略 `rid` 就省略 `ok`，状态帧和错误照常发送。此时带 `gp.commandId` 的房间写入会被拒绝。
- 房间错误包括 `ALREADY_IN_ROOM`、`ROOM_FULL`、`ROOM_NOT_FOUND`、`NOT_IN_ROOM` 和 `ROOM_LIMIT`。同一身份只能属于一个房间。

### 视图同步

请求 `hello.gp.caps=["view.v1"]` 并收到确认后，建房、加入、观战、重连或 `state.resync` 均为本人新建流。当前快照只有一条 `room.state`，附带 `gp.roomId`、`gp.stream`、`gp.seq=1` 和 `gp.snapshotEnd=true`。普通更新沿用流并连续编号。回执、错误和重复命令不占号。未协商时继续返回原格式。详见[视图演化记录](docs/view-evolution.md)。

### 房间命令重试

在 `hello` 中请求 `cmd.v1`，并在 `welcome.gp.caps` 确认后启用。以下请求演示同一建房意图重发一次。

```jsonl
{"t":"hello","name":"Alice","rid":1,"gp":{"caps":["cmd.v1"]}}
{"t":"room.create","mode":"coop","rid":2,"gp":{"commandId":"create-1"}}
{"t":"room.create","mode":"coop","rid":3,"gp":{"commandId":"create-1"}}
```

首次成功返回带 `gp.commandId` 和 `gp.roomId` 的 `ok`，随后发送 `room.state`。重试只返回原回执，使用新的 `rid`。需要当前状态时发送 `state.resync`，带 `rid` 的刷新回执也提供当前房间实例 ID。

- 建房、加入、观战和退出必须带 `rid` 与 `gp.commandId`。退出还要带服务端签发的 `gp.roomId`，例如 `{"t":"room.leave","rid":4,"gp":{"commandId":"leave-1","roomId":"r1"}}`。房码可能复用，退出前校验实例 ID。
- 在同一身份下，命令 ID 与规范化后的操作和参数绑定。相同请求复用成功或业务失败回执，不重复广播。改参数返回 `BAD_MSG` 与 `gp.reason=COMMAND_CONFLICT`。同一身份下达新意图需要新 ID。
- 回执由 `PlayerSession` 持有，生效 120 秒，每人至多 1024 条。满额时只拒绝新写入并返回 `RATE`。同进程内恢复原身份并重新协商能力后可以重试。超过窗口、身份失效或进程重启后，先确认当前状态，不自动重发。
- 调试时依次看 `RoomRoutes.cpp` 的 `roomWrite`、`CommandReceipts::run` 和 `MessageRouter.cpp` 的 `encode`。第一次会进入房间处理函数，重试命中回执时会跳过处理函数，最后由编码器填入本次请求号。

### 消息路由

`src/app/Routes.cpp` 中的 `makeRouter()` 在启动时注册路由，`main()` 持有一张只读路由表。所有连接复用这张表。每条连接在 `serve()` 中持有自己的 `SessionContext`，每条匹配的消息都有独立的 `MessageContext`。

```cpp
auto auth = router.group("");
auth.use(requireAuth);

auto room = auth.group("room");
room.on("join", available(handlers.joinRoom));
```

- `group()` 复制父组当前的中间件，非空前缀用点拼接。上面的完整消息名是 `room.join`。
- `on()` 保存此刻的完整调用链，之后的 `use()` 不改变已经注册的路由。重复注册同名路由或传入空函数会抛异常。
- `next()` 执行余下的处理函数，返回后可统计耗时。仅从中间件返回会继续执行后续函数。拦截并回复使用 `return ctx.abortWithError("BAD_MSG", "hello required");`。单独 `abort()` 且没有回复时不发送消息。
- `ctx.reply()` 设置一次回复。路由器统一处理 rid，无 rid 的 ok 不发送，pong 和错误仍发送。异常、重复回复、非中止路径漏掉回复均返回 INTERNAL。
- 新增消息时先在 `MessageDecoder` 定义合法字段，再在 `makeRouter()` 选择分组并注册。解码失败在进入中间件前返回。中间件和处理函数同步执行，禁止将 `MessageContext&` 保存到异步任务。后续投递房间命令时应复制必要的身份和命令数据。

| 请求 | 入口 | 条件 |
| --- | --- | --- |
| ping | ping | 无需身份 |
| hello | makeHelloHandler | 新建或恢复玩家身份 |
| room.create、room.join、room.spectate、room.leave | createRoom、joinRoom、spectate、leaveRoom | 已绑定身份 |
| state.resync | resync | 已绑定身份 |
| g.order、g.ready | 卫戍整备和准备 | 已绑定身份，协商 cmd.v1、view.v1、garrison.v1，具有参战席位 |
| gp.counter.inc | 计数器练习 | 预留 counter.v1，当前未启用 |
| gp.chat.send | sendChat | 已绑定身份，已协商 cmd.v1、view.v1 和 chat.v1 |

`RouteHandlers` 用于接入业务函数。`src/app/RoomRoutes.cpp` 使用已确认的身份调用房间模块。处理函数通过 `ctx.reply()` 设置唯一回执，`ctx.push()` 追加不带 rid 的状态帧。路由返回有序帧列表，由当前连接的发送队列依次写出。

服务使用 spdlog，日志带时间、级别和线程 ID。启动地址输出到 stdout，运行时诊断输出到 stderr。路由日志默认关闭，使用 `GARRISON_LOG_MESSAGES=1 ./build/room_service` 开启。每条路由日志仅记录进入调用链的消息类型、中止或完成状态及同步执行耗时（微秒）。

```sh
ctest --test-dir build --output-on-failure
```

### 多端房间联调

默认端口为 8080。另开独立进程时可用 `GARRISON_PORT=8081 ./build/room_service`，页面访问 [rooms.html?port=8081](http://127.0.0.1:18765/rooms.html?port=8081)，测试使用 `GARRISON_PORT=8081 python3 tests/test_websocket.py`。两个进程各自保存房间和身份。

在仓库根目录运行 `./build/room_service`，再开一个终端运行静态页面。

```sh
python3 -m http.server 18765 --bind 127.0.0.1 --directory examples
```

打开[房间联调台](http://127.0.0.1:18765/rooms.html)，点击「一键组房」。A 建房，B 加入，C 观战。每个面板有各自的 WebSocket、身份和状态。首次操作结束后，A、B、C 应分别收到 3、2、1 条 `room.state`。

- 在首次发送后 110 秒内点 B 的「重发上条命令」。两条 `room.join` 的 `rid` 不同，`gp.commandId` 相同。收到回执后，三端状态次数应维持 3、2、1。按钮只对已协商且收到回执的写入开放，提前 10 秒关闭以预留传输时间。
- 在 A 点击「跳过一帧」，随后断开 B 再重连。A 应只发一次 `state.resync` 并重建基线，C 继续原流。独立游标测试可运行 `node tests/view-cursor.test.js`。
- 断开 B，A 和 C 应看到 B 的席位离线。在 60 秒内点「重连」恢复。刷新整个页面会丢失各端凭证。
- 点「添加客户端」让 D 创建另一间房。点击任一面板的房码可切换加入目标。让 B 退出原房间再加入 D 的房间，检查 A 和 C 有没有收到其他房间的消息。
- 消息记录按接收或发送时间倒序显示，保留最近 300 条。可筛选客户端并展开 JSON，恢复凭证已隐藏。

### 已验证和未覆盖

服务运行时，在仓库根目录执行 `python3 tests/test_websocket.py`。测试使用 Python 的 `websockets` 包，本机验证版本为 16.0。测试直接连接已运行的服务。

已验证 HTTP 路由、WebSocket 握手、文本与分片、双连接有序心跳回复、长连接配额回收、正常关闭与意外断开、断开后重新建立连接。单条最多 16 KiB，超限关闭码为 1009，二进制关闭码为 1003。

当前只有一个线程执行 `io.run()`。独立的 [Room 模块](docs/room-practice.md) 已通过建房、加入、观战、补位、跨房间互斥和空房回收测试。WebSocket 已接入建房、加入、观战、退出、房间状态查询和重连恢复。已验证[房间状态广播](docs/broadcast-practice.md)、跨房间隔离、同名玩家隔离、断线恢复、在线接管保护和旧连接迟到关闭。已验证房间命令去重、冲突拒绝和重连后重试。已验证同房混合协议、个人视图序号和快照交接。新增 `garrison` 模式已验证六波战斗、联防、观战、重连和多人准备，详见[游戏验收](docs/garrison.md)。聊天和多线程执行尚未实现。
