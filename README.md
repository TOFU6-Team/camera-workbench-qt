# TOFU6指挥系统

**V1.1.0 本机版**沿用隔离模拟验收，未连接实机。查看[35 项复核结果](docs/v11-differences.md)、[厂商协议与操作入口](docs/vendor-2036.md)和[版本记录](CHANGELOG.md)。

无需相机即可使用「网络设置 → 外设网络 → 测距离线演练」「48M → 透传 → 本机循环」和「地图 → 预览坐标报文」。若设备上报 ImageSetting.Model，透传页可按厂商示例解释模型编号。未提供权重文件和版本时，不推测模型架构。

面向 Windows、Ubuntu 和 macOS 的相机客户端，使用 C++17、Qt 6 和 CMake。三种入口共用同一套源码、设备档案和通信实现。基础客户端使用 Qt 和系统库，视频功能另调用本机 FFmpeg。可选的本地推理和部分测试使用 Python。

| 启动目标 | 默认页面 | 主要用途 |
| --- | --- | --- |
| `AI_Smart_camera` | 视频监控 | 多路监控、媒体回放、相机参数、告警和统计 |
| `Tofu7_48M_Management` | 48M 管理 | 接收图像和目标、绘制屏蔽区、双机波段与 48M 参数 |
| `camera` | 视频监控 | 前台接入、单 IP 查询、命令行及自测 |

[原版逐页核验、已恢复功能与限制](docs/review.md)

[数据采集](docs/acquisition.md)默认只在本机按间隔保存视频帧。**可选的设备同步会删除电子围栏和全部屏蔽区，向镜头发送指令并关闭 AI 叠加和 AI 模式。** 需单独确认，停止或失败后不能自动恢复。

顶部可切换视频监控、视频回放、电子地图、日志查询和系统设置。首次启动不会扫描或自动连接局域网，不需要厂商二进制、Swift、虚拟机、Docker 或在线账号。三者同名入口均为独立开发的兼容实现。[功能覆盖与差异](docs/coverage.md)列出了支持范围和未完成部分。

0.18.0 在 [48M 管理](docs/tofu.md)增加双口接入，在[本地识别](docs/local-ai.md)核对类别顺序和版本来源，增加 [ONVIF 前台续订](docs/onvif.md)。[对照范围与待验证项](docs/v1-status.md)包含设备、授权与系统差异。

0.17.4 恢复[监控快捷键](docs/monitor-shortcuts.md)和[摄像机档案的录像机选择](docs/table-export.md)。在[本地回放](docs/review-video.md)中请勾选文件后再下载、删除或生成图片报告，双击只预览。「清空」仍会按当前查询范围另行确认。

0.17.3 增加[主程序 12 项整组恢复与离线演练](docs/restore-defaults.md)、[按通道读取归档](docs/review-video.md)、[临时事件订阅](docs/onvif.md)和[全景校正、相机与云台透传模拟](docs/review-device.md)。整组恢复有 7 项读回、5 项仅应答。未在实体设备执行。

