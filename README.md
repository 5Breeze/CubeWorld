# Bareiron ESP32-S3 N16R8 + W25N01GV

这是一个 **PlatformIO + ESP-IDF** 工程，面向 ESP32-S3 N16R8（16 MB 内置 Flash、8 MB Octal PSRAM）以及板载 **Winbond W25N01GVZEIG 1 Gbit SPI NAND**。

工程集成并补丁化 `p2r3/bareiron`，固定在提交：

```text
ddb071c36f686832c580fc9b7b2fbfae8100bb32
```

## 主要功能

- W25N01GV 使用 Espressif 官方 `spi_nand_flash` 驱动和 Dhara 磨损均衡层。
- NAND 上的 FATFS 挂载到 `/world`，Bareiron 世界文件位于 `/world/world.bin`。
- QIO 性能版本默认禁止“挂载失败即格式化”，避免信号不稳定时误删已有世界；W25N01GV 可用 FATFS 容量通常约为 117 MB。
- ESP32-S3 的 8 MB Octal PSRAM 已启用；Bareiron 大型运行数据放入外部 RAM。
- STA Wi-Fi、连接失败自动回退 AP、网页配置、NVS 保存。
- 9 颗可寻址 RGB 灯、蜂鸣器、LIS2DW12 双击手势。
- WS2812 使用 20 MHz RMT 标准化时序，并以整帧 DMA 缓冲发送；无玩家时显示可见的低亮蓝色待机灯。
- 运行时最大玩家数、用户名白名单和加入/退出提示。
- Minecraft/PCL 多人服务器列表实时显示“在线人数 / 最大人数”。
- AP 管理页显示已保存玩家、世界修改槽占用和 NAND 文件系统占用。
- 支持清空世界（保留玩家）、分离导出/导入世界与玩家数据。
- v14 AP 后台使用侧边栏、毛玻璃双语界面，并将 `src/assets/portal-bg.webp` 离线嵌入固件。
- 支持单个/勾选批量/全部删除玩家，按用户名封禁、解封或“封禁并删除”。
- 支持在线人数 0～16 的可编辑 WS2812 灯光关键点；未定义人数在相邻关键点之间平滑插值。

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
| RGB 灯数据 | 17 |
| LIS2DW12 INT1 | 18 |
| USB D- / D+ | 19 / 20 |
| BOOT | 0 |

原理图副本位于 `docs/schematic.png`。

## NAND 驱动配置

本工程使用 Espressif 官方组件：

```text
espressif/spi_nand_flash 1.3.0
espressif/spi_nand_flash_fatfs 1.1.0
```

依赖声明位于：

```text
src/idf_component.yml
```

ESP-IDF 5.5.3 使用 legacy NAND API：

```text
spi_nand_flash_init_device()
esp_vfs_fat_nand_mount()
```

不要启用 `CONFIG_NAND_FLASH_ENABLE_BDL`；BDL + FATFS 路径要求更新的 ESP-IDF。

为了先保证现有 PCB 稳定，NAND 默认运行在：

```text
QIO / 40 MHz / SPI half-duplex
```

QIO 会同时使用 CS、CLK 和 IO0～IO3，其中 GPIO14 是 IO2、GPIO9 是 IO3。程序只在复位和初始化阶段临时上拉 WP#/IO2 与 HOLD#/IO3，进入 QIO 后会释放这两个内部上拉。硬件下一版仍建议给 CS#、WP#/IO2、HOLD#/IO3 各加外部上拉。

`CONFIG_NAND_FLASH_VERIFY_WRITE=n` 默认关闭，不再对每次 NAND 写入执行额外回读校验，以提高写入吞吐量。NAND 使用 GPIO11/13/14/9 作为 IO0～IO3，以 QIO 40 MHz 工作。修改此项或 NAND 总线模式后，需要删除生成的 `sdkconfig.esp32s3_n16r8` 和 `.pio` 再编译。

## 首次准备 Bareiron 注册表

Bareiron 的 Minecraft 注册表源码需要根据原版服务端生成。需要：

- Python 3.10+
- Java 21
- Node.js 18+
- 可访问 GitHub 和 Mojang 下载服务器

建议将工程放到纯英文路径，例如：

```text
D:\pio\bareiron-w25n
```

在工程目录执行：

```powershell
python tools\generate_registries.py
```

脚本会：

1. 下载固定版本 Bareiron 到 `components/bareiron`；
2. 应用 ESP32-S3、PSRAM、`/world/world.bin`、白名单和玩家上限补丁；
3. 下载并校验 Minecraft 1.21.8 `server.jar`；
4. 运行 Mojang 数据生成器；
5. 用 Node.js 生成 `registries.c` 和 `registries.h`。

