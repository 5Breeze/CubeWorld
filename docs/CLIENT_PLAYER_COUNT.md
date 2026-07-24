# Minecraft 客户端在线人数显示

本工程在 Minecraft Java Edition 1.21.8 的 Server List Ping 响应中返回实时玩家数量。

状态 JSON 的关键字段为：

```json
{
  "players": {
    "max": 16,
    "online": 2
  }
}
```

- `online`：Bareiron 当前已经进入 PLAY 状态的玩家数；握手、状态查询、正在登录和已断开的连接不计入。
- `max`：网页配置中保存的运行时最大玩家数，范围为 1–16。
- Minecraft 原版客户端和 PCL2 会在多人游戏服务器列表中渲染成 `2 / 16`。

实现文件在首次运行 `tools/generate_registries.py` 或 `tools/bootstrap_bareiron.py` 后生成：

```text
components/bareiron/include/bareiron_status.h
components/bareiron/src/bareiron_status.c
```

状态响应采用分段发送，不创建大型 JSON 缓冲区，适合 ESP32-S3 的内存环境。
