# KWriter 0.4.0 · 快速安装

使用屏幕键盘，无需蓝牙、外接键盘或 Kindle HID Passthrough（KHP）。
需要已越狱的触屏 Kindle，能运行书库脚本（Scriptlet）或 KUAL。

1. 退出 KWriter 和 KOReader。升级前先备份 Kindle 上的 KWriterNative 文件夹（含隐藏文件）。
2. 解压后用 USB 连接 Kindle。将 extensions 和 documents 合并到 Kindle 根目录。
   保留原有书籍和插件，完整更新这两项，不要整目录替换或多套一层文件夹。

   - extensions/kwriter-native/
   - documents/KWriter Native.sh
3. 安全弹出并拔线。在书库打开 KWriter Native，或选
   KUAL → KWriter Native → Open experimental editor。

首次使用请新建试稿，保存退出后重新打开确认。文稿在 KWriterNative/documents/。
点「输入法」切换方案，点「刷新」清除残影。部分机型及固件仍待实测。

仅使用蓝牙键盘时，才需另行配置 KHP 并用 BTManager 连接。已有可用连接可跳过。
蓝牙兼容性和安装方法见 [蓝牙键盘设置](https://github.com/Juri61/KWriter/blob/v0.4.0/docs/KHP.md)。本包不含 KHP 或越狱工具。

项目与源码  https://github.com/Juri61/KWriter

## 无法启动时

先检查是否多套了一层目录，确保 kwriter-native 内的 kindle5、kindlepw2 和 rime 均已复制。书库没有脚本时可改用 KUAL。通过 KUAL → KWriter Native → Check device and display 检查机型和屏幕，结果在 extensions/kwriter-native/device-check.txt。启动记录在同一目录的 session.log。

## 开始写作

点「输入法」选择全拼、双拼、五笔、日语罗马音或英文。点「中」或「英」切换语言。候选区点左右箭头翻页。菜单中可保存、退出和手动旋转屏幕。首次遇到恢复提示时建议先另存副本。