日常编译不需要重复执行，除非删除了 `components/bareiron`。

## 客户端在线人数显示

工程会在 Minecraft 的 Server List Ping 状态响应中加入：

```json
"players": {
  "max": 16,
  "online": 2
}
```

`online` 来自 Bareiron 当前已进入游戏状态的玩家数，`max` 来自网页配置中的运行时玩家上限。因此 Minecraft Java 1.21.8 和 PCL2 的多人游戏服务器列表会显示类似：

```text
2 / 16
```

该功能由生成到 Bareiron 组件中的独立模块实现：

```text
components/bareiron/src/bareiron_status.c
components/bareiron/include/bareiron_status.h
```

从旧版工程升级时，只需替换本工程的 `tools/bootstrap_bareiron.py` 并执行一次：

```powershell
python tools\bootstrap_bareiron.py
```

脚本会原地更新状态响应模块，不会重新下载 Bareiron，也不会重新生成注册表。更新后清理 `.pio` 并重新烧录。

## 编译、烧录和监视

```powershell
pio run
pio run -t upload --upload-port COM35
pio device monitor -p COM35 -b 115200
```

首次构建还会由 ESP-IDF Component Manager 下载 NAND 组件到：

```text
managed_components\
```

此 QIO 性能版本不会格式化已有或损坏的 NAND 文件系统，避免把 QIO 信号问题误判为数据损坏。若逻辑页 0 可正常读取且整页为 `0xFF`，说明这是一片从未创建 FAT 引导扇区的空白 NAND，固件会安全地完成首次 FATFS 格式化。已有 NAND 可直接升级，无需先刷 SIO 版本。

正常日志示例：

```text
world_nand: W25N01GV initialized: QIO, 40 MHz, write verify disabled
world_nand: world volume mounted at /world, total=... KiB, free=... KiB
network: station IP: 192.168.x.x
server_runtime: starting bareiron Minecraft server on TCP/25565
```

## AP 配置

设备在以下情况进入 AP：

- 尚未保存 Wi-Fi；
- 启动后 20 秒仍未获得 IP；
- Wi-Fi 连续重连失败；
- 1 秒内连续检测到两次 LIS2DW12 双击事件。

默认 AP：

```text
SSID: Bareiron-XXXX
密码: bareiron8
网页: http://192.168.4.1/
```

保存配置后设备会重启并应用新设置。Wi-Fi 初始化顺序已经修复，不会再因 `ESP_ERR_WIFI_MODE` 无限重启。

### LIS2DW12 双击手势

- 第一次双击后开启 1 秒判定窗口。
- 1 秒内再次双击：写入一次性 AP 启动标志并重启，灯光和蜂鸣器开关保持不变。
- 1 秒内没有第二次双击：把灯光与蜂鸣器作为一个总开关同时切换。
- 若网页中两项状态不一致，单次手势会先统一为“全部开启”；当两项都已开启时，单次手势会统一关闭。

因为需要区分“单次双击”和“连续两次双击”，单次切换会在 1 秒窗口结束时生效。AP 通过重启进入，不再对运行中的服务器执行 APSTA 热切换。


## AP 世界管理

进入 AP 后打开：

```text
http://192.168.4.1/
```

管理页使用侧边栏分类和毛玻璃风格，支持中英文即时切换。背景图位于 `src/assets/portal-bg.webp`，通过固件内嵌资源离线提供。功能包括：

- 显示 `world.bin` 中已保存的玩家名称、UUID、位置、生命值和饥饿值；
- 单个删除、勾选批量删除或删除全部已保存玩家；
- 单个/批量封禁和解封玩家，或“封禁并删除”；封禁优先于白名单；
- 编辑 0～16 人的灯光关键点，包括两端颜色、亮度、波动强度和周期；
- 未定义的人数自动在最近关键点之间平滑插值；
- 显示世界修改槽占用百分比（已使用 `BlockChange` 槽 / 20000）；
- 显示 W25N01GV FATFS 的已用空间、总空间和占用百分比；
- 一键清空世界方块修改，保留玩家资料；
- 导出、导入世界数据；
- 导出、导入玩家数据。

玩家删除在独立 AP 启动中直接采用 `world.bin.new` + `world.bin.bak` 原子替换；不会改动方块区。封禁名单和灯光曲线保存在 NVS。v14 会自动迁移 v13 的 Wi-Fi、开关、白名单和玩家上限配置，世界 NAND 数据保持不变。详细说明位于 `docs/AP_DASHBOARD_V14.md`。