0.17.2 支持[三类设备档案 CSV](docs/table-export.md#原版-csv)。**原版软件导入时覆盖整个类别，请先备份。** 新版可追加或经两次确认整类替换。账号和密码列须留空，新版导入时重新编号。

0.17.1 版修复[档案导入后筛选变化](docs/table-export.md)和[普通回放混入报警文件](docs/review-video.md)。清空只作用于当前匹配的可识别文件。另核对重启后的语言切换，以及[设备告警图与视频抓图的间隔](docs/alarm-images.md)。

0.17.0 版更新[录像机四路回放和双击放大](docs/nvr.md)、[摄像机搜索和重开](docs/onvif.md)、[警情提示音](docs/alarm.md)、[日志查询](docs/local-log-reports.md)及[48M 检测区绘制](docs/review-tofu.md)。英文版仍保留原始设备名和日志正文。检测区绘制只在本机预览，写入屏蔽区是另一项操作。

0.16.0 版补充[档案打印与表格导出](docs/table-export.md)、[空闲计时选项](docs/operating-options.md)、[搜索后添加主辅码流](docs/onvif.md)、[设备日统计同步和单日删除](docs/target-statistics.md)、[按监控通道调用本地模型](docs/local-ai.md)、[切换 SQLite 文件与 ODBC 工作库](docs/database.md)。[专用雨刷七键](docs/wiper.md)只操作本机模拟器。Mac 可运行适配的 ONNX 模型，不能运行 NVIDIA TensorRT 引擎。

0.15.0 版补充[搜索时按设备型号分组](docs/onvif.md)、[屏蔽区绘制与回执](docs/ignore-area.md)、[目标统计六列报表](docs/target-statistics.md)及[日志导出后打开文件](docs/local-log-reports.md)。

0.14.0 版增加[工作库连接与启动选择](docs/database.md)、[目标统计仪表盘](docs/operating-options.md)、[日志筛选和报表](docs/local-log-reports.md)、[抓图和采集提示](docs/tips.md)。默认沿用本机 SQLite。使用服务器库时，设备接入设置按工作库隔离。

0.13.0 版补充[地图内核、警情图片和本机全景设置](docs/parity-013.md)，支持在[设备网络设置](docs/network-settings.md)中核对和更新测距、补光设备的 IP。改址会影响实际通信。[测距窗口](docs/ranging.md)对外只读，命令编辑和模拟发送留在本机。

0.12.1 版同步基本设置与设备页的比例调速开关。

0.12 版新增[读取并保存设备小时统计、修改当前设备密码、18 种皮肤及 48M 本机检测区](docs/parity-012.md)，并补充设备搜索、全景循环及档案方向。设备改密协议会明文发送新密码，仅限可信隔离网络。

0.11 版补回[内嵌设备搜索、通道统计、日志和监控操作](docs/operator-workflows.md)。首次使用旧数据库时会升级本机表结构。升级前先退出旧版，备份数据目录，再打开新版。

0.10 版补充[图片地图、十种分屏与本机数据库](docs/navigation.md)、[图片回放和四档解码](docs/review-video.md)、[主程序设备维护](docs/review-device.md)。设备维护用模拟器测试。0.10 的单项恢复仅支持两种显示设置，升级未在真机验证。

0.7 版支持拖入设备、视频换位和布局恢复，增加[主程序网络设置](docs/network-settings.md)、[扩展云台](docs/ptz-formats.md)、[光电吊舱与倍率表](docs/device.md)和 48M 重启重连。倍率表可在本地检查、转换并模拟传输。连接实物时请先核对地址、机型和固件版本，确保有原始配置和现场停机条件。

0.6 版补充了录像机四画面回放、分段录像与声音、单台发现、设备预置、聚焦、全景扫描、统计报表、串口和 IO 采集等操作。48M 的网络、重启和维护入口会影响设备。首次连接请先验证只读查询。可按[模拟验收说明](docs/simulation.md)用临时数据库、回环设备及合成视频复测。

实机接入前可用[无设备模拟测试](docs/simulation.md)检查本机构建。中英文界面、档案编辑、[设备告警图片](docs/alarm-images.md)、双击设备默认码流、系统凭据、警情提示、视频巡检及统计删除见[操作设置](docs/operating-options.md)。[原版功能对照](docs/coverage.md)列有实现差异和实机验证范围。

## 获取源码

有访问权限的成员可直接克隆 [tbw121/camera-workbench-qt](https://github.com/tbw121/camera-workbench-qt)。

```sh
git clone https://github.com/tbw121/camera-workbench-qt.git
cd camera-workbench-qt
```

默认分支为 `main`。复现已验收版本可在独立副本中运行 `git switch --detach v1.1.0`。提交修改请按[协作说明](CONTRIBUTING.md)从最新主线创建分支。

使用离线 Git 快照时，进入文件所在目录，在终端执行以下命令。

```sh
git clone ./camera-workbench-qt.bundle camera-dev
cd camera-dev
```

要持续协作，把第一行的快照路径换成团队 Git 地址或共享磁盘上的 `camera-workbench-qt.git`。从当前源码目录可直接从下一步开始。首次配置需要 CMake 3.21 或更高版本、支持 C++17 的编译器、Qt 6.2 或更高版本，包含 Qt Base（含 Print Support）、SQLite 驱动、JPEG 与平台插件。

## 快速启动

### macOS

已取得「TOFU6指挥系统.app」时可以直接打开，参见 [Mac 版首次连接](docs/mac.md)。下列命令用于从源码构建。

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

系统 FFmpeg 4.4 可用于无账号、无查询参数的 RTSP 测试。私密路径、带账号 RTSP 和倍速播放请使用 FFmpeg 5 或更新版本，详见[视频说明](docs/video.md)。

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

如需直接试验真实参数，可按[人、无人机、鸟三类检测](docs/three-classes.md)生成本地 ONNX，再点击「三类模型」。权重由使用者主动从固定版本下载，模型权重不进入 Git。

点击「填入示例」后点「加载并运行」，检查红色区域的检测框。首次生成后只需最后一行。Windows 命令、ONNX 依赖、训练输出格式和调试方法见[本地推理接入指南](docs/local-ai.md)。

## 使用标准 CMake 构建

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
```

编译结果均位于 `build/bin/`。如果 CMake 找不到 Qt，可在配置命令末尾加 `-DCMAKE_PREFIX_PATH="你的 Qt 套件目录"`。Qt Creator 可直接打开 [CMakeLists.txt](CMakeLists.txt)。

## 首次使用建议

1. 在「视频监控」选一个通道，点「自动接入」，填写 IP 和设备需要的登录信息。核对控制、图像数据和视频选项后点「一键接入」。右下角可全部断开。具体设置见[首次连接](docs/mac.md)。
2. 不清楚设备地址时，可在授权的局域网中点「搜索设备」选择网卡并启动 ONVIF 发现。选中设备后可转到「ONVIF 取流」，点「自动取流」。也可直接输入已知的单台设备地址。
3. 只查询设备模型时，打开「系统设置 → 设备参数」，填 IP 后点「查询模型」。模型选项、波段和算法版本均来自设备应答，无法据此判定 YOLO 代际或权重文件。编辑参数前先读取当前值。云台、上传、调度和参数写入会影响设备。
4. 在「系统设置 → 摄像机管理」保存分组、端口、码流和经纬度。回到监控，双击已存设备接入，右键选择主码流、子码流或接入设置。无设备时可在画面上右键选择「视频接入与录像设置」，用合成源预览。
5. 「目标与告警」分开显示逐帧结果、设备统计与告警。档案、原始 AIInfo、分类汇总、告警确认和操作日志默认保存在本机应用数据目录的 `workbench.sqlite`。数据库未加密，不会自动清理，请根据现场数据要求管理目录及磁盘空间。日志可按条件打印、保存为 PDF、Excel 或 CSV。档案和日志导出物可能含设备地址或位置。
6. 「电子地图」[支持原版离线地图目录](docs/map.md)及本机 XYZ 瓦片目录。文件层级为 `z/x/y.jpg` 或 `z/x/y.png`，坐标采用 Web Mercator。可拖动、缩放和双击设备点。没有当地影像时显示全球概览，编号网格可以手动切换。

## 命令行示例

```sh
build/bin/camera --help
build/bin/camera demo --json
build/bin/camera inspect "EB 90 00 00 00 0B 1E 00 02 00 25 32 FA 90" --json
build/bin/camera query 192.0.2.20 --json
build/bin/camera unpack ./local/session.bin ./local/frames --json
```

上例 IP 仅用于展示语法。登录脚本可使用 `query IP --user NAME --password-stdin --json`，通过管道传入一行密码。查询退出码为 0 表示两帧均有效，1 表示无读数，2 表示输入错误，3 表示部分读数，130 表示取消。Windows 下可使用 `build\bin\camera.exe`。

## 进一步阅读

- [设备查询与参数协议](docs/device.md) · [48M、图像导入与波段调度](docs/tofu.md)
- [视频、告警录像及回放](docs/video.md) · [ONVIF](docs/onvif.md)
- [功能差异与实测范围](docs/coverage.md) · [编译复测与团队协作](CONTRIBUTING.md)

本仓库的原创代码按 [MIT](LICENSE) 许可发布。Qt、FFmpeg、SDL、Ultralytics、PyTorch、ONNX Runtime 和其他依赖各自使用自身许可。源码附带 [NASA Earth Observatory 全球概览图](docs/map.md)，不包含厂商代码、安装包、区域地图瓦片、模型权重或用户数据。
