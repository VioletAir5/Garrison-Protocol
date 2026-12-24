# Room 练习

房间规则已实现为独立的 C++20 库 `garrison_room`。默认构建会生成 `room_test` 并注册到 CTest。应用层通过 `src/app/RoomRoutes.cpp` 调用本模块，`main.cpp` 在会话过期时清理成员。联调步骤见 [README](../README.md#两个客户端联调)。

## 从一条测试开始

在仓库根目录执行以下命令。每次修改代码都要重新构建。

```sh
cmake --build build --target room_test -j 2
./build/room_test 1
```

在 `tests/RoomTest.cpp` 查看同名场景。将末尾的数字换成 1 到 9 可选单步。去掉数字可从头检查到首个失败。建议完成每一步都运行一次全部检查。后面的步骤会用到前面的实现。

| 步骤 | 代码入口 | 验收重点 |
| --- | --- | --- |
| 1 | `Room::findMember` | 空房间查找返回空指针，不改变成员数。第 3 步再验证查找命中 |
| 2 | `Room::nextSeat` | 空房间有空位，第二席可补位，观众退出不改变席位 |
| 3 | `Room::join` | 首位观众不占席，玩家按 0、1 入席。先判重复，满员仍能观战 |
| 4 | `Room::leave` | 重复退出返回 NotInRoom，补位不改变其他玩家的座位 |
| 5 | `RoomManager::findRoom / findByCode / findByPlayer` | 空索引查询无副作用。第 6 步再检查命中 |
| 6 | `generateRoomCode / createRoom` | 创建者占 0 号席，三份索引指向同一间房，重复建房失败 |
| 7 | `RoomManager::joinRoom` | 玩家和观众都只属于一间房。失败不残留归属 |
| 8 | `RoomManager::leaveRoom` | 只剩观众仍保留，最后一人走后删除房间及索引，其他房间不受影响 |
| 9 | fourPlayers | 双人和四人房共存、观战、满员和按编号补位 |

## 写代码时的约定

- 先读 `src/room/RoomMember.hpp`。加入请求用 `JoinAs` 表达意愿。成功后 `Participant` 才拥有席位和准备状态，`Spectator` 没有这两个字段。
- `src/room/room.cpp` 维护房内成员和席位，`src/room/RoomManager.cpp` 维护房间、房码、玩家归属三张表。只有管理器可以修改受管理的房间。业务结果由 `RoomResult` 返回。
- 外部先校验身份和房码格式。传入的玩家 ID 来自会话。房码由四位大写 ASCII 字母或数字组成。用房间 ID 的低四位 36 进制数作为起点，遇到冲突就顺次试下一个号码。已有 N 个有效房码时，检查 N+1 个不同候选就一定能找到空位，除非全部 36⁴ 个号码都已占用，此时返回 NoFreeCode。房码可预测，只用于定位，不可作为身份凭证。进程内 RoomID 从 1 起递增，耗尽返回 NoFreeId。以后接协议时再把内部编号映射成协议的字符串实例 ID。
- 只在当前同步调用中借用查询指针。删除成员就会使相应指针失效。删除房间前先复制还需要的房码和 ID。
- 断开连接和主动离开分开处理。断开后保留成员，恢复成功沿用原席位。应用层每 5 秒清理一次离线满 60 秒且未重连的会话，同时让这些成员退出房间。房间库自身不启动计时器。
