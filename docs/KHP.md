> 0.4.0 内测版仅使用屏幕键盘时无需安装 KHP。以下步骤仅适用于蓝牙实体键盘。

# 安装 Kindle HID Passthrough

Kindle HID Passthrough（简称 KHP）负责连接蓝牙键盘，KWriter 读取它传来的按键。已经能在 BTManager 连接键盘的读者可以直接安装 KWriter。

## 先检查机型

[上游兼容表](https://github.com/zampierilucas/kindle-hid-passthrough/blob/main/docs/compatibility.md) 已列出 Basic 2（558）、Basic 3（青春版）、Oasis 三代、Paperwhite 4 和 Scribe 2022 的测试结果。Paperwhite 4 固件 5.12.4（360278）缺少键盘所需的模块。Scribe 2024、2025 和 Colorsoft 的 KHP 兼容性仍待确认。请先在 BTManager 确认键盘能连接，再试 KWriter。KUAL 只能启动 KWriter，无法代替 KHP。

## 第一次安装

1. 确认 Kindle 已越狱，且书库能运行 Scriptlet。先查阅你的机型、固件以及上游已知问题。 [KHP 兼容表](https://github.com/zampierilucas/kindle-hid-passthrough/blob/main/docs/compatibility.md)
2. 电脑打开 KHP 的安装说明，在 **Scriptlet** 小节下载安装脚本 `install_hid_passthrough.sh`。 [KHP 官方安装说明](https://github.com/zampierilucas/kindle-hid-passthrough#installation)
3. 通过 USB 把脚本复制到 Kindle 的 `documents/` 文件夹。安全弹出并拔线，让 Kindle 连上 Wi-Fi。
4. 在 Kindle 书库点 **Install Kindle HID Passthrough**。等待安装完成，回到书库打开 **BTManager**。设备已有 KPM 时，也可按上游说明的 **KPM** 小节安装。 [KHP 的 KPM 安装方法](https://github.com/zampierilucas/kindle-hid-passthrough#kpm-recommended)

KHP 会接管蓝牙。使用期间，Kindle 的原有蓝牙音频可能不可用。上游建议先准备恢复入口，部分固件的完整安装已有异常报告。 [KHP 前置要求及恢复说明](https://github.com/zampierilucas/kindle-hid-passthrough#requirements)

## 连接键盘

1. 让键盘进入蓝牙配对模式。如果它还连着电脑或手机，先断开当前连接。
2. 在 **BTManager** 启动服务并扫描。选中你的键盘，按屏幕提示配对。
3. 在已配对设备列表点 **Connect**。看到已连接后，退出 BTManager，打开 KWriter。 [BTManager 上游说明](https://github.com/zampierilucas/kindle-hid-passthrough#btmanager)

如果 Kindle 重启后键盘未连上，先回 BTManager 启动服务并重连。定位配对或驱动问题时，可查上游兼容表和问题列表。 [KHP 项目问题列表](https://github.com/zampierilucas/kindle-hid-passthrough/issues)
