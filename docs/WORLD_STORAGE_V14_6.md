# v14.6 世界存储性能设计

## 目标

v14.6 将 Bareiron 原先的周期性完整 `world.bin` 重写，改为“基础快照 + 增量日志”模型：

```text
/world/world.bin   完整基础快照，保持旧版文件布局兼容
/world/world.log   2 KiB 对齐的增量日志
```

运行中的逻辑世界等于：

```text
world.bin + 按顺序重放 world.log
```

AP 后台的玩家列表、删除玩家、世界/玩家导出及导入均通过逻辑快照接口访问，因此不会忽略尚未压缩进 `world.bin` 的日志内容。

## 2 KiB 对齐增量页

每个日志页固定为 2048 字节：

```text
32 字节页头
若干字节范围补丁记录
剩余区域填充 0xFF
```

页头包含：

- 8 字节魔数；
- 格式版本；
- 单调递增序号；
- 有效负载长度；
- 补丁记录数；
- CRC32。

每个补丁描述逻辑世界映像中的一个连续字节范围。相邻的已修改方块槽或玩家槽会自动合并，尽量减少小写入。

启动时只接受完整、序号连续且 CRC 正确的页面。断电留下的半页或损坏尾部会被忽略并截断到最后一个有效的 2 KiB 边界。

## 合并写入和 fsync 策略

游戏代码调用原有序列化接口时只设置脏标记，不立即写 NAND。大约每 15 秒扫描一次当前数据与 PSRAM 影子副本的差异，并把这一时间窗口内的多个修改合并成一批日志页。

每批日志会执行 `fflush()`，但不会每批都执行代价较高的 `fsync()`。以下任一条件满足时才进行持久同步：

- 已累计 4 批日志；
- 距上次 `fsync()` 已达到 60 秒；
- 服务器退出或显式要求强制同步；
- 即将执行日志压缩。

这在写入吞吐量与断电窗口之间取折中。最坏情况下，突然断电可能丢失尚未 `fsync()` 的最近几批修改，但不会把半写页面当作有效数据。

## 周期压缩

达到任一条件后，当前完整逻辑世界会写入新的基础快照：

- `world.log` 达到 256 KiB；
- 日志存在且距离上次压缩达到 30 分钟。

替换顺序：

```text
写入并 fsync world.bin.new
world.bin -> world.bin.bak
world.bin.new -> world.bin
删除 world.log
```

启动时会自动恢复一次被断电打断的 `.new` 或 `.bak` 替换。日志补丁是幂等的，因此即使基础快照已经替换而日志尚未来得及删除，再次重放也不会重复叠加数值。

## 缓冲区

- 基础快照读取和写入：32 KiB 分块；
- `FILE` 流本地缓冲：32 KiB；
- SPI NAND 最大单次传输：32 KiB；
- AP 导入/导出：优先 32 KiB 内部 DMA，失败后依次尝试 16 KiB、8 KiB，最后回退到 PSRAM；
- 日志页面：2 KiB 内部 DMA 优先。

FATFS 保持每文件独立缓存，关闭自动逐写 `f_sync`，并由应用层控制同步时机。

## 数据兼容性

`world.bin` 的方块区和玩家区布局没有改变，所以旧版世界文件可以直接作为基础快照读取。v14.6 新增的 `world.log` 只由本工程识别。

降级到旧固件前，应先让 v14.6 完成一次压缩，否则旧固件只能看到 `world.bin`，看不到日志中的较新修改。可正常运行服务器直到出现压缩日志，或临时把 `JOURNAL_COMPACT_BYTES` 调低后启动一次。

## 配置常量

位于生成后的：

```text
components/bareiron/src/bareiron_storage.c
```

其模板位于：

```text
tools/templates/bareiron_storage.c
```

主要常量：

```c
#define JOURNAL_COMPACT_BYTES       (256U * 1024U)
#define JOURNAL_COMPACT_INTERVAL_US (30LL * 60LL * 1000000LL)
#define JOURNAL_FSYNC_INTERVAL_US   (60LL * 1000000LL)
#define JOURNAL_FSYNC_BATCHES       4U
```

修改模板后运行：

```powershell
python tools\bootstrap_bareiron.py
Remove-Item -Recurse -Force .pio -ErrorAction SilentlyContinue
pio run
```

## 验证建议

1. 启动后修改少量方块，确认 `/world/world.log` 大小按 2048 字节递增；
2. 重启，确认修改仍能恢复；
3. 截断日志尾部后重启，确认仅忽略损坏尾页；
4. 触发压缩后确认 `world.log` 被删除，`world.bin.bak` 保留；
5. 通过 AP 导出世界，再导入并检查玩家和方块数据；
6. 在 QIO 40 MHz 下做长时间建造、重启和断电压力测试。
