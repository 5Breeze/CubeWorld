# Bareiron ESP32-S3 N16R8 + W25N01GV

这是一个 **PlatformIO + ESP-IDF** 工程，面向 ESP32-S3 N16R8（16 MB 内置 Flash、8 MB Octal PSRAM）以及板载 **Winbond W25N01GVZEIG 1 Gbit SPI NAND**。

工程集成并补丁化 `p2r3/bareiron`，固定在提交：

```text
ddb071c36f686832c580fc9b7b2fbfae8100bb32
```

## 主要功能

- W25N01GV 使用 Espressif 官方 `spi_nand_flash` 驱动和 Dhara 磨损均衡层。
- NAND 上的 FATFS 挂载到 `/world`，Bareiron 世界文件位于 `/world/world.bin`。
- 首次挂载失败时自动格式化；W25N01GV 可用 FATFS 容量通常约为 117 MB。
- ESP32-S3 的 8 MB Octal PSRAM 已启用；Bareiron 大型运行数据放入外部 RAM。
- STA Wi-Fi、连接失败自动回退 AP、网页配置、NVS 保存。
- 9 颗可寻址 RGB 灯、蜂鸣器、LIS2DW12 双击手势。
- 运行时最大玩家数、用户名白名单和加入/退出提示。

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
SIO / 20 MHz / SPI half-duplex
```

这只依赖 CS、CLK、IO0 和 IO1。程序还会对 CS#、WP# 和 HOLD# 开启 ESP32 内部上拉。硬件下一版仍建议给 CS#、WP#、HOLD# 各加外部上拉。

`CONFIG_NAND_FLASH_VERIFY_WRITE=y` 默认开启，会在写入后回读校验。硬件验证稳定并希望提升写入速度时，可以在 `sdkconfig.defaults` 中改成：

```ini
CONFIG_NAND_FLASH_VERIFY_WRITE=n
```

修改后需要删除生成的 `sdkconfig.esp32s3_n16r8` 和 `.pio` 再编译。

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

首次启动时，如果 NAND 尚无兼容 FATFS，会自动格式化，通常需要数秒。格式化期间不要断电。

正常日志示例：

```text
world_nand: W25N01GV initialized: SIO, 20 MHz
vfs_fat_nand: Formatting FATFS partition, allocation unit size=16384
world_nand: world volume mounted at /world, total=... KiB, free=... KiB
network: station IP: 192.168.x.x
server_runtime: starting bareiron Minecraft server on TCP/25565
```

## AP 配置

设备在以下情况进入 AP：

- 尚未保存 Wi-Fi；
- 启动后 20 秒仍未获得 IP；
- Wi-Fi 连续重连失败；
- 2.5 秒内连续检测到两次 LIS2DW12 双击事件。

默认 AP：

```text
SSID: Bareiron-XXXX
密码: bareiron8
网页: http://192.168.4.1/
```

保存配置后设备会重启并应用新设置。Wi-Fi 初始化顺序已经修复，不会再因 `ESP_ERR_WIFI_MODE` 无限重启。

## NAND 数据注意事项

- `format_if_mount_failed=true`：首次使用或 FATFS 损坏时可能格式化 NAND。
- W25N01GV 是 NAND，不可再使用 `esp_flash_*`、外部 NOR 分区和 `wear_levelling` API。
- Dhara 层负责逻辑页映射、磨损均衡和坏块处理；不要把 NAND 的 128 MiB 物理容量直接当作连续 NOR 地址空间。
- 若初始化失败，先检查 U1 供电、封装方向、CS/CLK/IO0/IO1，以及 WP#/HOLD# 是否被拉低。

## 关键文件

```text
src/external_world.c         W25N01GV + Dhara + NAND FATFS
src/idf_component.yml        Espressif NAND 组件依赖
src/network_manager.c        STA/AP 和 Wi-Fi 初始化修复
src/server_runtime.c         Bareiron 任务和玩家监测
src/status_led.c             RGB 状态显示
src/buzzer.c                 加入/退出旋律
src/lis2dw12.c               双击中断和 AP 手势
src/web_portal.c             配置网页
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

工程已按 Espressif 官方 legacy NAND + FATFS 示例改写并完成静态检查。生成环境没有连接你的目标板，NAND 的首次格式化、长期写入稳定性和 Bareiron 实际世界保存仍需在硬件上验证。

## 许可证

本集成工程采用 GPL-3.0。Bareiron 保留其上游 GPL-3.0 许可证；Espressif 管理组件在首次构建时按各自许可证下载。
