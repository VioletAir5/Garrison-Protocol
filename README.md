# Garrison Protocol · RoomService

双人房间支持双人计数和卫戍演示。观众可以看本房聊天和当前可见玩法状态。§master§ 保存设计和 HTTP 起点，§codex§ 提供可运行的服务。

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

## 玩一局卫戍

建房时选择「卫戍演示」。另一名玩家用房间码加入，第三个标签页可以观战并切换上路或下路。

每名玩家有 5 个资源点。整备时分配本路驻守，双方准备后自动计算两路的漏敌数。联防时可以投入剩余资源，每人每波最多 2 点。双方确认后，未抵消的漏敌会扣除基地生命。基地初始 3 点，三波后还有生命即胜利。每波结算后，两人点击「下一波」继续。

若要复现一局胜利，三波的上路驻守均分配 3 点，联防分别投入 0、1、2 点。下路驻守分配 4、5、5 点，联防都投入 0 点。第三波结算后基地剩 2 点。

## 已验证

在 WSL 上通过两个 CTest 用例、真实 WebSocket 联调和慢读及重启实验。浏览器双标签页实测建房、加入、计数隔离、双方准备、断线及恢复聊天。浏览器三标签页完成了卫戍三波胜利和观战切换。真实 WebSocket 脚本同时验证了失败、终局换席隐私、观众权限与跨房隔离。

```bash
# 此脚本连接上面已启动的服务。两个脚本均使用 Python 3 和 websockets 16。
python3 tests/ws_flow.py 8080
python3 tests/garrison.py 8080
# 选择空闲端口。此脚本自行启动、停止并重启测试进程。
python3 tests/lifecycle.py ./build/room_service 18474
```

慢读实验通过缩小观众接收缓冲并停止消费触发背压，是否触发受主机 TCP 缓冲参数影响。它检查服务端溢出日志与两房进度，不提供吞吐或延迟保证。

## 双实例演示

此模式需要 WSL 本机的 Redis、hiredis 开发库和 Nginx。安装 hiredis 后重新运行 CMake，未检测到 hiredis 的构建仍可直接运行单实例。下列命令从仓库根目录在四个终端中分别运行，端口需空闲。

```bash
redis-server --bind 127.0.0.1 --port 16379 --save '' --appendonly no
./build/room_service --node-id node-a --port 18081 --redis-port 16379 --public-host 127.0.0.1:18080
./build/room_service --node-id node-b --port 18082 --redis-port 16379 --public-host 127.0.0.1:18080
nginx -p "$PWD/build/" -c "$PWD/deploy/nginx.conf" -g 'daemon off;'
```

在浏览器打开 <http://127.0.0.1:18080/>。HTTP 入口对两节点共用，同房的 WebSocket 路径固定为 `/ws/node-a` 或 `/ws/node-b`。给 A 的进程发送 `SIGUSR1` 后，`/healthz` 的 `draining` 变为 `true`，新预留转给 B。关闭 A 会使它所有房间在 5 秒节点租约失效后不可定位。可以用以下命令独立复现，先停止上面手动运行的四个进程。

```bash
python3 tests/cluster.py ./build/room_service
# 若 Nginx 未加入 PATH，可追加 Nginx 可执行文件的绝对路径。
```

脚本验证真实 Redis、Nginx 和两个 C++ 进程，覆盖跨节点创建重试、错投拒绝、摘除、崩溃、同 ID 重启和 Redis 短暂失联。Redis 只使用本机独立演示实例。

## 使用边界

仅供本机演示。凭证是有效期两小时的随机值，持有者可以接管对应席位。请勿暴露到公网。单实例重启后身份和房间都失效。双实例下 Redis 内的演示身份按两小时 TTL 保留，所属进程退出会失去房间、回执和聊天。Redis 使用单实例，清空目录后需要重新启动两个 RoomService。HTTP 代理可能在节点退出后短暂遇到连接错误。卫戍使用固定数值验证回合流程。正式账号、持久化和故障迁移仍在后续阶段。
