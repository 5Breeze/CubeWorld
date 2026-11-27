# v14.6 验证记录

本发布包在无目标板环境中完成了以下检查：

- `bootstrap_bareiron.py`、`generate_registries.py`、`pio_prepare.py` Python 语法检查；
- 生成适配文件测试，确认 `bareiron_storage.c/.h` 与组件 CMake 依赖会写入 Bareiron 组件；
- 使用固定提交中的实际 `BlockChange`/`PlayerData` 布局进行 GNU C11 主机编译；
- 首次启动创建兼容的 123536 字节 `world.bin`；
- 修改方块与玩家后只追加 2048 字节 `world.log` 页面；
- 基础快照加日志重放；
- 玩家运行时字段清理；
- 日志压缩并删除 `world.log`；
- 快照原子替换；
- 截断日志尾页检测并截断到最后一个有效 2 KiB 边界；
- CRC 正确但结构无效的整页在应用任何补丁前被拒绝；
- `world.bin` 替换在只剩 `.bak` 时自动恢复；
- `world_admin.c` 使用 32/16/8 KiB DMA 回退链后的 C11 语法检查；
- 工程静态扫描：无旧 `EMBED_FILES`，NAND 配置非 `const`，QIO 40 MHz，32 KiB 最大 SPI 传输。

尚未完成：

- ESP32-S3/ESP-IDF 5.5.3 目标工具链完整编译；
- W25N01GV 真机吞吐量测试；
- 长时间运行和真实断电压力测试；
- AP 浏览器导入/导出 32 KiB 分块真机测试。
