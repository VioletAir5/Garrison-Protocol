# 烽桥守夜 · 从一次购买读懂游戏服务器

这是 Garrison Protocol 的原创协作守城模式 `garrison`。参考 [Stronghold-Protocol 玩法指南](https://github.com/sganggs/Stronghold-Protocol/blob/main/docs/PLAYING.md) 中的整备、布阵、自动战斗与联防思路。武器、路线、关卡、经济和战斗公式在本项目内独立设计。这里使用本仓库的协议扩展，不保证能连接参考项目的客户端。

## 先打一局

在 WSL 项目根目录执行，构建依赖见 [README](../README.md)。

```sh
cmake -S . -B build -G Ninja
cmake --build build -j 2
GARRISON_PORT=8081 ./build/room_service
```

另开终端，仍在项目根目录执行。已经有同端口的示例页服务时直接使用即可。

```sh
curl -fsS http://127.0.0.1:8081/health
python3 -m http.server 18765 --bind 127.0.0.1 --directory examples
```

打开 [本机守桥页面](http://127.0.0.1:18765/garrison.html?port=8081)。省略 `?port=8081` 时页面会连接 8080。页面和 WebSocket 都仅用于本机演示。每个标签页独立握手，适合模拟多端。

1. 选单人，创建房间。开局有 9 金，按顺序买下连弩、霜灯、轨炮。
2. 点击备战区的一件武器，再点目标。先把三件放到页面上的阵位 2、3、4。只购买不部署，武器不会攻击。
3. 点准备迎敌。在战报里对照本路击杀、联防救下和最终漏伤。第二波起优先合并相同武器，再考虑填满金色联防位。
4. 想看失败，另开单人局，连续两次空阵准备。桥防从 5 降到 1，再降到 0。离房即可新开一局。
5. 想看合作，开双人房，把四位房间码填到第二个标签页，第三页选只读观战。试试让一人布置联防炮，另一人空阵。再让其中一名玩家断开 WebSocket，观察准备人数和队友的商店。

**恢复限制**　演示页只在当前标签页内存里保留凭证。断线后用“恢复连接”，刷新或关闭页面会丢失凭证。测试断线时可以在该页面开发者控制台执行 `ws.close()`，也可以暂时断开网络。不要把 token 放进地址、截图或共享日志。

## 游戏规则和可调参数

每个房间有 1–4 个固定参战席位，初始桥防为人数乘 5。每个席位独立持有金币、商店和阵容。六波共用同一座桥。只要还有一名玩家未到、掉线或未准备，全队就停留在整备阶段。已准备者须先取消准备才能改阵。

| 武器 | 协议值 | 花费 | 单次伤害 | 间隔 / 拍 | 射程 | 特性 |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| 连弩 | bolt | 2 | 2 | 1 | 2 | 快速单体 |
| 霜灯 | frost | 3 | 2 | 2 | 3 | 命中后 4 拍内偶数拍不移动 |
| 轨炮 | rail | 4 | 6 | 3 | 4 | 无视护甲 |
| 火铳 | mortar | 4 | 5 | 3 | 3 | 目标周围距离不超过 2 的敌人同受伤害 |

- 商店下标为 0–2。买入时放进第一个空备战位。刷新消耗 1 金，解除冻结。冻结免费，保留当前整页一次，包括已售空的位置。
- 全部位置统一编号。0–3 在个人路线上，对应坐标 1、4、7、10。4 是全队联防位。5–8 是备战区。页面的人类可读编号从 1 开始，协议从 0 开始。
- 移动到空位即部署或撤回。两个同种同星合到目标位并升一星，最高三星，其余情况交换。每升一星，基础伤害翻倍。卖价为该星级投入的总基础价格除以 2 向下取整。
- 进入下一波时，每人加 6 金。该路经联防后没有漏伤，再加 1 金。清除准备，刷新未冻结的商店，消耗冻结标记。

| 波次 | 每路敌人数 | 普通生命 | 护甲 | 末位首领生命 |
| --- | ---: | ---: | ---: | --- |
| 1 | 4 | 8 | 0 | 无 |
| 2 | 5 | 12 | 0 | 无 |
| 3 | 6 | 14 | 1 | 24 |
| 4 | 7 | 21 | 1 | 无 |
| 5 | 8 | 28 | 1 | 无 |
| 6 | 9 | 30 / 39 / 48 / 57 | 2 | 58 / 76 / 94 / 112 |

末波数值按 1、2、3、4 人排列。首领替换最后一只敌人。普通漏敌扣 1，首领扣 3。桥防最低为 0。各路的伤害保留原始值，因此致命一波的总漏伤可能大于实际扣血。

## 读代码的顺序

### 1. 房间、身份和对局分别活多久

先看 [Room](../src/room/room.hpp) 和 [Room::play](../src/room/room.cpp)。RoomManager 拥有房间，Room 按值保存成员。只有选择 garrison 的房间才构造 `std::optional<game::Garrison>` 里的实例。这样旧 coop 房间仍能做纯联调，房间释放时也没有额外的对局索引要清理。

一个玩家可以换连接，一个房间码可以被回收，一个位置也可能换人。服务器先用当前连接绑定的身份找房间，再从成员类型取席位。观众没有席位。即使消息带上别人的 playerId、seat 或伪造金币，这些字段也不会进入 [Order](../src/game/Garrison.hpp)。战斗库只接收服务端确认的席位以及操作值，完全不需要知道 socket、JSON 或恢复凭证。

### 2. 跟一次购买，观察失败是否改变状态

用 Debug 构建和 VS Code 的 GDB 调试器，在下列位置设断点。第一次先只跟踪一个标签页，第二次开两个标签页对照。

| 断点 | 值得观察的变量 | 能回答的问题 |
| --- | --- | --- |
| [decodeCommand](../src/protocol/MessageDecoder.cpp) | input、fields、gp | 哪些字段真的进入命令？ |
| [roomWrite](../src/app/RoomRoutes.cpp) 和 [CommandReceipts::run](../src/session/CommandReceipts.cpp) | id、intent、found | 相同命令重发还会执行吗？ |
| [playOrder](../src/app/GarrisonOrders.cpp) | peer、instance、member | 身份和席位在哪里确定？ |
| [Garrison::apply](../src/game/Garrison.cpp) 的 Buy 分支 | line.gold、offer、free | 哪一行开始修改状态？ |
| [garrisonViews](../src/app/GarrisonViews.cpp) | viewer、audience | 为什么队友收不到购买结果？ |
| [WebSocketSession](../src/net/WebSocketSession.cpp) | m_pendingCount、m_pendingBytes | 为什么进入队列不代表送达？ |

买第一把连弩时，确认位置、库存、金币和备战区空间之后，才构造武器、扣金币、清空商品。预期 9 金变 7 金，商品 0 为 null，位置 5 装入一星连弩。用一个新的 commandId 再买同一位置会得到 EMPTY。可以在第二次失败前后查看整个 Line，金币和阵容都应相同。

### 3. 跟最后一个人的准备，观察结算只发生一次

```mermaid
sequenceDiagram
    participant A as 玩家甲
    participant R as Room 路由
    participant G as Garrison
    participant B as 玩家乙
    participant W as 观众
    A->>R: g.ready 第 1 波
    R->>G: apply(甲席位, Ready)
    G-->>R: Team，仍在第 1 波
    R-->>A: ok，公开状态和甲的私有状态
    R-->>B: 公开状态和乙的私有状态
    R-->>W: 公开状态
    B->>R: g.ready 第 1 波
    R->>G: apply(乙席位, Ready)
    G->>G: resolve，分路战斗，联防，统一扣血
    G-->>R: Team，进入下一波或终局
    R-->>B: ok，公开状态和乙的私有状态
    R-->>A: 公开状态和甲的私有状态
    R-->>W: 公开状态
    B->>R: 重发同一命令
    R-->>B: 返回已有回执
```

箭头表示各连接应看到的内容，跨连接的到达先后没有保证。现有进程只有一个线程运行 `io.run()`。从查回执到 apply、resolve 和构建视图，中途没有协程挂起点。两条同时到达的准备请求会顺序处理。先到者只锁定自己的阵容，最后一人触发全席位检查。结算完成时已经重置准备，且回合已递增或进入终局。给同一波换 commandId 再准备也会被回合或终局检查拦住。

**调试实验**　在 resolve 设断点，两个页面几乎同时准备，应只停一次。继续单步走到 fight，双人局会先后处理两路，再进入联防。第一波空阵时两路各漏 4，10 点桥防剩 2。观众会看到一份包含两路的战报。

### 4. 战斗为何可重复

读 [Garrison.cpp](../src/game/Garrison.cpp) 的 deal、fight、resolve 和 currentWave。

- 开局三件商品固定。后续发牌使用房间实例的数值 ID 和席位初始化各自的 32 位伪随机序列，用高两位选武器。甲多刷一次不会消耗乙的随机数。房间编号可预测，适合调试，不适合有价值的抽奖。
- 一拍是一次整数模拟循环。每条路长 12，每 3 拍来一个敌人。到达出生拍后可被选中。按阵位从小到大攻击，再移动。优先瞄准射程内位置最靠前的敌人，同位置先出生者优先。攻击力乘星级倍率后减护甲，至少造成 1 点。没有目标不进入冷却。
- 敌人越过出口时先保留剩余生命、护甲、原路和漏伤。按席位再按出生顺序排进长 7 的联防路线，每拍进入一只，重置位置和减速。所有联防位都在坐标 3，按席位顺序射击。最后才扣全队桥防，联防救下的敌人按来源路归账。
- 最慢只能降到半速，因而循环上界可取最后出生拍加两倍路线长度再加 1。单条路线至多 9 敌，四人联防至多 36 敌。战报的 laneTicks 是各路用拍数的最大值，relayTicks 是联防拍数。它们不代表进程耗时。
- 桥防归零优先判 LOST，否则末波结束判 WON，未结束则回到 PREP。战斗在一次调用内完成，客户端目前收到战报，不会逐帧看到移动。currentWave 同时用于预告和实际生成敌人，避免界面和战斗各抄一张数值表。

### 5. 为什么要分开身份、回执、回合和视图

| 标识 | 有效范围 | 常见误用 |
| --- | --- | --- |
| rid | 一次请求和响应 | 重试可以换 rid，不能靠它防重复购买 |
| gp.commandId | 同一逻辑玩家的一次写入意图 | 断线重试要复用，真正想再买一次要换新值 |
| gp.roomId | 一个房间实例 | 房间码只负责查找，不能保护旧局命令 |
| gp.round | 命令所属波次 | 旧波次的新命令不能推进下一波 |
| epoch | 服务端的玩家绑定代次 | 旧连接迟到的关闭回调无权让当前玩家离线 |
| gp.stream 和 gp.seq | 本次订阅及其可见帧 | 不同人看见的帧不同，不能比较两人的 seq |

[CommandReceipts](../src/session/CommandReceipts.hpp) 每个玩家最多保留 1024 条回执，有效期 120 秒。按消息类型和解码后的有效字段比较意图。相同 ID、相同意图只重发回执，换内容返回 COMMAND_CONFLICT。未过期的回执满了会返回 RATE。缓存不负责重发所有视图，缺状态应请求快照。过期后没有永久去重保证，进程重启后身份、回执和对局都消失。

[RoomBroadcaster](../src/app/RoomBroadcaster.cpp) 先确定本房间接收者，再按各自身份生成视图。普通买卖只给本人 m.private。准备变化发 m.public 和每位玩家自己的 m.private，观众只收前者。队友的购买不会消耗我的 seq。每条连接的发送上限为 128 条、256 KiB，排队失败不回滚已经执行的操作。慢客户端断开后靠新快照恢复。这个限制控制单连接积压，不代表已做过大规模并发压测。

[ViewCursor](../examples/view-cursor.js) 在 welcome 恢复成功或对应的 ok 之后接收新流。快照从序号 1 的 room.state 开始，随后是 m.public，玩家再收 m.private。最后一帧的 gp.snapshotEnd 为 true。先拼完整的新快照再替换旧视图。进入下一波时清除上一波的私有阵容，避免把新回合和旧商店拼在一起。

**掉线与离房**　掉线取消本人的准备，保留阵容 60 秒。队友照常整备。令牌过期后由清理任务移除成员，扫描间隔约 5 秒。主动离房或过期时，若还未结算第一波，其他人取消准备且可以补位。已经结算过且仍在整备时，整局转为 ABORTED，禁止中途补位。观众退出不会中止对局。终局保留战报直到房间为空。

## 协议练习

打开 `ws://127.0.0.1:8081/ws`，每行一帧，依次等待回复。将示例 r1 换成建房响应中真实的 gp.roomId。

```jsonl
{"t":"hello","rid":1,"name":"甲","gp":{"caps":["cmd.v1","view.v1","garrison.v1"]}}
{"t":"room.create","rid":2,"mode":"garrison","players":1,"gp":{"commandId":"create-1"}}
{"t":"g.order","rid":3,"op":"buy","from":0,"gp":{"commandId":"buy-1","roomId":"r1","round":1}}
{"t":"g.order","rid":4,"op":"move","from":5,"to":1,"gp":{"commandId":"deploy-1","roomId":"r1","round":1}}
{"t":"g.ready","rid":5,"ready":true,"gp":{"commandId":"ready-1","roomId":"r1","round":1}}
{"t":"state.resync","rid":6}
```

| 消息 | 参数和前置条件 | 成功时可观察到的内容 |
| --- | --- | --- |
| hello | name，gp.caps，恢复时加 token，可附 gp.roomId | welcome 返回身份、凭证和已协商能力，恢复房间时紧跟快照 |
| room.create | mode 为 garrison，players 为 1–4 的整数 | ok 和快照，room.state.code 可分享 |
| room.join / room.spectate | code 为房间码字符串，保留前导零 | 玩家或只读观众快照 |
| g.order | buy 带 from，move 带 from 和 to，sell 带 from，freeze 带布尔 value，reroll 无额外参数 | ok，有变化才发本人 m.private |
| g.ready | ready 为布尔值 | ok，有变化才发全队进度 |
| state.resync | rid | ok 和新流快照 |
| room.leave | gp.roomId | ok，仍在房间的成员收到更新 |

写操作都带 rid 和 gp.commandId。g.order、g.ready 还要带 gp.roomId 和 gp.round。握手缺少 cmd.v1 或 view.v1 时不会启用 garrison.v1。回复错误先看 code，再看 gp.reason。例如 `WRONG_PHASE` 配合 `STALE_ROUND` 提示先同步新回合。观众写入返回 SPECTATOR，备战区满返回 BENCH_FULL，已准备时改阵返回 LOCKED。所有操作都由服务器结算。

## 演化记录和回归

| 现象 | 怎么定位 | 处理和复现 |
| --- | --- | --- |
| 极大整数可能变成合法格子 | JSON 无符号数和有符号上界直接比较，随后窄化为 int | 先验证类型，再取 uint64_t 比较范围，最后转 int。用 2 的 63 次方、负数、布尔值和小数测试 |
| 队友离房后自己仍显示准备 | 领域模型已取消全员准备，成员广播只更新了公开状态 | 离房和过期清理同时刷新每个玩家自己的私有视图。首波前补位后能继续操作 |
| 总通关数掩盖单人困难 | 保持同一策略、同一组种子，把统计按人数拆开 | 只让末波生命随固定人数变化，测试分别统计各规模的通关数 |

```sh
ctest --test-dir build --output-on-failure
./build/garrison_game_test
GARRISON_PORT=8081 python3 tests/test_garrison.py
GARRISON_PORT=8081 python3 tests/test_websocket.py
```

后两项需要已经运行的服务和含 websockets.sync 的 Python 环境。旧房间脚本测试四人容量时，另起服务设置 `GARRISON_ROOM_CAPACITY=4`，脚本也使用相同环境变量。新模式人数由建房的 players 指定。

- [C++ 规则测试](../tests/GarrisonTest.cpp) 用种子 1–64 和 1–4 人共 256 组，逐组跑两遍，对比战报和最终阵容。脚本固定开局，之后按商品顺序优先合成同种一星，否则填入最后一个空战位。统一末波生命时分别赢 9、57、62、64 局，调整后分别赢 49、41、42、49 局，合计 181/256。这个数字仅描述该策略，不能推断真实玩家胜率。
- [真实 WebSocket 验收](../tests/test_garrison.py) 覆盖协商、伪造身份、私有视图、指令重放、多人准备、四人联防、重连、补位、终局和中止。测试的多个客户端先发准备再收回包，服务端仍按单个 I/O 线程串行执行。
- 本次另在浏览器完成单人六波并以 1 点桥防获胜，断线恢复后核对六份战报。双人加观众验证了整备、重连和失败。另用真实连接等待过期，验证开局后进入 ABORTED。这几项是手工联调记录，不在 CTest 里。

## 下一步适合自己写什么

1. **先加一项可观测数据**。为 LaneReport 增加“进入联防的敌人数”。先写断言，个人击杀加进入联防数等于该路刷怪数。再改 resolve、teamView 和页面。思考为什么不能用 damage 反推漏敌数量。
2. **验证随机流隔离**。创建相同种子的两间双人房，仅在一间让甲刷新三次。让两间的乙执行相同操作，逐项比较乙的商品。这能帮助理解全局随机数的问题。
3. **需要扩容时才拆战斗任务**。目前所有房间共用一个 I/O 线程，重模拟会影响其他房间。先量单波耗时和事件循环延迟。若要下放到工作线程，传入不可变阵容和波次，携带房间实例、回合、任务代次和路号。结果 post 回房间的串行执行器，检查房间仍存在、代次相同、该路尚未提交，收齐再联防一次。不要把 Room 指针交给工作线程。

目前没有多进程容灾、持久化、逐帧战斗回放或公开账号系统。计数器练习仍独立保留在 [手写入口](counter-practice.md)。
