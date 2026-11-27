# v14.7 验证记录

本工程包生成时完成了以下主机侧验证：

- `bootstrap_bareiron.py` Python 语法检查；
- 新增区块模块 GNU C11 语法检查；
- 512 桶方块修改索引查询、负坐标分区和失效重建；
- PSRAM 区块缓存写入、命中和定点失效；
- 每玩家 64 项运行时历史的命中与环形淘汰；
- 32 KiB 聚合发送缓冲的跨边界 flush 与数据一致性；
- 优化版 worldgen tail 的 C11 语法检查；
- Bootstrap 关键补丁点的合成上游源码测试；
- ZIP 完整性检查。

未完成的项目：ESP32-S3 目标工具链完整编译、真实 Wi-Fi 区块吞吐、多人同时加载、长时间运行以及实际客户端首屏时间测量。

## v14.7.1 bootstrap regression fix

The host validation now applies `_patch_tools()` twice to a synthetic
`send_all()` containing the same mutually-exclusive `#ifdef/#else` brace
pattern as upstream. It verifies that the stream include and hook are each
inserted exactly once.

## v14.7.2 repeated procedures patch fix

The C function-span scanner now ignores line comments, block comments, string literals, and character literals. The `spawnPlayer()` patch uses the center chunk call as a structural fallback and recognizes previously patched v14.7/v14.7.1 variants. Repeated PlatformIO pre-build runs therefore do not require restoring or deleting `components/bareiron/src/procedures.c`.
