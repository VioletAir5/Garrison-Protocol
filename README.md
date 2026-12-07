# Garrison Protocol

使用 C++20、Boost.Asio 和 Beast 实现独立游戏房间服务。

- [模块职责与状态所有权](docs/modules.md)
- [演化路径和验收步骤](docs/evolution.md)

## 基线

本分支提供本机 HTTP 健康检查。需要 CMake 3.20+、Boost 头文件、支持 C++20 协程的编译器和 Ninja。

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/room_service
```

在另一个终端执行 `curl -i http://127.0.0.1:8080/health`，预期返回 200 和 `{"status":"ok"}`。房间功能按演化路径在 `codex` 分支推进。
