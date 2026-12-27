<p align="center"><img src="docs/wordmark.svg" alt="KWriter · Kindle 中文写作工具" width="760"></p>

# 在 Kindle 上写完一篇长文

KWriter 0.4.0 支持直接在 Kindle 屏幕上打字，离线编辑 Markdown 和纯文本。点「输入法」切换全拼、双拼、五笔、日语罗马音或英文，点「刷新」清除残影。

**屏幕键盘无需蓝牙或 Kindle HID Passthrough（KHP）。** 需要已越狱的触屏 Kindle，支持 Scriptlet 或 KUAL。仅蓝牙键盘用户需要[配置 KHP](docs/KHP.md)。

[下载 Kindle 安装包](https://github.com/Juri61/KWriter/releases/download/v0.4.0/KWriter-0.4.0-Kindle.zip) · [全部版本](https://github.com/Juri61/KWriter/releases) · [安装说明](docs/安装说明.txt) · [完整手册](docs/kwriter-native-pw6.md) · [更新记录](CHANGELOG.md)

## 从一段摘记到一份合稿

| 想做什么 | 在写作页怎么做 |
| --- | --- |
| 专注写当前行 | `Ctrl+T` 开启打字机滚动，`Ctrl+L` 淡化其他行，`Ctrl+Shift+F` 隐藏上下栏。 |
| 留住一段素材 | `Ctrl+Shift+C` 保存选区或当前段。换一篇稿后用 `Ctrl+Shift+M` 打开卡片库，回车插入。 |
| 调整段落顺序 | 光标放在段内，按 `Alt+↑` 或 `Alt+↓` 移动整段。用 `Ctrl+B` 只读预览。 |
| 回到前文 | `Ctrl+Shift+O` 打开标题大纲。用 `Ctrl+K` 加书签，`Ctrl+Shift+K` 找回标记。 |
| 修订和合稿 | 在历史版本预览中按 `V` 对照当前稿。在「章节顺序与合稿」里调整章序，按 `E` 另存合稿，保留原章节。 |
| 回顾进度 | `Ctrl+J` 查看新增字数和写作时长，按 `G` 设定每日目标。 |

### 中文输入与墨水屏

`Ctrl+空格` 切换中英文，`Ctrl+Shift+空格` 轮换全拼、搜狗双拼、小鹤双拼、自然码双拼、五笔 86 和五笔 98。全拼和双拼下，清空拼写后按 `Shift+U`，输入 `liyu` 查「翊」。

默认使用自适应刷新，候选框跟随光标。常在段落中间改字，可以在 **Ctrl+P → 显示与输入** 试试固定候选栏。它停在页底，只留一条上边线。另有清晰优先和极速实验两档可选。

## 安装

1. 退出 KWriter 和 KOReader。升级前备份 Kindle 上的 `KWriterNative/`，包括隐藏文件。
2. 解压 `KWriter-0.4.0-Kindle.zip`，通过 USB 将 `extensions/` 和 `documents/` 合并到 Kindle 根目录。完整复制程序及子目录，保留其他插件和书籍。
3. 安全弹出并拔线，从书库打开 **KWriter Native**，或选 **KUAL → KWriter Native → Open experimental editor**。部分机型尚待实测，请先新建试稿，保存退出后重新打开确认。

文稿在 `KWriterNative/documents/`，支持 UTF-8 的 `.md` 和 `.txt`。单篇及合稿上限为 1 MiB。按 `Ctrl+/` 查看机内帮助。

## 在电脑上继续写

可选的 Desktop 包包含 [KWriter Keep](obsidian-plugin/README.md) 和耗电日志查看器。两端接入同一可信 Wi-Fi，单篇按 `Ctrl+Shift+E`，多篇在文稿列表按 `B` 勾选后按 `E`。传送的是副本，两边的修改需手动回传。局域网 HTTP 未加密，请勿公开会话地址或二维码。

## 开发与反馈

[构建](docs/BUILD.md) · [真机检查清单](docs/pw6-checklist.md) · [组件许可](THIRD_PARTY.md)

反馈问题时请附上机型、固件、版本、键盘、输入方案和复现步骤。请先遮盖文稿、设备序列号、网络地址和二维码。

原生编辑器采用 [GPL-3.0-or-later](LICENSE)，Rime 桥接和 Obsidian 插件采用 [AGPL-3.0-only](LICENSES/AGPL-3.0-only.txt)。词库及其他依赖见[第三方声明](THIRD_PARTY.md)。
