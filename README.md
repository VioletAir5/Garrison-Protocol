# Garrison Protocol

使用 C++20、Boost.Asio 和 Beast 实现独立游戏房间服务。

- [模块职责与状态所有权](docs/modules.md)
- [演化路径和验收步骤](docs/evolution.md)

## 基线

本分支提供本机 HTTP 健康检查和 WebSocket 消息解码、路由与心跳。需要 CMake 3.20+、Boost 头文件、spdlog 开发包（Ubuntu 的 `libspdlog-dev`）、支持 C++20 协程的编译器和 Ninja。

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/room_service
```

在另一个终端执行 `curl -i http://127.0.0.1:8080/health`，预期返回 200 和 `{"status":"ok"}`。房间功能按演化路径在 `codex` 分支推进。

## WebSocket 消息解码

服务地址为 `ws://127.0.0.1:8080/ws`。需要 nlohmann/json 3.11 或以上的 3.x 版本。未找到本地包时，CMake 在构建目录下载校验过的 3.11.3。

发送 `{"t":"ping","rid":0,"c":123}` 可收到 `{"t":"pong","rid":0,"c":123,"s":1790000000000}`，其中 s 是回复时的 Unix 毫秒数。非法 JSON 返回 BAD_MSG，连接保持可用。当前服务尚未接入身份模块，hello 返回 unsupported request，身份确认前的合法房间命令返回 hello required。两者的错误码均为 BAD_MSG。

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
| hello | hello | 身份模块待接入 |
| room.create、room.join、room.spectate、room.leave | createRoom、joinRoom、spectate、leaveRoom | 已绑定身份 |
| state.resync | resync | 已绑定身份 |
| g.ready、gp.counter.inc | ready、increment | 已绑定身份，已协商 cmd.v1、view.v1 和 counter.v1 |
| gp.chat.send | sendChat | 已绑定身份，已协商 cmd.v1、view.v1 和 chat.v1 |

`RouteHandlers` 用于接入业务函数。当前服务只有心跳接入真实处理逻辑。分发测试使用独立的测试处理函数。房间成员、角色、去重及回合检查留给业务层。

服务使用 spdlog，日志带时间、级别和线程 ID。启动地址输出到 stdout，运行时诊断输出到 stderr。路由日志默认关闭，使用 `GARRISON_LOG_MESSAGES=1 ./build/room_service` 开启。每条路由日志仅记录进入调用链的消息类型、中止或完成状态及同步执行耗时（微秒）。

```sh
ctest --test-dir build --output-on-failure
```

### 已验证和未覆盖

服务运行时，在仓库根目录执行 `python3 tests/test_websocket.py`。测试使用 Python 的 `websockets` 包，本机验证版本为 16.0。测试直接连接已运行的服务。

已验证 HTTP 路由、WebSocket 握手、文本与分片、双连接有序心跳回复、长连接配额回收、正常关闭与意外断开、断开后重新建立连接。单条最多 16 KiB，超限关闭码为 1009，二进制关闭码为 1003。

当前只有一个线程执行 `io.run()`。已校验房间指令的格式，尚未执行房间业务。重连会新建会话，尚未实现身份恢复、房间广播或多线程执行。
