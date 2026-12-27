# KWriter Native 0.4.0 · Kindle 中文写作工具

> 0.4.0 仅供真机测试。屏幕输入无需蓝牙或 KHP，需能独占手指触屏。尚未验证机型兼容性，包括 Kindle 8。请使用副本试写。
>
> 实体键盘优先。点「中」或「英」切换语言，点「123」使用符号。组词时可点「取消」，点「收起」后用底部「键盘」展开。恢复页建议先选「另存副本」。如有多个外设，可在扩展目录的 keyboard.txt 指定唯一名称或路径。

用手指或实体键盘在 Kindle 上，离线写日记、整理读书笔记或起草小说。KWriter 是独立运行的开源编辑器，能编辑 Markdown 和纯文本，支持中文输入、只读预览、文稿管理和写作统计。想在电脑上继续写，可以用配套的 KWriter Keep 与 Obsidian 手动互传。

第九轮测试请整套覆盖 extensions/kwriter-native，包括根目录下的主程序和两个 .so 文件。第三排右侧带叉号的左尖键用于退格，第四排右侧的回折箭头用于换行。标题等单行输入框保留「确认」。点键盘底栏的「输入法」（英文界面为 IME）直接选择全拼、双拼、五笔、日语罗马音或英文。组词时请先选词或取消。空格键右下角以浅色小字显示当前输入方案，点按仍可输入空格或选词。五笔模式下用 z 加全拼查看单字编码，选字只写入汉字。候选区右侧点页码两边的 < 和 > 翻页。

这是 0.4.0 internal10 内部测试版，新增机型尚待真机确认。升级前请备份 KWriterNative，保留原安装包。请整套更新，尤其要同时替换 kindle5、kindlepw2 下的主程序和两个库。桌面工具沿用 0.3.35。

## 界面、输入和字体

- 英文 Kindle 启动时显示英文界面，中文及其他语言默认显示中文。切换系统语言后重新启动 KWriter。保留已保存的输入方案。
- 在「菜单 → 显示与输入 → 输入方案」直接选择「ローマ字」。输入 gakkou 后点「がっこう」或「ガッコウ」。输入 kanji 可选「かんじ」「カンジ」「漢字」「幹事」等。触屏直接选字或点 > 看更多。实体键盘按 Tab 跳到汉字候选，按空格确认当前页首选，数字 1–5 选当前页对应项，PageUp / PageDown 翻页，Esc 取消。建议逐词输入，支持常见送假名组合，不支持整句智能分词。请同时更新扩展根目录中的 kanji.tsv，否则只有假名。
- 在「显示与输入 → 字体」选择首选字体。再次进入，点右上角「备选」或按 Tab 选择备选字体。正文按首选、备选、系统字体的顺序找字。备选选「系统默认」可取消指定。字体文件放在 Kindle 的 fonts 目录下。

## 先确认设备和键盘

1. 在「设置 → 设备选项 → 设备信息」查看型号和固件。需要已有越狱环境，可运行书库 Scriptlet 或 KUAL。原厂系统直接复制文件无法启动。本包不含越狱工具，也无需通过 KOReader 启动。
2. 本轮加入 Paperwhite 2（第六代）、Paperwhite 1 和 Kindle Touch 的实验适配。请先在 KUAL 运行 Check device and display，查看扩展目录的 device-check.txt。旧固件下，Paperwhite 2 应使用 kindlepw2，Paperwhite 1 和 Touch 应使用 kindle5。老机型请用副本试写，检查触屏四角、选字、保存、退出和唤醒。

   已加入 Kindle 7（2014 基础款）、Voyage、Paperwhite 3 和普通 Colorsoft 的触屏测试支持。无需连接蓝牙键盘。Colorsoft 沿用黑白界面，Voyage 请用屏幕翻页。请先检查设备，再用副本文稿测试点按、选字、收起和展开键盘、保存退出。

   其他适配机型包括基础款 558（2016）、青春版（2019）、2022 和 2024，Paperwhite 4、5、5 SE、6，Oasis 一至三代和 Scribe 2022、2024、2025、Colorsoft。部分机型尚待实测，Scribe 不支持手写。显示适配和键盘兼容需分别核对。
