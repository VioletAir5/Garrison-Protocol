## ADDED Requirements

### Requirement: 固定房间所有者

系统 MUST 为同一房间返回唯一的存活权威节点。

#### Scenario: 两个节点各有一个房间

- **WHEN** 两个节点都在线，有新创建及其并发重试
- **THEN** 同一身份与命令 ID 得到原有预留，两个不同创建分布到不同节点
- **AND** 预留发布前不能加入，发布后加入、观战与恢复返回同一路径
- **AND** 错误节点返回错误且不会创建同名房间

### Requirement: 摘除与崩溃

系统 MUST 区分节点摘除与进程丢失。

#### Scenario: 摘除后杀死节点

- **WHEN** A 摘除
- **THEN** 新预留选择 B，A 的原房间继续推进并可重连
- **WHEN** A 退出且其租约过期
- **THEN** A 原房间失效且不被重建，B 的房间与新房继续可用

#### Scenario: 同 ID 启动新进程

- **WHEN** A 使用同一节点 ID 重新启动
- **THEN** A 的新启动 ID 有独立的生命周期，旧创建命令在窗口内仍无法重建旧房间

### Requirement: 共享目录故障隔离

系统 MUST 在共享目录超时时拒绝依赖目录的新请求，并允许已绑定的客户端继续推进。

#### Scenario: Redis 短暂停止响应

- **WHEN** 共享 Redis 暂停处理请求
- **THEN** 路由请求返回 503 和 directory_unavailable
- **AND** 已绑定的 B 房间无需访问 Redis 即可推进下一轮