导出文件不是裸 `world.bin`，而是带有以下校验信息的 v1 备份包：

```text
8 字节类型标识
格式版本
负载长度
记录尺寸
记录数量
CRC32
原始负载
```

世界和玩家分开备份：

```text
bareiron-world-v1.bin
bareiron-players-v1.bin
```

导入时会检查类型、版本、结构尺寸、记录数量、文件长度和 CRC32。校验通过后只写入暂存文件并安排重启；真正替换发生在下次启动、Bareiron 服务器开始运行之前。替换采用 `world.bin.new`，并将上一份完整文件保留为：

```text
/world/world.bin.bak
```

“清除世界”只把方块修改区恢复为空，玩家位置、背包等资料仍会保留。玩家导入时会清除旧连接句柄、临时状态位和不安全的运行时指针状态。

导出的是最近一次已经写入 `world.bin` 的快照。Bareiron 默认约每 15 秒同步一次，因此导出内容可能比当前内存状态稍旧。管理功能的详细说明位于 `docs/WORLD_MANAGEMENT.md`。

## NAND 数据注意事项

- 普通挂载失败不会触发格式化；只有完整读取到全 `0xFF` 的空白逻辑页 0 时才进行首次卷初始化。已有或损坏的世界数据会保留并停止服务器。
- W25N01GV 是 NAND，不可再使用 `esp_flash_*`、外部 NOR 分区和 `wear_levelling` API。
- Dhara 层负责逻辑页映射、磨损均衡和坏块处理；不要把 NAND 的 128 MiB 物理容量直接当作连续 NOR 地址空间。
- 若初始化失败，先检查 U1 供电、封装方向、CS/CLK/IO0/IO1，以及 WP#/HOLD# 是否被拉低。

## 关键文件

```text
src/external_world.c         W25N01GV + Dhara + NAND FATFS
src/web_portal.c             v14 双语毛玻璃 AP 后台与玩家/灯光管理
src/world_admin.c            世界/玩家快照、导入导出及选择性删除
src/status_led.c             人数灯光关键点插值与 9 颗 WS2812 动画
src/assets/portal-bg.webp    固件内嵌 AP 背景图
components/app_settings      NVS、封禁名单和灯光曲线
src/idf_component.yml        Espressif NAND 组件依赖
src/network_manager.c        STA/AP 和 Wi-Fi 初始化修复
src/server_runtime.c         Bareiron 任务和玩家监测
components/bareiron/src/bareiron_status.c  客户端服务器列表在线人数响应（生成后）
src/status_led.c             RGB 状态显示
src/buzzer.c                 加入/退出旋律
src/lis2dw12.c               双击中断和 AP 手势
src/web_portal.c             配置与世界管理网页
src/world_admin.c            玩家列表、占用统计、备份恢复和启动期原子替换
tools/bootstrap_bareiron.py  固定版本下载和源码补丁
tools/generate_registries.py Minecraft 注册表生成
```

## 版本与验证范围

目标环境：

```text
PlatformIO espressif32 6.13.0
ESP-IDF 5.5.3
ESP32-S3 N16R8
W25N01GVZEIG
```

工程已按 Espressif 官方 legacy NAND + FATFS 示例改写。新增管理模块已通过 C11 语法检查、导入头字段/CRC 逻辑检查和工程结构检查。生成环境没有连接你的目标板，因此 NAND 上的实际导入、断电恢复和浏览器上传仍需在硬件上验证。

## 许可证

本集成工程采用 GPL-3.0。Bareiron 保留其上游 GPL-3.0 许可证；Espressif 管理组件在首次构建时按各自许可证下载。

## v13 AP 网页稳定性修复

v12 的管理页根处理函数在 HTTP 任务的 8 KiB 栈上同时放置了设置、玩家摘要和多个大型 HTML 缓冲区。客户端打开网页时，静态栈占用可超过 6.7 KiB，再叠加 `snprintf`、FATFS 和 HTTP 调用栈后可能触发 `StoreProhibited`。

v13 将大型缓冲区和状态结构移到 PSRAM 优先的堆分配中，根处理函数静态栈降至约 608 字节，同时将 HTTP 工作任务栈提高到 16 KiB，并处理常见 captive portal 探测路径。

### v14.3 PlatformIO background embedding fix

The AP wallpaper is compiled through `src/portal_bg.c` instead of ESP-IDF
`EMBED_FILES`. This avoids PlatformIO 6.13.0 incorrectly prefixing the build
folder twice when compiling generated `portal-bg.webp.S` sources on Windows.
The source image remains at `src/assets/portal-bg.webp` for regeneration.
