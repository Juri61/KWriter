# 从源码构建

需要 Python 3.12+、CMake、Clang、Node.js、Zig 0.15.2 和 kindlehf ARM32 硬浮点 sysroot（glibc 2.20）。现有发布流程在 macOS 上验证。 [Kindle SDK 与工具链](https://kindlemodding.org/kindle-dev/kindle-sdk.html) · [KOReader 交叉工具链](https://github.com/koreader/koxtoolchain)

在仓库根目录运行。把前两行换成你自己的工具链绝对路径。

```sh
export KWRITER_ZIG_ROOT=/path/to/zig-directory
export KWRITER_SYSROOT=/path/to/kindlehf/sysroot
export KWRITER_ZIG="$KWRITER_ZIG_ROOT/zig"

mkdir -p .build/boost-headers
tar -xzf third_party/source-archives/boost-1.87.0-headers.tar.gz -C .build/boost-headers
export KWRITER_BOOST_HEADERS="$PWD/.build/boost-headers/boost"

python3 scripts/fetch_rime_sources.py
python3 scripts/build_rime_native.py --target host
python3 scripts/build_rime_native.py --target kindlehf --toolchain native/rime_bridge/kindlehf-zig.cmake
python3 scripts/build_rime_native.py --target kindlepw2 --toolchain native/rime_bridge/kindlehf-zig.cmake
python3 scripts/build_rime_native.py --target kindle5 --toolchain native/rime_bridge/kindlehf-zig.cmake
python3 scripts/build_standalone_release.py
```

使用同一套头文件，Zig 分别生成 kindlehf、kindlepw2 和 kindle5（ARM 软浮点调用约定，glibc 2.12）程序及动态库。安装包保留三套程序（kindle5 面向 Cortex-A8，其他两套面向 Cortex-A9），共用词库。

构建脚本先校验并提取固定版本的源码，再从 `rime/shared/` 部署词库，完成桌面回放、工作区和 ELF 检查。输出位于 `dist/`。已部署的 Rime 词库也可以通过 `--shared` 指定。运行环境禁止绑定本机端口时，可以用 `--defer-loopback` 继续构建。该选项会跳过两项本机 HTTP 测试。

预编译包及其校验文件位于 GitHub Releases 或离线包的 release 目录。新增机型的墨水屏、触控、蓝牙和休眠行为需在实际设备上验收。 [真机测试清单](pw6-checklist.md)

本次预览包复用了已编译的 Rime、FBInk 与词库，编辑器使用 Zig 内置目标头文件交叉编译。完整重建按上文配置 SDK。
