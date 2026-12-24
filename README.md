# Garrison Protocol

使用 C++20、Boost.Asio 和 Beast 实现独立游戏房间服务。

- [模块职责与状态所有权](docs/modules.md)
- [演化路径和验收步骤](docs/evolution.md)

## 基线

本分支提供本机 HTTP 健康检查和 WebSocket 消息解码、路由、心跳和玩家身份恢复。凭证由 Linux / WSL 的 `getrandom` 生成。需要 CMake 3.20+、Boost 头文件、spdlog 开发包（Ubuntu 的 `libspdlog-dev`）、支持 C++20 协程的编译器和 Ninja。

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/room_service
```

在另一个终端执行 `curl -i http://127.0.0.1:8080/health`，预期返回 200 和 `{"status":"ok"}`。房间功能按演化路径在 `codex` 分支推进。

## WebSocket 消息解码

服务地址为 `ws://127.0.0.1:8080/ws`。需要 nlohmann/json 3.11 或以上的 3.x 版本。未找到本地包时，CMake 在构建目录下载校验过的 3.11.3。

发送 `{"t":"ping","rid":0,"c":123}` 可收到 `{"t":"pong","rid":0,"c":123,"s":1790000000000}`，其中 s 是回复时的 Unix 毫秒数。非法 JSON 返回 BAD_MSG，连接保持可用。身份确认前的合法房间命令返回 `hello required`。身份确认后，尚未接入的房间操作返回 `unsupported request`。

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
- 本版只恢复内存身份，`gp.caps` 返回空数组。握手暂不支持 `gp.roomId` 或 `claimAt`，携带这些字段会收到 `unsupported hello option`。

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
| g.ready、gp.counter.inc | ready、increment | 已绑定身份，已协商 cmd.v1、view.v1 和 counter.v1 |
| gp.chat.send | sendChat | 已绑定身份，已协商 cmd.v1、view.v1 和 chat.v1 |

`RouteHandlers` 用于接入业务函数。当前接入了心跳和身份握手。分发测试使用独立的测试处理函数。房间成员、角色、去重及回合检查留给业务层。

服务使用 spdlog，日志带时间、级别和线程 ID。启动地址输出到 stdout，运行时诊断输出到 stderr。路由日志默认关闭，使用 `GARRISON_LOG_MESSAGES=1 ./build/room_service` 开启。每条路由日志仅记录进入调用链的消息类型、中止或完成状态及同步执行耗时（微秒）。

```sh
ctest --test-dir build --output-on-failure
```

### 已验证和未覆盖

服务运行时，在仓库根目录执行 `python3 tests/test_websocket.py`。测试使用 Python 的 `websockets` 包，本机验证版本为 16.0。测试直接连接已运行的服务。

已验证 HTTP 路由、WebSocket 握手、文本与分片、双连接有序心跳回复、长连接配额回收、正常关闭与意外断开、断开后重新建立连接。单条最多 16 KiB，超限关闭码为 1009，二进制关闭码为 1003。

当前只有一个线程执行 `io.run()`。独立的 [Room 模块](docs/room-practice.md) 已通过建房、加入、观战、补位、跨房间互斥和空房回收测试。WebSocket 房间指令目前只校验和路由，尚未调用该模块。已验证同名玩家隔离、断线恢复、在线接管保护和旧连接迟到关闭。房间恢复、广播和多线程执行尚未实现。
