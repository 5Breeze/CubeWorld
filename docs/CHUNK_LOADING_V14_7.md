# v14.7 区块加载优化

本版本针对 Bareiron 固定提交 `ddb071c36f686832c580fc9b7b2fbfae8100bb32` 的即时地形生成和 TCP 发送路径进行优化，不改变 `world.bin` 中 `PlayerData` 的持久化结构，也不改变 v14.6 的 `world.bin + world.log` 增量存储格式。

## 实现内容

### 1. 区块列预计算复用

上游每生成一个 16×16×16 section，都会重新计算该 X/Z 区块列的 anchor、feature 和 16×16 高度表。一个完整区块包含 20 个有效 section。v14.7 把这些 X/Z 相关结果提升为整列上下文，同一列只计算一次，再供 20 个 section 复用。

模板：

```text
tools/templates/worldgen_tail_esp.c
```

### 2. 方块修改的按区块哈希索引

`MAX_BLOCK_CHANGES=20000` 时，不再让每个 section 和光照补丁扫描全部修改。索引使用 512 个桶，并为每个修改记录保存链表 next 索引。索引数组优先放入 PSRAM，分配失败时自动回退到原来的线性扫描。

修改方块时会同时：

- 标记哈希索引需要重建；
- 仅使对应 X/Z 区块的地形缓存失效。

模板：

```text
tools/templates/bareiron_block_index.c
tools/templates/bareiron_block_index.h
```

### 3. PSRAM LRU 区块缓存

默认缓存 16 个完整区块列：

```text
16 entries × 20 sections × 4096 bytes ≈ 1.25 MiB
```

缓存按 `world_seed + chunk_x + chunk_z` 匹配，并以 LRU 方式淘汰。某个区块发生修改时只清除该区块，不清空全部缓存。

可以在编译参数中调整：

```ini
build_flags =
    -DBAREIRON_CHUNK_CACHE_ENTRIES=24
```

24 个区块约占 1.88 MiB PSRAM。

### 4. 中心 3×3 优先

玩家登录时的发送顺序改为：

```text
中心区块
→ 中心 3×3
→ 同步玩家位置，让客户端尽快结束加载画面
→ 以方形环顺序发送剩余区块
```

外围区块仍由同一个玩家服务器任务发送。没有创建额外网络任务，避免多个任务同时操作同一 socket 和 Bareiron 全局区块缓冲区。

### 5. 32 KiB TCP 聚合缓冲

区块包内大量 `writeByte`、`writeVarInt` 和小型 `send_all` 会先汇入聚合缓冲：

```text
32 KiB internal DMA
→ 16 KiB internal DMA
→ 8 KiB internal DMA
→ 32 KiB PSRAM
→ 8 KiB 普通堆
```

缓冲满或一个完整区块包结束时才调用底层 socket 发送。

该模块还使用 FreeRTOS mutex 串行化完整区块包。原因是上游 `chunk_section`、anchor 和 feature 缓冲区是全局共享对象；串行化可以防止两个玩家同时生成区块时相互覆盖。

### 6. 64 个最近区块中心历史

原上游 `VISITED_HISTORY=4` 位于 `PlayerData`，直接扩大它会改变玩家存档结构。v14.7 保留原字段不变，另外增加每玩家 64 项的运行时历史：

```text
bareiron_recent_chunks.c
```

该历史不写入 `world.bin`，因此升级和降级都不需要迁移玩家数据。

## 构建

首次生成 Bareiron：

```powershell
python tools\generate_registries.py
```

已有 `components\bareiron` 时应用 v14.7 补丁：

```powershell
python tools\bootstrap_bareiron.py
```

完整清理并编译：

```powershell
Remove-Item .\.pio -Recurse -Force -ErrorAction SilentlyContinue
pio run
pio run -t upload --upload-port COM35
pio device monitor -p COM35 -b 115200
```

也可以运行：

```powershell
powershell -ExecutionPolicy Bypass `
  -File .\tools\enable_fast_chunks.ps1 `
  -UploadPort COM35
```

## 预期日志

第一次生成区块时可能出现：

```text
I (...) block_index: chunk hash index enabled: buckets=512, changes=...
I (...) chunk_cache: PSRAM section cache enabled: entries=16, bytes/entry=81920
I (...) chunk_tx: aggregated chunk TCP buffer: 32768 bytes
```

缓存命中不会逐次打印，避免串口日志反过来拖慢区块加载。

## 数据兼容性

- 不改变 `BlockChange` 和 `PlayerData` 的磁盘结构；
- 不改变 v14.6 增量日志格式；
- 不格式化 W25N01GV；
- 旧版固件可以继续读取最近一次压缩后的 `world.bin`；
- 降级前仍建议让 v14.6/v14.7 完成一次日志压缩。

## 验证范围

工程内提供：

```powershell
python tools\validate_chunk_loading.py
```

该脚本检查补丁模板、Bootstrap 挂接、C11 主机语法、区块索引、缓存失效、64 项历史和 32 KiB 聚合发送。目标板上的真实首次进入时间、多人并发、Wi-Fi 吞吐和长时间稳定性仍需实机测试。

## v14.7.1 PlatformIO bootstrap fix

`send_all()` contains mutually exclusive preprocessor branches. v14.7 used a
raw brace matcher on the un-preprocessed source, which counted both branch
opening braces and could report an unterminated function. v14.7.1 inserts the
chunk-stream hook directly after the pinned function signature and is safe to
run repeatedly from `pio_prepare.py`.

## v14.7.2 repeated procedures patch fix

The C function-span scanner now ignores line comments, block comments, string literals, and character literals. The `spawnPlayer()` patch uses the center chunk call as a structural fallback and recognizes previously patched v14.7/v14.7.1 variants. Repeated PlatformIO pre-build runs therefore do not require restoring or deleting `components/bareiron/src/procedures.c`.
