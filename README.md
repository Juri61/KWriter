<p align="center"><img src="docs/wordmark.svg" alt="KWriter · Kindle 中文写作工具" width="760"></p>

# 在 Kindle 上写完一篇长文

0.4.0 内测版可使用屏幕键盘或实体键盘离线写作。以下下载链接仍为 0.3.36。KWriter 可以把随手记下的一段话收进素材卡，按章节写初稿，再把排好顺序的章节合成一份 Markdown。文稿保存在 Kindle 本地，也可以传到 Obsidian 继续修改。

[Releases](https://github.com/Juri61/KWriter/releases) · [**0.3.36 兼容预览**](https://github.com/Juri61/KWriter/releases/tag/v0.3.36) · [下载 Kindle 安装包](https://github.com/Juri61/KWriter/releases/download/v0.3.36/KWriter-0.3.36-Kindle.zip) · [安装与首次试写](docs/START-HERE.zh-CN.md) · [键盘配置](docs/KHP.md) · [完整手册](docs/kwriter-native-pw6.md) · [更新记录](CHANGELOG.md)

> 需要已越狱的 Kindle、Scriptlet 或 KUAL，以及可独占的手指触屏或实体键盘。屏幕输入无需 KHP，尚待实机测试。蓝牙键盘需另装 KHP。升级前请备份 `KWriterNative/`，包括隐藏文件。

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

1. 查看[键盘和固件说明](docs/KHP.md)，先在 BTManager 中确认蓝牙键盘能连接。部分机型仍待真机验证，详见[适配范围](docs/START-HERE.zh-CN.md)。
2. 在仓库的 **Releases** 中选择已发布版本的 `KWriter-版本号-Kindle.zip`。如尚无安装包，可[从源码构建](docs/BUILD.md)。GitHub 的 Source code 压缩包用于开发。
3. 退出写作程序，连接 USB，把安装包中的 `extensions/` 和 `documents/` 合并到 Kindle 根目录。保留其他插件、书籍和 `kindlepw2/` 子目录。
4. 安全弹出并拔线，从书库打开 **KWriter Native**，或从 KUAL 启动。按 `Ctrl+N` 新建，`Ctrl+S` 保存，`Ctrl+Q` 退出。重新打开确认试稿已保存。

文稿在 `KWriterNative/documents/`，支持 UTF-8 的 `.md` 和 `.txt`。单篇及合稿上限为 1 MiB。按 `Ctrl+/` 查看机内帮助。

## 在电脑上继续写

可选的 Desktop 包包含 [KWriter Keep](obsidian-plugin/README.md) 和耗电日志查看器。两端接入同一可信 Wi-Fi，单篇按 `Ctrl+Shift+E`，多篇在文稿列表按 `B` 勾选后按 `E`。传送的是副本，两边的修改需手动回传。局域网 HTTP 未加密，请勿公开会话地址或二维码。

## 开发与反馈

[构建](docs/BUILD.md) · [真机检查清单](docs/pw6-checklist.md) · [组件许可](THIRD_PARTY.md)

反馈问题时请附上机型、固件、版本、键盘、输入方案和复现步骤。请先遮盖文稿、设备序列号、网络地址和二维码。

原生编辑器采用 [GPL-3.0-or-later](LICENSE)，Rime 桥接和 Obsidian 插件采用 [AGPL-3.0-only](LICENSES/AGPL-3.0-only.txt)。词库及其他依赖见[第三方声明](THIRD_PARTY.md)。
