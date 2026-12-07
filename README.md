# Garrison Protocol · RoomService

单进程、内存版双人房间。两个玩家各有私有计数器，共享一个回合号。观众可以看回合和本房聊天。`master` 保留 HTTP 起点与设计，`codex` 包含可运行的演示。

[模块与状态所有权](docs/modules.md) · [演化路径与验收](docs/evolution.md) · [浏览器客户端](web/index.html) · [真实协议用例](tests/ws_flow.py)

## 在 WSL 中运行

准备 Linux、CMake 3.20+、Ninja、支持 C++20 协程的编译器、Boost.Asio/Beast 头文件和 OpenSSL Crypto 开发库。仓库内附 [nlohmann/json 3.11.3](vendor/nlohmann/) 及其 MIT 许可。网页随 CMake 配置复制到可执行文件旁，读取路径依赖 Linux 的 `/proc/self/exe`。

```bash
git switch codex
cmake -S . -B build -G Ninja
cmake --build build -j2
ctest --test-dir build --output-on-failure
./build/room_service --listen 127.0.0.1 --port 8080 --node-id node-a
```

另开终端运行 `curl http://127.0.0.1:8080/health`。`/healthz` 还返回节点和本次启动标识。按 Ctrl+C 结束进程。

## 三个标签页演示

1. 在浏览器分别新开三个空白标签页，各自访问 <http://127.0.0.1:8080/>。避免使用“复制标签页”，它可能复制 `sessionStorage` 中的身份。
2. 甲创建房间。乙输入房间码加入，丙输入相同房间码选择只读观战。
3. 甲点一次“计数 +1”。甲看到 1，乙仍看到 0，丙没有私有计数或写入按钮。两人分别准备，所有页面进入第 2 轮。再次增加计数会取消自己的准备。
4. 甲模拟断线，乙继续计数并发送聊天。甲在 60 秒内点“重连房间”，检查原计数和最近聊天。主动退出会释放席位。

## 已验证

在 WSL 上通过两个 CTest 用例、真实 WebSocket 联调和慢读及重启实验。浏览器双标签页实测建房、加入、计数隔离、双方准备、断线及恢复聊天。观众权限与跨房隔离由 WebSocket 脚本验证。

```bash
# 此脚本连接上面已启动的服务。两个脚本均使用 Python 3 和 websockets 16。
python3 tests/ws_flow.py 8080
# 选择空闲端口。此脚本自行启动、停止并重启测试进程。
python3 tests/lifecycle.py ./build/room_service 18474
```

慢读实验通过缩小观众接收缓冲并停止消费触发背压，是否触发受主机 TCP 缓冲参数影响。它检查服务端溢出日志与两房进度，不提供吞吐或延迟保证。

## 使用边界

仅供本机演示。凭证是有效期两小时的随机值，持有者可以接管对应席位。请勿暴露到公网。重启后身份、房间、命令回执和聊天全部失效。尚未实现正式账号、双节点目录、摘除、持久化、故障迁移或具体卫戍玩法。
