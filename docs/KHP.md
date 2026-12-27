# 蓝牙键盘设置（可选）

**只用屏幕键盘请跳过本页。** KWriter 0.4.0 可以独立使用触屏。已能用 BTManager 连接键盘的用户无需重新安装。

1. 在 [Kindle HID Passthrough 兼容表](https://github.com/zampierilucas/kindle-hid-passthrough/blob/main/docs/compatibility.md) 核对机型和固件。KWriter 能启动不代表该设备能连接蓝牙键盘。
2. 按 [KHP 官方说明](https://github.com/zampierilucas/kindle-hid-passthrough#installation) 安装独立版。先了解恢复方法，KHP 可能影响系统蓝牙音频。KWriter 安装包不含 KHP。
3. 让键盘进入配对模式，在 BTManager 启动服务、扫描、配对并连接。退出 BTManager 后打开 KWriter。

若重启后未自动连接，回到 BTManager 重连。要改用屏幕键盘，请先断开实体键盘。