3. 使用蓝牙键盘需另装 Kindle HID Passthrough（KHP）。先查看 [KHP 兼容表](https://github.com/zampierilucas/kindle-hid-passthrough/blob/main/docs/compatibility.md)，按安装包的 KHP.zh-CN.md 配置，在 BTManager 确认能连接。KHP 可能影响蓝牙音频，请先了解恢复步骤。已有可用键盘连接可跳过安装。

## 用 USB 安装或升级

1. 退出 KWriter 和 KOReader。升级前，把 Kindle 根目录下的 `KWriterNative/` 连同隐藏文件备份到电脑。自定义字体和设置如放在扩展目录，也请备份。
2. 在电脑解压 `KWriter-0.4.0-internal10-Kindle.zip`。如果已看到 extensions 和 documents，直接进行下一步。
3. 通过 USB 连接 Kindle。将以下两项复制到 Kindle 根目录下的对应位置，合并同名目录，保留其他插件、书籍和设置。请勿整目录替换或多套一层文件夹。

| 安装包中的项目 | Kindle 存储中的最终位置 |
| --- | --- |
| 程序目录，含 kindle5、kindlepw2 和 rime | `extensions/kwriter-native/` |
| 书库启动脚本 | `documents/KWriter Native.sh` |

4. 如需互传或分析耗电，另取 KWriter-0.3.35-Desktop.zip，解压后留在电脑。安全弹出 Kindle 并拔线，可先关闭蓝牙。在书库点 **KWriter Native**，或选 **KUAL → KWriter Native → Open experimental editor**。
5. 编辑时会临时暂停原厂界面。点文稿列表底部「新建」，输入文件名，点「确认」。用全拼输入 nihao，点「你好」，再点「123」和「?」。点「菜单」→「保存退出」。重新打开确认内容完整，再写正式稿。退出后再连接 USB。

## 写作与改稿

| 场景 | 操作 |
| --- | --- |
| 专注写一段 | Ctrl+Shift+F 隐藏信息栏，Ctrl+L 淡化其他行，Ctrl+T 开关打字机滚动 |
| 调整段落 | Alt+↑ 或 Alt+↓ 与相邻段落交换位置 |
| 收集素材 | Ctrl+Shift+C 收下选区或当前段，Ctrl+Shift+M 打开卡片库，回车插入 |
| 跳到章节 | Ctrl+Shift+O 打开标题大纲，Ctrl+K 添加书签，Ctrl+Shift+K 选书签 |
| 修订 | Ctrl+F 查找，Ctrl+H 替换。历史版本预览中按 V 对照当前稿 |
| 合稿 | 在文稿工具打开「章节顺序与合稿」，调整顺序后按 E 合稿，原章节保留 |

## 第一次写作

- **文稿**放在 Kindle 根目录下的 `KWriterNative/documents/`，与书库的 documents 不同。可通过 USB 放入 UTF-8 的 .md 或 .txt。每篇上限 1 MiB，长篇建议分章。
- **输入**按 Ctrl+空格切换中英文。Ctrl+Shift+空格依次切换全拼、搜狗双拼、小鹤双拼、自然码双拼、五笔 86、五笔 98、日语罗马音。全拼输入 zhaopian，按空格选「照片」。数字 1–5 选词，- 和 = 翻页，Esc 取消。全拼或双拼无待选拼写时，按 Shift+U 再打 liyu 查「翊」。
- **显示**按 Ctrl+P → 显示与输入，找到刷新策略和候选位置，按 Enter 切换。可尝试「极速实验」配固定行，或选自适应、清晰优先。屏幕效果取决于设备，点虚拟键盘底栏的「刷新」或按 Ctrl+R 可全屏清除残影，保留正在输入的候选词。Ctrl+B 查看只读预览，Ctrl+/ 查看帮助。
- **整理**按 Ctrl+O 查看列表，S 切换名称或修改时间排序。B 进入多选，空格勾选，M 移动，选好目录后按空格确认。Delete 删除需先按 Enter 再按 Y，Esc 取消。可从文稿管理的废纸篓恢复。选择文件夹会包含子项。
- **统计**按 Ctrl+J 看写作总览，G 设目标。D 开始或停止耗电诊断。退出后可在电脑上用 Desktop/Power.html 打开 KWriterNative/state 下的 power CSV。记录反映整机耗电。
- **互传（可选）**退出 Obsidian，把 Desktop/kwriter-keep 整个目录放进笔记库的 .obsidian/plugins/，重开后在第三方插件中启用。两端连同一可信 Wi-Fi。单篇在编辑器按 Ctrl+Shift+E，多篇在列表按 B 勾选后按 E。将完整地址粘贴到 Obsidian 的「与 Kindle 互传」，检查连接后取回单篇或清单。清单最多 100 篇共 8 MiB。每次传送都是独立副本。HTTP 未加密，勿公开地址或二维码，结束后在互传页按 Enter 停止共享。

## 排查与恢复

找不到入口时请检查书库筛选、脚本支持和路径。无法启动时先看扩展目录的 session.log。多把键盘同时连接时，按 keyboards.txt 的记录在 keyboard.txt 指定设备。KUAL 的 Check device and display 可检查显示环境。原厂界面无响应时可重启设备。遇到恢复提示，优先按 C 另存恢复副本，核对后再处理原文。分享日志前请检查并遮盖私人信息。

## 源码与许可

开源分享包内含 native、obsidian-plugin、rime、scripts 和对应依赖源码。构建步骤见 docs/BUILD.md，完整操作说明见 docs/kwriter-native-pw6.md。编辑器采用 GPL-3.0-or-later，Rime 桥接和 Obsidian 插件采用 AGPL-3.0-only。词库与其他组件各自保留原许可，见 THIRD_PARTY.md 和随包声明。转发时请一并保留对应源码和许可。


## 键盘断开与系统输入测试

触控可用时，实体键盘断开后自动显示屏幕键盘，重新连接后收起。若驱动仍保留已断开的设备，系统可能无法及时报告断连。请从菜单保存退出。

若两种输入同时失效，程序会立即尝试保存。正文或待选编码无法写入原位置时，请检查文稿根目录下的「救援稿」和「待选编码」文件。若所有写入方式都失败，将在第 1、3、10、15 秒重试。仍失败将退出，最后的修改可能丢失。休眠时不会等待重试。回退前备份整个 KWriterNative（含隐藏文件），再完整换回 0.3.36 程序和库，文稿目录保留。旧版需要实体键盘。


测试前先在书库搜索框调出系统键盘。分别在仅用 BTManager 连接并断开键盘、正常退出 KWriter 再断开、纯触摸保存退出、断开转屏幕、重新连接和休眠唤醒后分别复测，每条路径至少五轮。若异常，请记录固件、KHP 版本、出问题的步骤及 extensions/kwriter-native 下的 session.log 和 device-check.txt。分享前遮去私人信息。
