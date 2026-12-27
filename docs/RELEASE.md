# KWriter 0.4.0 · 在 Kindle 上直接打字

**用屏幕键盘即可离线写作，无需蓝牙键盘或 Kindle HID Passthrough（KHP）。** 仍需已越狱的触屏 Kindle，支持书库脚本或 KUAL。蓝牙键盘用户请按 [KHP 说明](https://github.com/Juri61/KWriter/blob/v0.4.0/docs/KHP.md) 单独配置。

## 下载与安装

下载 **KWriter-0.4.0-Kindle.zip**。升级前备份 KWriterNative（含隐藏文件）。解压后把 extensions 和 documents 合并到 Kindle 根目录，保留原有文件，完整更新 kwriter-native。安全弹出后从书库打开 KWriter Native，或选 KUAL → KWriter Native → Open experimental editor。

- **KWriter-0.4.0-Desktop.zip** 为可选的 Obsidian 插件和耗电分析工具，留在电脑上。
- **KWriter-0.4.0-source.zip** 包含源码和构建依赖。校验值见 SHA256SUMS.txt。

## 本版变化

- 虚拟键盘可直接切换输入法、翻候选页、一键清刷残影。连接实体键盘时优先使用实体键盘。
- 增加日语罗马音、假名和汉字候选，支持逐词输入。优化长标题编辑、字体回退和英文界面。
- 扩展旧款 Kindle 和 Colorsoft 适配。三套运行环境随包提供，启动时自动选择。

部分机型和固件仍待真机验证，特别是 Paperwhite 1、Paperwhite 2 和 Kindle Touch。请先用试稿检查触控、保存和重新打开。遇到问题可附上机型、固件及已脱敏的 device-check.txt 或 session.log。
