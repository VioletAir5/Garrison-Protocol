## Why

单进程已经验证房间和重连。演化路径第 08、09 步需要验证多个 RoomService 进程的房间归属、扩容和崩溃语义。

## What Changes

新增可选的共享房间目录、跨节点创建去重、固定 WebSocket 代理路径、节点摘除和崩溃验收。直接运行 RoomService 仍使用内存目录。

## Capabilities

### New Capabilities

- `shared-room-routing` 提供跨节点房间定位和节点生命周期。

## Impact

影响目录、HTTP 与 WebSocket 入口、运行文档和集成脚本。共享目录依赖单个 Redis 与 hiredis。
