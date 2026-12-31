# 安装、更新与首次使用

普通用户可到 [README 的安装说明](../README.md#下载安装包) 下载对应平台运行包。下文介绍从源码构建。

## 获取源码

有访问权限的成员可直接克隆 [TOFU6-Team/camera-workbench-qt](https://github.com/TOFU6-Team/camera-workbench-qt)。

```sh
git clone https://github.com/TOFU6-Team/camera-workbench-qt.git
cd camera-workbench-qt
```

默认分支为 `main`。复现上一版可在独立副本中运行 `git switch --detach v1.1.0`。提交修改请按[协作说明](../CONTRIBUTING.md)从最新主线创建分支。

使用离线 Git 快照时，进入文件所在目录，在终端执行以下命令。

```sh
git clone ./camera-workbench-qt.bundle camera-dev
cd camera-dev
```

要持续协作，把第一行的快照路径换成团队 Git 地址或共享磁盘上的 `camera-workbench-qt.git`。从当前源码目录可直接从下一步开始。首次配置需要 CMake 3.21 或更高版本、支持 C++17 的编译器、Qt 6.2 或更高版本，包含 Qt Base（含 Print Support）、SQLite 驱动、JPEG 与平台插件。

## 第一次打开

- **macOS** 双击根目录的 `Start.command`。若缺少 Apple 命令行工具，按提示安装并重新打开。要自动补充其余依赖需已有 Homebrew。安装完成后可在终端使用 `./Start.command --lab`。在 Apple Silicon 上尽量使用同一架构的 CMake、Qt 和编译工具。
- **Ubuntu** 在仓库根目录运行 `./Start.command`。脚本列出缺包，确认后使用 apt。已有定制版 Qt 时先设置 `Qt6_ROOT`。精简环境若要运行自研示例还需 Python 3.10 以上及相应的 venv 包。
- **Windows x64** 双击 `Start.cmd`。它先找 `Qt6_ROOT`、`QT_ROOT_DIR`、本项目 `local\Qt` 和 `C:\Qt` 下的 MSVC 2022 套件。可以确认使用 winget 安装所缺工具。如果选择自动下载 Qt，需有 Python 3 启动器 `py`，脚本会创建 `local\qt-setup` 并用 aqtinstall 下载 Qt 6.8.3 的 qtbase。安装器要求重启或刷新环境时，完成后再打开 `Start.cmd`。若已有 VS 但缺 C++ 工作负载，请在 Visual Studio Installer 中补选「使用 C++ 的桌面开发」。
- 编译器、Qt 和 CMake 都已安装的电脑可直接使用 `run.sh` 或 `run.cmd`。禁用启动器安装提示可设环境变量 `TOFU_NO_INSTALL=1`。脚本不会自动更新 Git 代码、下载检测权重或运行实机写入。可选功能的依赖见下文。

先用 `./Start.command --version` 或 `Start.cmd --version` 检查版本。再用 `--lab` 看离线测试图，或用 `--ai` 打开[自研模型示例](extensions.md)。省略参数时会先显示模式选择。无设备时选「离线演练」，也可直接用 `--simulate`。准备只读接入时单独使用 `--read-only`。常规工作台和 `--ai` 等页面快捷入口会使用日常工作库，详见[三种入口](phase1.md)。

## 更新与故障排查

1. 执行 `git status -sb`，有修改时先保存在自己的分支。工作区干净时执行 `git switch main` 和 `git pull --ff-only`。再开启动脚本，CMake 会增量编译，运行数据与源码分开保存。
2. 克隆显示找不到仓库时，先在浏览器核对个人账号并接受邀请。离线同事可使用 Git 快照，编译依赖需另备。
3. 提示找不到 Qt 时，指定包含 `lib/cmake/Qt6` 的套件根目录。更换编译器或 Qt 后，把原 `build` 目录改名保存，再启动。Windows 请使用与编译器匹配的 x64 套件。
4. 能看到窗口却没有视频时，分别运行 `ffmpeg -version` 和 `ffprobe -version`。先用合成源测试。没有 SQLite 驱动时检查 Qt 套件的 `plugins/sqldrivers`。只想测试图像工具时可直接启动 `--lab`。
5. 测试失败时按[协作指南](../CONTRIBUTING.md)记录平台、版本和出错步骤，隐去地址、令牌及现场图像。

## 快速启动

### macOS

已取得「TOFU6指挥系统.app」时可以直接打开，参见 [Mac 版首次连接](mac.md)。下列命令用于从源码构建。

安装 Xcode 命令行工具。使用 Homebrew 时可以按以下方式安装依赖并启动。已经有 Qt SDK 的用户可设置 `Qt6_ROOT` 指向包含 `bin` 与 `lib/cmake/Qt6` 的目录。

```sh
brew install cmake qtbase ffmpeg sdl2
./run.sh
```

在 macOS 上从本地 Release 构建生成单独的应用，可以在运行一次 `./run.sh --version` 后执行 `python3 scripts/macos_app.py --output build/TOFU6指挥系统.app`。需要与当前 Qt 配套的 macdeployqt、qtpaths，以及 FFmpeg、FFprobe。该命令只写入新路径，生成本机临时签名。

本地试验版可另加 `--preset`。此选项需要可重定位的 Python 3.12、ONNX 依赖、已生成的 `local/flight-eval/three-1280.onnx` 和对应的许可样本 130740.jpg（以 sample.jpg 存放）及 local/air-audit/ser_LICENSE。脚本还会启动隔离的检测测试。第三方权重和样图不在 Git 中，分发前请核对各项许可。

### Ubuntu 22.04 或更新版本

```sh
sudo apt update
sudo apt install build-essential cmake qt6-base-dev libqt6sql6-sqlite qt6-qpa-plugins libgl-dev libxkbcommon-dev ffmpeg libsdl2-dev libsecret-1-dev fonts-noto-cjk
./run.sh
```

系统 FFmpeg 4.4 可用于无账号、无查询参数的 RTSP 测试。私密路径、带账号 RTSP 和倍速播放请使用 FFmpeg 5 或更新版本，详见[视频说明](video.md)。

### Windows x64

安装 Visual Studio 2022 的 C++ 桌面开发组件、CMake 和 Qt 6 的 MSVC 2022 x64 组件。在 x64 Native Tools 命令提示符进入项目，将路径改为本机的 Qt 目录。视频功能还需要将 `ffmpeg.exe` 和 `ffprobe.exe` 所在目录加到 PATH。声音输出优先使用编译时发现的 SDL2。未找到 SDL2 时，可安装与 FFmpeg 匹配的 `ffplay.exe`。如果使用 SDL2 动态库，请将其一并放到可执行文件目录或 PATH。

```bat
set "Qt6_ROOT=C:\Qt\6.8.3\msvc2022_64"
run.cmd
```

若用 MinGW，请选择匹配的 Qt MinGW 套件和编译器，用 Ninja 配置独立构建目录。MSVC 与 MinGW 不应混用同一构建目录。运行时请把所选 Qt 的 bin 目录和对应编译器运行库放入 PATH。

### 选择入口

```sh
./run.sh AI_Smart_camera
./run.sh Tofu7_48M_Management
./run.sh demo --json
```

Windows 把 `./run.sh` 换为 `run.cmd`。启动脚本调用本地 CMake，支持增量编译，不修改系统设置。

## 可选的本地模型

打开「系统设置 → 本地识别」可以选用 Ultralytics 训练得到的 `best.pt`、原始输出的 YOLOv8/11 ONNX 或自己编写的 PyTorch 适配器。支持普通矩形和 OBB 旋转框。与设备的 8888、8089 查询及告警相互独立。仅使用设备功能可跳过本节。

已有可用的 Python 环境时，在页面上选择对应解释器。新环境推荐用 64 位 Python 3.12。以下命令在项目根目录执行，使用固定卷积和合成图片试运行，不下载模型。

```sh
python3.12 -m venv .venv
.venv/bin/python -m pip install -r adapters/requirements-pytorch.txt
.venv/bin/python adapters/example_custom.py --demo
./run.sh --ai
```

如需直接试验真实参数，可按[人、无人机、鸟三类检测](three-classes.md)生成本地 ONNX，再点击「三类模型」。权重由使用者主动从固定版本下载，模型权重不进入 Git。

点击「填入示例」后点「加载并运行」，检查红色区域的检测框。首次生成后只需最后一行。Windows 命令、ONNX 依赖、训练输出格式和调试方法见[本地推理接入指南](local-ai.md)。

## 使用标准 CMake 构建

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
```

编译结果均位于 `build/bin/`。如果 CMake 找不到 Qt，可在配置命令末尾加 `-DCMAKE_PREFIX_PATH="你的 Qt 套件目录"`。Qt Creator 可直接打开 [CMakeLists.txt](../CMakeLists.txt)。

## 首次使用建议

1. 在「视频监控」选一个通道，点「自动接入」，填写 IP 和设备需要的登录信息。核对控制、图像数据和视频选项后点「一键接入」。右下角可全部断开。具体设置见[首次连接](mac.md)。
2. 不清楚设备地址时，可在授权的局域网中点「搜索设备」选择网卡并启动 ONVIF 发现。选中设备后可转到「ONVIF 取流」，点「自动取流」。也可直接输入已知的单台设备地址。
3. 只查询设备模型时，打开「系统设置 → 设备参数」，填 IP 后点「查询模型」。模型选项、波段和算法版本均来自设备应答，无法据此判定 YOLO 代际或权重文件。编辑参数前先读取当前值。云台、上传、调度和参数写入会影响设备。
4. 在「系统设置 → 摄像机管理」保存分组、端口、码流和经纬度。回到监控，双击已存设备接入，右键选择主码流、子码流或接入设置。无设备时可在画面上右键选择「视频接入与录像设置」，用合成源预览。
5. 「目标与告警」分开显示逐帧结果、设备统计与告警。档案、原始 AIInfo、分类汇总、告警确认和操作日志默认保存在本机应用数据目录的 `workbench.sqlite`。数据库未加密，不会自动清理，请根据现场数据要求管理目录及磁盘空间。日志可按条件打印、保存为 PDF、Excel 或 CSV。档案和日志导出物可能含设备地址或位置。
6. 「电子地图」[支持原版离线地图目录](map.md)及本机 XYZ 瓦片目录。文件层级为 `z/x/y.jpg` 或 `z/x/y.png`，坐标采用 Web Mercator。可拖动、缩放和双击设备点。没有当地影像时显示全球概览，编号网格可以手动切换。

## 命令行示例

```sh
build/bin/camera --help
build/bin/camera demo --json
build/bin/camera inspect "EB 90 00 00 00 0B 1E 00 02 00 25 32 FA 90" --json
build/bin/camera query 192.0.2.20 --json
build/bin/camera unpack ./local/session.bin ./local/frames --json
```

上例 IP 仅用于展示语法。登录脚本可使用 `query IP --user NAME --password-stdin --json`，通过管道传入一行密码。查询退出码为 0 表示两帧均有效，1 表示无读数，2 表示输入错误，3 表示部分读数，130 表示取消。Windows 下可使用 `build\bin\camera.exe`。

### 让外部脚本取消查询

脚本需要随时取消查询时，可在 IP 后加 `--cancel-on-eof`。父进程在查询期间保持标准输入管道的写端打开，取消时关闭写端。正在等待应答的查询会断开连接，退出码为 130，不输出部分结果。此方式也适用于没有控制台的 Windows 脚本。

```python
import subprocess

# program 是本地 camera 可执行文件的路径，ip 是已授权的单台设备地址。
def start_query(program, ip):
    return subprocess.Popen(
        [program, "query", ip, "--cancel-on-eof", "--json"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )

# 调用方需要取消时执行 process.stdin.close()。
# 正常查询可先读取 process.stdout.read()，再 process.wait() 并关闭管道。
```

如需登录，在选项后加 `--user NAME --password-stdin`，写入一行密码后调用 `flush()`，保持写端打开。Python 的 `communicate()` 会关闭标准输入，请勿在等待正常结果时提前调用。启动时管道已关闭会直接返回 130，终端或普通文件会返回 2。不加此选项时，原有密码输入和键盘中断方式保持不变。

## 进一步阅读

- [设备查询与参数协议](device.md) · [48M、图像导入与波段调度](tofu.md)
- [视频、告警录像及回放](video.md) · [ONVIF](onvif.md)
- [功能差异与实测范围](coverage.md) · [编译复测与团队协作](../CONTRIBUTING.md)

本仓库的原创代码按 [MIT](../LICENSE) 许可发布。Qt、FFmpeg、SDL、Ultralytics、PyTorch、ONNX Runtime 和其他依赖各自使用自身许可。源码附带 [NASA Earth Observatory 全球概览图](map.md)，不包含厂商代码、安装包、区域地图瓦片、模型权重或用户数据。
