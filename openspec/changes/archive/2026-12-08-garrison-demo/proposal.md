## Why

双实例房间和计数玩法已可演示。增加一个完整的卫戍回合验证玩法、异步任务与观战扩展点。

## What Changes

建房可选 `counter` 或 `garrison`。卫戍房间提供三轮演示、两路战斗、共同联防和胜负。浏览器提供对应操作。

## Capabilities

### New Capabilities

- `garrison-demo` 双人整备、战斗、联防与一路观战。

## Impact

涉及 Room、玩法、服务端任务提交、房间预留、浏览器和验收脚本。Redis 只记录模式和定位，不保存游戏规则或对局数据。
