# Garrison Protocol

使用 C++20、Boost.Asio 和 Beast 实现独立游戏房间服务。

- [模块职责与状态所有权](docs/modules.md)
- [演化路径和验收步骤](docs/evolution.md)

## 基线

本分支提供本机 HTTP 健康检查和 WebSocket 文本回显。需要 CMake 3.20+、Boost 头文件、支持 C++20 协程的编译器和 Ninja。

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/room_service
```

在另一个终端执行 `curl -i http://127.0.0.1:8080/health`，预期返回 200 和 `{"status":"ok"}`。房间功能按演化路径在 `codex` 分支推进。

## WebSocket 回显

服务监听 `ws://127.0.0.1:8080/ws`，收到的文本只回显给当前连接。

### 已验证和未覆盖

服务运行时，在仓库根目录执行 `python3 tests/test_websocket.py`。测试使用 Python 的 `websockets` 包，本机验证版本为 16.0。测试直接连接已运行的服务。

已验证 HTTP 路由、WebSocket 握手、文本与分片、双连接有序回显、长连接配额回收、正常关闭与意外断开、断开后重新建立连接。单条最多 16 KiB，超限关闭码为 1009，二进制关闭码为 1003。

当前只有一个线程执行 `io.run()`。JSON 按原文回显，尚未解析房间指令。重连会新建会话，尚未实现身份恢复、房间广播或多线程执行。
