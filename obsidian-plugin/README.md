# KWriter Keep 0.3.3

## 与 Obsidian 互传

使用 KWriter Native 0.3.1 或更新版本。每次操作传送 Markdown 副本。两边可以独立修改，之后需要手动传送新版。图片、附件和链接指向的其他文件不会一起传送。

### 安装到桌面或手机

解压插件包，把整个 `kwriter-keep` 放进目标笔记库的 `.obsidian/plugins/`。若 Obsidian 使用自定义配置目录，就放进该目录的 `plugins/`。升级时可覆盖 `main.js`、`manifest.json` 和 `styles.css`，保留已有的 `data.json`。重启 Obsidian，在「第三方插件」中启用 KWriter Keep。

- iPhone 和 iPad 使用 iCloud 笔记库时，可在 Mac 上打开同一个库，按 Cmd+Shift+. 显示隐藏文件，放入插件后等 iCloud 同步。 [Obsidian 的 iCloud 说明](https://obsidian.md/help/sync-notes)
- 已在用 Obsidian Sync 时，可在两台设备的 Sync 设置里启用第三方插件的安装列表和启用列表同步，再重启手机端。 [Obsidian Sync 设置](https://obsidian.md/help/sync/settings)
- Android 可用文件管理器显示隐藏文件，把插件复制到手机上已经用 Obsidian 打开的笔记库。

### 开启互传

1. 让 Kindle 和 Obsidian 所在设备连到同一可信 Wi-Fi。Kindle 打开文稿，按 **Ctrl+Shift+E**。会话有效五分钟。
2. 手机相机扫 Kindle 屏幕上的二维码，在浏览器点「打开 Obsidian 互传窗口」预填地址。也可以复制完整网址，从 Obsidian 侧栏或命令面板打开「与 Kindle 互传」并粘贴。
3. 点「检查连接」，核对快照文件名及接收状态。会话有效期内，互传窗口会记住这个地址。

### Kindle → Obsidian

点「取回文稿」在库根目录创建副本。同名另行编号。切换文稿后请再按 Ctrl+Shift+E，原地址会自动指向当前稿件，不必按 U。仅切换文稿会暂停单篇下载。同一篇后续修改仍需重新打开互传页或按 U。

KWriter 0.3.26 和 KWriter Keep 0.3.3 支持批量互传。Kindle 互传页按 B 将当前稿件加入清单，Esc 返回后可换稿重复操作。按两次 F 用当前目录和子目录中的 Markdown 文件替换清单，包括当前目录下的收件箱，隐藏项和符号链接除外。按 C 清空。会话内持有链接的人可以读取清单。电脑点「取回清单」按文稿根目录保留层级，最多 100 篇共 8 MiB。批量取回为独立副本，如需关联回传对照，请单篇取回。

可在互传窗口直接输入库内路径，多个用 | 分隔，再点「核对路径」。也可在 Obsidian 文件列表右键文件夹或多选的笔记，选择「发送到 Kindle」，核对路径后点「发送所选」。收件箱按库内路径保留子目录，跳过非 Markdown 文件。旧版 Kindle 只支持平铺接收，最多 20 篇。

### Obsidian → Kindle

1. 在 Obsidian 打开要发回的 Markdown 笔记，再打开「与 Kindle 互传」。在 Kindle 互传页按字母 **I** 或点「允许接收」。
2. 点「发送所选」。默认只发送当前篇，可以展开列表勾选同目录其他笔记。每篇最多 1 MiB，每次会话最多新增 100 篇。批量发送遇错会停在失败项，已送达内容保留。
3. 在 Kindle 互传页按字母 **O** 查看「收件箱」，也可通过 Ctrl+O 进入文稿根目录的收件箱。原稿仍在原位置。收件箱中同名同内容复用已有文件，同名不同内容另存为带编号的副本。
4. 按 Ctrl+Shift+E 回到互传页。**I** 再按一次关闭接收，**Enter** 结束整个会话。Esc 只收起面板。

### 对照回传稿和更新原稿

1. 使用 0.3.0 或更新版本的「取回文稿」创建笔记。插件在自己的 data.json 中保存笔记路径、来源标识和取稿时的内容指纹，不改 Markdown 正文。笔记在 Obsidian 内改名、移动时会更新关联。旧版取回的文件、另建的笔记和浏览器下载的副本没有关联，仍可发到收件箱。
2. 在电脑修改并发送这篇笔记。回到 Kindle 打开原稿，按 **Ctrl+D**，或在原稿的互传面板按 **D**。只列出收件箱内与原稿关联的回传件。移出收件箱后不会再列出。
3. 按 Enter 查看修改范围。减号是 Kindle 当前文字，加号是回传文字。原稿自取稿后也有变化时会提示。两端修改时间仅供参考。长段和大型改写会截取显示，按 **V** 在对照和回传全文之间切换，↑↓ 翻页。
4. 想保留本机的部分修改时，按 **M** 进入逐处合并。每处默认保留本机。用左右键切换，空格勾选或取消回传内容，上下键翻页。按 **V** 预览合稿，Esc 返回选择。没有勾选时不能写入。
5. 在逐处合并中按 **R** 检查合稿，再按 **Y** 确认保存。提示显示「合并」及选中数量。若直接在普通对照页按 **R**，会提示「整篇替换」，再按 **Y** 才会替换全文。按 Esc 可取消确认。两种操作都会先备份，收件箱副本保留。需要撤回时，从文稿工具的历史版本中找更新前的重要版本。

合并依据换行划分，按相邻文字匹配，不自动判断谁的内容更好。同一段内两边都改过时请选择一侧，再手动补改。差异特别多时，第 512 处会包含剩余全文。对重复段落、超长段落、换行格式不同的稿件，请在确认前翻看合稿全文。

### 连不上时

确认会话未过期、地址完整。先用当前设备的浏览器打开同一地址。iPhone 或 iPad 无法检查连接时，可在系统设置里查看是否已允许 Obsidian 访问本地网络。如果打不开，检查 Wi-Fi 是否隔离设备以及 Kindle 是否提示防火墙放行未确认。访客网络可能阻止设备互访。桌面端离线时可点「下载 Markdown」再用 USB 复制。

传输用局域网 HTTP，未加密。持有完整地址的同网设备可取走快照，允许接收后也能送稿。只在可信网络使用，勿公开链接或二维码。结束会话后地址失效。

## Validate/package locally

No dependencies or build step are required:

```sh
node --check obsidian-plugin/main.js
node obsidian-plugin/test.js
python3 obsidian-plugin/package.py
```

Tests use mocked Obsidian APIs and a temporary in-memory vault. Packaging creates only the local release zip under `dist/`. Source is AGPL-3.0-only, matching KWriter.
