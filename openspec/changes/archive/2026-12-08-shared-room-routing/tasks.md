## 实现

- [x] 在 RedisDirectory 与 Directory 接入共享创建和查找，保持本机路径可用。
- [x] 在 HTTP、Session 和代理配置接入固定路由与节点摘除，检查本机房间生命周期。
- [x] 用两个进程、真实 Redis 和反代验证创建重试、错投、摘除、崩溃及重启。
- [x] 更新模块、演化路径与运行指南，并核对每次远端提交。

## 验收记录

- WSL 构建和两个 CTest 用例通过。单实例 WebSocket 联调、慢观众与重启实验通过。无 hiredis 构建的健康检查与 WebSocket 联调通过。
- WSL 的两个 RoomService 进程通过 Redis 6.0.16 和 Nginx 1.18.0 验证创建重试、错投、摘除、崩溃、同节点 ID 重启及 Redis 暂停。Nginx 配置检查通过。
- Redis 以本地单实例运行。集群模式的游戏状态和回执仍在所属节点内存。尚未进行长时负载测试。
