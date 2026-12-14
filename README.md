# KWriter

KWriter 是一个在 Kindle 上搭配实体键盘使用的 Markdown 写作应用。支持离线中文输入、文稿管理、阅读预览和写作统计。文稿存为普通文件，可通过 USB 复制到电脑。

**当前版本为 0.3.11 兼容预览。** 目标机型为 Paperwhite 6（2024）、Paperwhite 5／5 Signature Edition（2021）及基础款 Kindle 2022、2024。新增三类机型已通过桌面检查，键盘、触控、墨水屏和休眠仍待逐台真机验证。

## 安装

你需要一台已越狱的 Kindle、一把蓝牙实体键盘、一根可传输数据的 USB 线。Kindle 须能在书库运行脚本（Scriptlet）。先在「设置 → 设备选项 → 设备信息」查看型号和固件，按已有越狱环境的说明确认脚本入口。 [KindleModding 的应用安装说明](https://kindlemodding.org/jailbreaking/whats-next/installing-homebrew.html)

1. [安装 Kindle HID Passthrough 并连接键盘](docs/KHP.md)。已经装好且键盘能连接的读者可直接进入下一步。
2. [下载安装包](release/KWriter-Native-0.3.11-mtk-preview.zip)，在电脑上解压。通过 USB 连接 Kindle，把包内的 `documents` 和 `extensions` 文件夹合并复制到 Kindle 顶层。若系统询问如何处理同名文件夹，请选择合并或保留原有内容。
3. 安全弹出 Kindle 并拔掉 USB。退出正在运行的 KOReader，在 Kindle 书库点 **KWriter Native**，再按 `Ctrl+N` 新建文稿。

复制完成后，书库入口应位于 `documents/KWriter Native.sh`，程序目录应为 `extensions/kwriter-native/`。升级前先退出应用并备份 Kindle 顶层的 `KWriterNative/`，其中包含个人文稿和设置。

## 开始写作

| 操作 | 按键 |
| --- | --- |
| 新建文稿 / 打开文稿列表 | `Ctrl+N` / `Ctrl+O` |
| 中英文切换 / 切换中文输入方案 | `Ctrl+空格` / `Ctrl+Shift+空格` |
| 菜单 / 阅读预览 | `Ctrl+P` / `Ctrl+B` |
| 保存 / 保存退出 | `Ctrl+S` / `Ctrl+Q` |

文稿位于 `KWriterNative/documents/`。首次使用可以新建一篇测试文稿，写几行，保存退出后重新打开核对。

## 常见问题

- **书库里找不到入口**：核对脚本的目录和扩展名，再确认 Kindle 能运行 Scriptlet。已有可用 KUAL 入口的设备也可从 **KWriter Native → Open experimental editor** 启动。
- **打开后没有进入写作页**：先在 BTManager 确认键盘显示已连接，再查看 `extensions/kwriter-native/session.log`。通过 KUAL 的 **Check device and display** 可生成设备检查报告。
- **需要导入和导出文稿**：可直接通过 USB 复制 Markdown。可选的 Obsidian 插件随包提供，见 [互传说明](obsidian-plugin/README.md)。

[完整使用手册](docs/kwriter-native-pw6.md) · [真机测试清单](docs/pw6-checklist.md) · [源码构建](docs/BUILD.md) · [许可证与第三方声明](THIRD_PARTY.md)
