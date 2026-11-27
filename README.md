# Bareiron ESP32-S3 N16R8 + W25N01GV

<p align="center">
  在 ESP32-S3 N16R8 上运行的轻量级 Minecraft Java 服务器，使用 W25N01GV SPI NAND 保存世界数据，并提供独立 AP 管理后台。<br>
  A lightweight Minecraft Java server for ESP32-S3 N16R8 with W25N01GV SPI NAND storage and a standalone AP management dashboard.
</p>

<p align="center">
  <a href="#中文">中文</a> · <a href="#english">English</a>
</p>

> [!IMPORTANT]
> 本项目基于上游 [p2r3/bareiron](https://github.com/p2r3/bareiron) 修改，固定使用提交 `ddb071c36f686832c580fc9b7b2fbfae8100bb32`。本项目不是 Mojang Studios 或 Microsoft 的官方项目，也未获其认可或关联。

---

# 中文

## 项目简介

本仓库是一个 **PlatformIO + ESP-IDF** 工程，目标硬件为：

- ESP32-S3 N16R8：16 MB 内置 Flash、8 MB Octal PSRAM；
- Winbond W25N01GVZEIG：1 Gbit SPI NAND；
- GPIO17 串联 9 颗 WS2812；
- GPIO8 蜂鸣器；
- LIS2DW12 加速度计，用于双击手势。

工程将 Bareiron 适配到 ESP32-S3，并把世界数据保存到 W25N01GV 上的 FATFS：

```text
/world/world.bin
```

设备正常启动后连接家庭 Wi-Fi，并在 TCP `25565` 端口运行 Minecraft 服务器。进入独立 AP 模式后，Minecraft 服务不会启动，此时可通过浏览器管理 Wi-Fi、玩家、封禁名单、世界存档、备份恢复及人数灯光曲线。

<p align="center">
  <img src="docs/images/dashboard-overview-players.png" alt="Bareiron AP 管理中心概览和玩家管理" width="100%">
  <br>
  <sub>AP 管理中心：概览、玩家管理与在线人数灯光曲线。</sub>
</p>

## 主要功能

- 使用 Espressif `spi_nand_flash`、Dhara 和 FATFS 管理 W25N01GV；
- 世界文件和玩家数据保存在外部 NAND，而不是内部 Flash；
- 启用 8 MB Octal PSRAM，承载 Bareiron 的大型运行数据；
- STA Wi-Fi、NVS 配置保存、失败自动进入 AP；
- 独立 AP 管理模式，避免运行中的 Minecraft 线程与网页管理并发；
- Minecraft/PCL 服务器列表显示“在线人数 / 最大人数”；
- 玩家单个删除、勾选批量删除、全部删除；
- 玩家封禁、解封及“封禁并删除”；
- 世界和玩家数据分离导入、导出，并进行版本与 CRC32 校验；
- 一键清空世界方块修改，同时保留玩家资料；
- 0～16 人 WS2812 灯光关键点；未定义人数在相邻关键点间平滑插值；
- LIS2DW12 双击切换灯光与蜂鸣器，连续手势重启进入 AP；
- 中英双语、侧边栏和毛玻璃风格管理页面。

## 硬件引脚

| 功能 | ESP32-S3 GPIO |
|---|---:|
| 蜂鸣器 BEEP | 8 |
| W25N01GV IO3 / HOLD# | 9 |
| W25N01GV CS# | 10 |
| W25N01GV IO0 / MOSI | 11 |
| W25N01GV CLK | 12 |
| W25N01GV IO1 / MISO | 13 |
| W25N01GV IO2 / WP# | 14 |
| I2C SCL | 15 |
| I2C SDA | 16 |
| WS2812 数据 | 17 |
| LIS2DW12 INT1 | 18 |
| USB D- / D+ | 19 / 20 |
| BOOT | 0 |

原理图副本位于 `docs/schematic.png`。

## 软件环境

推荐使用以下版本：

| 项目 | 版本或要求 |
|---|---|
| PlatformIO Core | 支持 `espressif32 6.13.0` |
| Espressif32 Platform | `6.13.0` |
| ESP-IDF | `5.5.3` |
| Python | `3.10+` |
| Java | **21** |
| Node.js | `18+` |
| Git | 用于下载 Bareiron 源码 |

首次生成注册表时，需要访问 GitHub 和 Mojang 下载服务器。Windows 下建议使用 VS Code + PlatformIO，并将工程放到不含中文和特殊字符的路径，例如：

```text
D:\pio\bareiron-esp32s3
```

## 编译与烧录

### 1. 获取工程

克隆或下载本仓库后，进入包含 `platformio.ini` 的工程根目录：

```powershell
cd D:\pio\bareiron-esp32s3
```

### 2. 安装外部工具

确认工具可用：

```powershell
python --version
java -version
node --version
pio --version
```

`java -version` 必须显示 Java 21。若出现 `class file version 65.0` 与 `runtime 61.0` 的错误，说明当前仍在使用 Java 17。

### 3. 首次生成 Bareiron 注册表

仅首次构建，或删除了 `components/bareiron` 后执行：

```powershell
python tools\generate_registries.py
```

脚本会：

1. 下载固定提交的 Bareiron 到 `components/bareiron`；
2. 应用 ESP32-S3、PSRAM、NAND 世界文件、玩家上限和状态响应补丁；
3. 下载并校验 Minecraft `1.21.8` 服务端；
4. 运行 Mojang 数据生成器；
5. 使用 Node.js 生成 `registries.c` 和 `registries.h`。

日常编译不需要重复执行此步骤。

### 4. 清理并编译

```powershell
Remove-Item -Recurse -Force .pio -ErrorAction SilentlyContinue
pio run
```

首次构建时，ESP-IDF Component Manager 会自动下载：

```text
espressif/spi_nand_flash 1.3.0
espressif/spi_nand_flash_fatfs 1.1.0
```

### 5. 烧录固件

将 `COM35` 替换为设备实际串口：

```powershell
pio run -t upload --upload-port COM35
```

### 6. 打开串口监视器

```powershell
pio device monitor -p COM35 -b 115200
```

正常启动时，应看到类似日志：

```text
world_nand: W25N01GV initialized: SIO, 20 MHz
world_nand: world volume mounted at /world, total=... KiB, free=... KiB
network: station IP: 192.168.0.106
server_runtime: starting bareiron Minecraft server on TCP/25565
Server listening on port 25565...
```

<p align="center">
  <img src="docs/images/serial-server-start.png" alt="串口日志中的服务器 IP、端口和启动状态" width="100%">
  <br>
  <sub>从串口日志读取服务器 IP、端口和启动状态。</sub>
</p>

## 连接 Minecraft 服务器

1. 确保电脑与 ESP32-S3 连接到同一个局域网；
2. 在串口日志中找到：

   ```text
   network: station IP: 192.168.x.x
   ```

3. Minecraft Java 版多人游戏中添加服务器；
4. 服务器地址填写：

   ```text
   192.168.x.x:25565
   ```

5. 客户端版本使用 Minecraft Java `1.21.8`。

PCL2 或 Minecraft 原版服务器列表可显示当前在线人数和网页配置的最大人数，例如 `2 / 16`。

## AP 管理模式

### 进入 AP 模式

设备在以下情况下进入 AP：

- 尚未保存 Wi-Fi；
- 启动后长时间未获得 IP；
- Wi-Fi 连续重连失败；
- 在 1 秒判定窗口内连续触发两次 LIS2DW12 双击事件。

手势触发 AP 时，设备先写入一次性启动标志，再调用系统重启。重启后仅启动 SoftAP 和管理网页，不启动 Minecraft 服务。

默认 AP 信息：

```text
SSID: Bareiron-XXXX
密码: bareiron8
管理地址: http://192.168.4.1/
```

<p align="center">
  <img src="docs/images/ap-wifi-connect.png" alt="连接 Bareiron AP" width="522">
  <br>
  <sub>连接设备创建的 Bareiron AP。</sub>
</p>

手机访问时，建议暂时关闭移动数据，避免系统因 AP 没有互联网而自动切换到蜂窝网络。

### 管理页面

浏览器打开：

```text
http://192.168.4.1/
```

侧边栏将配置分为：

- 概览；
- 玩家管理；
- 灯光曲线；
- 网络与访问；
- 世界与存储；
- 备份与恢复；
- 系统。

<p align="center">
  <img src="docs/images/dashboard-network-storage.png" alt="网络访问和世界存储配置" width="100%">
  <br>
  <sub>网络、白名单、封禁名单、世界修改槽和 NAND 文件系统状态。</sub>
</p>

#### 玩家管理

可执行：

- 删除单个玩家；
- 勾选多个玩家后批量删除；
- 删除全部玩家；
- 封禁、解封；
- 封禁并删除玩家存档。

玩家删除只修改玩家区，不清除世界方块数据。操作使用 `world.bin.new` 替换，并保留上一份 `world.bin.bak`。

#### 灯光曲线

可为在线人数 `0～16` 设置关键点，包括：

- 颜色 A；
- 颜色 B；
- 亮度；
- 波动强度；
- 动画周期。

无需定义全部人数。例如只设置 0、4、10、16 人，其他人数会在最近两个关键点之间平滑过渡。

#### 网络与访问

可配置：

- Wi-Fi SSID 和密码；
- 最大在线人数；
- 白名单；
- 封禁名单；
- 正常模式灯光；
- 玩家加入/离开蜂鸣器。

保存后设备重启，退出一次性 AP 模式并尝试连接新 Wi-Fi。

#### 世界、备份与恢复

可执行：

- 查看 `BlockChange` 槽占用和 NAND FATFS 使用量；
- 清空世界方块修改并保留玩家；
- 单独导出和导入世界；
- 单独导出和导入玩家。

<p align="center">
  <img src="docs/images/dashboard-backup-system.png" alt="备份恢复和系统页面" width="100%">
  <br>
  <sub>世界与玩家分离备份、导入恢复及返回正常模式。</sub>
</p>

导出文件为带版本、记录尺寸、记录数量和 CRC32 的备份包：

```text
bareiron-world-v1.bin
bareiron-players-v1.bin
```

导入校验成功后先写入暂存文件，再重启进行替换；上一份完整存档保留为：

```text
/world/world.bin.bak
```

Bareiron 默认周期性写回 `world.bin`，因此导出内容可能比当前内存状态稍旧。

## LIS2DW12 手势

| 手势 | 行为 |
|---|---|
| 一次双击 | 等待 1 秒后，同时切换灯光和蜂鸣器 |
| 1 秒内连续两次双击 | 保存一次性 AP 标志并重启进入独立 AP 模式 |

为了区分两种手势，单次双击的开关动作会延迟至 1 秒判定窗口结束。

## NAND 与数据安全

- NAND 以 `SIO / 20 MHz / SPI half-duplex` 运行；
- FATFS 挂载点为 `/world`；
- 首次挂载失败时可能自动格式化 NAND，格式化期间不要断电；
- `CONFIG_NAND_FLASH_VERIFY_WRITE=y` 默认开启写后回读校验；
- W25N01GV 是 NAND，不能按外部 NOR Flash 使用 `esp_flash_*`、普通分区或 `wear_levelling` API；
- Dhara 负责逻辑页映射、磨损均衡与坏块处理；
- 普通固件烧录不会主动擦除外部 NAND，但执行全片擦除、格式化或错误接线仍可能造成数据丢失。

## 常见问题

### `required program not found: node`

安装 Node.js 18 或更高版本，重新打开终端并确认：

```powershell
node --version
```

### Java 类版本不匹配

若数据生成器报告 Java 运行时版本过低，请安装 Java 21，并检查 `PATH` 和 `JAVA_HOME`。

### 中文路径导致 Kconfig 或编码错误

将工程移动到纯英文路径，并删除 `.pio` 后重新构建。

### `portal-bg.webp.S not found`

当前版本应通过 `src/portal_bg.c` 编译背景图，而不是 ESP-IDF `EMBED_FILES`。检查 `src/CMakeLists.txt` 中是否仍存在 `EMBED_FILES` 或 `portal-bg.webp`，然后删除 `.pio`：

```powershell
Remove-Item -Recurse -Force .pio -ErrorAction SilentlyContinue
pio run
```

### W25N01GV 初始化失败

检查：

- NAND 供电与封装方向；
- CS、CLK、IO0、IO1；
- WP# 和 HOLD# 是否被错误拉低；
- SPI 引脚是否与表格一致。

### 无法进入服务器

确认：

- 串口中已经出现 `Server listening on port 25565...`；
- 客户端和设备位于同一局域网；
- 使用日志中的 STA IP，而不是 `192.168.4.1`；
- 客户端版本为 Java `1.21.8`；
- 路由器或系统防火墙没有阻止局域网 TCP `25565`。

## 关键目录

```text
components/app_settings/     NVS、封禁名单和灯光曲线
components/bareiron/         生成并补丁化后的 Bareiron
src/external_world.c         W25N01GV、Dhara 和 NAND FATFS
src/network_manager.c        STA、独立 AP 与重启切换
src/server_runtime.c         Bareiron 服务器任务与玩家监测
src/status_led.c             9 颗 WS2812 和人数灯光插值
src/buzzer.c                 玩家加入/离开提示音
src/lis2dw12.c               双击中断和 AP 手势
src/web_portal.c             双语 AP 管理后台
src/world_admin.c            玩家、世界、备份与原子替换
src/portal_bg.c              编译进固件的背景图片数据
src/idf_component.yml        Espressif NAND 组件依赖
tools/bootstrap_bareiron.py  下载和补丁 Bareiron
tools/generate_registries.py 生成 Minecraft 注册表
docs/                        原理图和详细说明
```

## 上游、图片与版权说明

- Bareiron 上游仓库：[https://github.com/p2r3/bareiron](https://github.com/p2r3/bareiron)
- 本工程固定提交：`ddb071c36f686832c580fc9b7b2fbfae8100bb32`
- AP 页面背景图片来源：[Minecraft Collectibles](https://www.minecraft.net/zh-hans/collectibles?tabs=%7B%22tab%22%3A0%7D)

Bareiron 及本集成工程按 GPL-3.0 发布。Minecraft 名称、图像和相关资产的权利归其各自权利人所有。来源标注不代表获得再授权；公开发布或重新分发仓库内的背景图片前，请自行确认具有相应使用权限。

---

# English

## Overview

This repository is a **PlatformIO + ESP-IDF** project targeting:

- ESP32-S3 N16R8 with 16 MB internal flash and 8 MB Octal PSRAM;
- Winbond W25N01GVZEIG 1 Gbit SPI NAND;
- nine daisy-chained WS2812 LEDs on GPIO17;
- a buzzer on GPIO8;
- a LIS2DW12 accelerometer for double-tap gestures.

It ports and patches [p2r3/bareiron](https://github.com/p2r3/bareiron), pinned to commit `ddb071c36f686832c580fc9b7b2fbfae8100bb32`. World and player data are stored in the NAND FATFS volume at `/world/world.bin`.

In normal mode the device joins the configured Wi-Fi network and starts the Minecraft server on TCP port `25565`. In standalone AP mode the game server remains stopped while the browser dashboard manages Wi-Fi, players, bans, world data, backups, and player-count lighting curves.

## Highlights

- W25N01GV support through Espressif SPI NAND, Dhara, and FATFS;
- PSRAM-backed Bareiron runtime data;
- Wi-Fi STA mode with NVS persistence and AP fallback;
- standalone AP management mode entered through reboot;
- server-list online/max player count support;
- per-player, selected-player, and all-player deletion;
- ban, unban, and ban-and-delete operations;
- separate world/player export and import with version and CRC32 validation;
- world reset while preserving player records;
- configurable WS2812 keyframes for 0–16 online players with interpolation;
- bilingual glass-style dashboard with sidebar navigation.

## Requirements

| Item | Version or requirement |
|---|---|
| PlatformIO / Espressif32 | `6.13.0` |
| ESP-IDF | `5.5.3` |
| Python | `3.10+` |
| Java | **21** |
| Node.js | `18+` |
| Git | Required for fetching Bareiron |

Use an ASCII-only project path on Windows, for example:

```text
D:\pio\bareiron-esp32s3
```

## Build and Flash

### 1. Generate Bareiron registries

Run this once on a fresh checkout, or whenever `components/bareiron` has been removed:

```powershell
python tools\generate_registries.py
```

The script downloads the pinned Bareiron revision, applies the ESP32/NAND/PSRAM patches, downloads the Minecraft `1.21.8` server data generator, and generates `registries.c` and `registries.h`.

### 2. Build

```powershell
Remove-Item -Recurse -Force .pio -ErrorAction SilentlyContinue
pio run
```

### 3. Flash

Replace `COM35` with the actual serial port:

```powershell
pio run -t upload --upload-port COM35
```

### 4. Monitor

```powershell
pio device monitor -p COM35 -b 115200
```

A successful boot ends with messages similar to:

```text
network: station IP: 192.168.x.x
server_runtime: starting bareiron Minecraft server on TCP/25565
Server listening on port 25565...
```

## Connect from Minecraft

1. Connect the client and ESP32-S3 to the same LAN.
2. Read the STA IP from the serial log.
3. Add `192.168.x.x:25565` as a multiplayer server.
4. Use Minecraft Java Edition `1.21.8`.

The vanilla server list and PCL2 can display the current and configured maximum player counts, such as `2 / 16`.

## AP Management Mode

The device enters AP mode when no Wi-Fi credentials are stored, Wi-Fi connection repeatedly fails, or two LIS2DW12 double-tap events are detected within the one-second gesture window.

Default access point:

```text
SSID: Bareiron-XXXX
Password: bareiron8
Dashboard: http://192.168.4.1/
```

AP mode is entered through a system restart. Only SoftAP, DHCP, and the management dashboard are started; the Minecraft server remains stopped.

The dashboard provides:

- Wi-Fi and access-control settings;
- player deletion and ban management;
- 0–16 player lighting keyframes;
- world-change and NAND usage information;
- world reset while preserving players;
- separate world and player backup/restore;
- a command to reboot back into normal mode.

## Storage and Backup

The NAND FATFS volume is mounted at `/world`. Exports are versioned containers rather than raw `world.bin` copies:

```text
bareiron-world-v1.bin
bareiron-players-v1.bin
```

Imports validate type, version, record layout, file length, and CRC32. Valid uploads are staged and applied on the next reboot before Bareiron starts. The previous complete file is retained as `/world/world.bin.bak`.

## Common Issues

### `node` is missing

Install Node.js 18 or later and reopen the terminal.

### Java class version mismatch

Install Java 21 and verify that both `PATH` and `JAVA_HOME` point to it.

### Kconfig or encoding failures on Windows

Move the repository to an ASCII-only path, delete `.pio`, and rebuild.

### `portal-bg.webp.S not found`

The current release compiles the wallpaper through `src/portal_bg.c`; it must not use ESP-IDF `EMBED_FILES`. Remove stale `EMBED_FILES` entries and clean `.pio` before rebuilding.

### The server is unreachable

Verify that the serial log contains `Server listening on port 25565...`, use the STA IP rather than `192.168.4.1`, keep both devices on the same LAN, and use Minecraft Java `1.21.8`.

## Credits and Licensing

- Upstream Bareiron repository: [https://github.com/p2r3/bareiron](https://github.com/p2r3/bareiron)
- Pinned revision: `ddb071c36f686832c580fc9b7b2fbfae8100bb32`
- AP wallpaper source: [Minecraft Collectibles](https://www.minecraft.net/zh-hans/collectibles?tabs=%7B%22tab%22%3A0%7D)

Bareiron and this integration are distributed under GPL-3.0. Minecraft names, images, and related assets belong to their respective rights holders. Attribution does not itself grant redistribution rights; verify that you have permission before publishing or redistributing the bundled wallpaper.
