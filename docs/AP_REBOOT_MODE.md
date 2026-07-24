# AP 重启启动模式

运行中的 Minecraft 服务不再动态切换到 `WIFI_MODE_APSTA`。

触发来源包括：

- LIS2DW12 在 1 秒内连续产生两次双击事件；
- STA 连接 20 秒超时；
- STA 连续重试失败。

触发后固件在 NVS 的 `boot_ctrl/force_ap` 写入一次性标志，然后调用 `esp_restart()`。下一次启动只建立 SoftAP、DHCP 与管理网页，不创建 STA 网络接口，也不会启动 Minecraft TCP 服务。标志在读取后立即清除，所以网页保存、世界导入或世界清除导致的后续重启会恢复正常 STA 启动。

预期日志：

```text
lis2dw12: second double-tap within 1 second: scheduling AP reboot
network: AP boot requested; restarting instead of switching Wi-Fi live
...
network: one-shot AP boot active; Minecraft server is not started
network: SSID Bareiron-xxxx, password bareiron8, http://192.168.4.1/
```
