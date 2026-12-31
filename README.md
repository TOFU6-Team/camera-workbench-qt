# TOFU6 指挥系统

用同一套 C++17 和 Qt 6 源码完成视频监控、48M 图像接入、设备管理与本地识别。支持 Windows x64、Ubuntu 和 macOS。仓库保持私有，获得授权的同事可以克隆、修改和提交合并请求。

[安装与首次使用](docs/start.md) · [接入自己的模型](docs/extensions.md) · [离线演练与只读检查](docs/phase1.md) · [原版差异](docs/phase1-matrix.md) · [本地测试](CONTRIBUTING.md#自动化验证) · [版本记录](CHANGELOG.md) · [MIT 许可](LICENSE)

## 下载安装包

登录已获授权的 GitHub 账号，打开 [1.2.2 桌面版发布页](https://github.com/TOFU6-Team/camera-workbench-qt/releases/tag/v1.2.2-desktop.1)。日常使用选下面的运行包。**Code → Download ZIP** 和发布页的 **Source code** 只提供源码，需要编译。首次使用建议选择离线演练，无需连接相机或安装驱动。

| 电脑 | 下载 | 打开方式 |
|---|---|---|
| Windows x64 | [运行包](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-Windows-x64.zip) · [可选安装脚本](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/Install-Windows.cmd) | 完整解压后双击 `Start.cmd` 进入 48M 演练，或 `Monitor.cmd` 进入监控演练 |
| Ubuntu 22.04 x86_64 桌面版 | [Linux 运行包](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-Linux-x86_64.tar.gz) | 解压后运行 `./install.sh`，再从应用菜单打开「TOFU6 离线演练」 |
| Apple 芯片 Mac，macOS 15 起 | [macOS 运行包](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-macOS-arm64.zip) | 解压后双击 `Start.command` 试用，或 `Install.command` 安装到个人应用程序目录 |

下面的命令都在**下载文件所在文件夹**执行。先从同一发布页取得 [SHA256SUMS.txt](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/SHA256SUMS.txt)，核对下载文件与清单中的同名条目。下载链接返回 404 时，请核对登录账号和仓库邀请是否已接受。

### Windows

**免安装**　将 ZIP 解压到可写的短路径，如 `D:\TOFU6`。打开其中的 `TOFU6-Windows` 文件夹，先双击 `Verify-Files.cmd`，通过后选择 `Start.cmd` 或 `Monitor.cmd`。保留整个目录，程序依赖旁边的 Qt、FFmpeg、Python 和模型文件。

**安装到开始菜单**　将上表的 ZIP 与 `Install-Windows.cmd` 原名放在一起，双击脚本，或在 PowerShell 中执行以下命令。脚本会自动校验 ZIP，安装至当前用户目录并添加「TOFU6 1.2.2 - Offline」快捷方式。已有同名安装或快捷方式时会停止，不覆盖原数据。

```powershell
Get-FileHash .\TOFU6-Windows-x64.zip -Algorithm SHA256
Get-FileHash .\Install-Windows.cmd -Algorithm SHA256
.\Install-Windows.cmd
cd "$env:LOCALAPPDATA\Programs\TOFU6-1.2.2-8804970"
.\Start.cmd
```

在安装目录可运行 `.\Check-Windows.cmd` 做离线自检，或 `.\Open.cmd` 打开模式选择。若系统提示缺少 MSVCP140 等组件，请安装或修复 Microsoft Visual C++ x64 运行库。

### Ubuntu

运行包内含三个已编译的程序。安装脚本先检查文件，缺少 Qt 6、SQLite 插件、FFmpeg、中文字体等依赖时才询问是否使用 apt 联网安装。请用普通用户执行。

```bash
sha256sum TOFU6-Linux-x86_64.tar.gz
tar -xzf TOFU6-Linux-x86_64.tar.gz
cd TOFU6-Linux
./install.sh
~/.local/bin/tofu6 --simulate
```

依赖齐全时可用 `./install.sh --offline` 跳过 apt。仅临时试用可在解压目录运行 `./start.sh --simulate`。查看已安装版本用 `~/.local/bin/tofu6 --version`。

### macOS

安装包包含 Qt 和视频工具。下方命令将程序安装至 `~/Applications/TOFU6.app` 并打开离线演练。已用访达解压时跳过 `ditto`。已有同名程序时请先退出并将旧版改名备份。

```bash
shasum -a 256 TOFU6-macOS-arm64.zip
ditto -x -k TOFU6-macOS-arm64.zip .
cd TOFU6-macOS-arm64
./Install.command
```

以后可在访达中打开应用，或运行 `open -n "$HOME/Applications/TOFU6.app" --args --simulate`。当前应用使用本地签名，未经过 Apple 公证。若系统阻止打开，请先核实文件来源并遵循本机安全策略。Intel Mac 请参考下方源码构建方式。

### Linux 和 macOS 可选的本地 AI

Windows 运行包已附带三类模型和推理环境。新版 Linux 和 Mac 可另下载 [AI 组件](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-AI.zip)，包含人、无人机、鸟三类 ONNX 模型和验收样图。先按上文完成安装，准备 Python 3.10 至 3.12、venv 和 unzip。在计划保留的可写目录解压，首次执行 `setup.sh` 会联网为该目录的虚拟环境安装依赖并测试样图。

```bash
unzip TOFU6-AI.zip
cd TOFU6-AI
bash setup.sh
bash start.sh --check-preset
bash start.sh
```

第二次起只需进入 `TOFU6-AI` 目录运行 `bash start.sh`。在「系统设置 → 本地识别」选择「三类模型」并点击「加载并运行」。之前保存过其他 Python 路径时，按终端提示选用组件目录下的 `.venv/bin/python`。

### 开发和历史交接

Windows 程序对应 `8804970`，Linux 和 Mac 从 `de184d2` 构建。三个平台使用同一份应用源码。新加的脚本和文档在本次发布标签内。[Windows 修复源码与 20 个补丁](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-Windows-source-patches-8804970.zip) 可供离线查阅。

以下为 `6755aea` 交接原件，保留当时的目录、配置、依赖和旧仓库地址。更新开发环境时以当前 `main` 为准。

- [Windows 开发交接包](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-Windows-dev-6755aea.zip) 含开发资料、地图、模型和旧版 Windows 程序。
- [历史 Mac AI 版](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-macOS-arm64-AI-6755aea.zip) 保留 Apple 芯片版原应用和内置推理环境，部分依赖可能要求更新版本的 macOS。
- [完整交接包](https://github.com/TOFU6-Team/camera-workbench-qt/releases/download/v1.2.2-desktop.1/TOFU6-handover-full-6755aea.zip) 含原厂软件、示例数据库、历史配置、协议文档和验证资料，仅供获授权的团队内部使用。不要公开转发，也不要沿用原厂示例配置接入现场设备。

## 从源码启动

接受仓库邀请后，用自己的 GitHub 账号执行以下命令。

```sh
git clone https://github.com/TOFU6-Team/camera-workbench-qt.git
cd camera-workbench-qt
```

| 系统 | 打开方式 | 首次准备 |
|---|---|---|
| macOS | 双击 `Start.command` | Apple 命令行工具。可通过 Homebrew 安装 CMake、Qt Base 和 FFmpeg |
| Ubuntu 22.04 或更新版本 | 在项目目录运行 `./Start.command` | 缺少编译器、Qt 或视频依赖时可确认使用 apt 安装 |
| Windows x64 | 双击 `Start.cmd` | Visual Studio 2022 C++、CMake、Qt 6 MSVC 套件。可按提示使用 winget 和 aqtinstall |

启动脚本先检查环境，再从源码编译当前入口并启动。安装依赖需要联网和本人确认。首次安装编译工具后可能需要重新打开脚本。已备好环境可直接用 `./run.sh` 或 `run.cmd`。更新时在干净的主分支运行 `git pull --ff-only`，再打开同一脚本。手动安装、离线克隆和故障排查见[安装指南](docs/start.md)。

## 先在本机走一遍

Windows 的便携版使用[原生构建与离线复测](docs/windows-native.md)流程。监控入口进入离线演练时显示四分屏，主入口和 48M 入口先打开虚拟相机图像。

首次打开选 **离线演练**。虚拟设备会在 48M 页面推送带目标的图像。使用顶栏试参数、发告警、切换异常或模拟掉线。演练使用独立临时库。从源码目录启动时可直接运行 `./Start.command --simulate` 或 `.\Start.cmd --simulate`。详见[第一阶段验收指南](docs/phase1.md)。

| 想做什么 | 操作 | 预期结果 |
|---|---|---|
| 在虚拟相机上验证自研模型 | 安装 NumPy 后，点演练顶栏「本地识别 → 加载并运行」 | 红色目标移动，电脑独立计算出对应的检测框 |
| 不接相机看视频 | 在「视频监控」右键画面，选择「视频接入与录像设置 → 合成源 → 预览」 | 播放测试画面，可以抓图或录制。需要 FFmpeg |
| 替换本地识别算法 | 按[示例](docs/extensions.md)安装 NumPy，打开「系统设置 → 本地识别 → 自研模型 → 试用 NumPy 示例」，点「加载并运行」 | 仅右侧红色矩形被框出。替换脚本和参数后无需重编译界面 |
| 调试 C++ 图像工具 | 在启动脚本后加 `--lab`，或选「系统设置 → 基本设置 → 图像扩展调试」 | 对比输入与处理结果，修改阈值、查看耗时并导出 PNG |
| 复核数据通道 | 打开「48M → 透传 → 本机循环」或「网络设置 → 外设网络 → 测距离线演练」 | 检查分片、字段和错误处理，不向设备发送演练数据 |

默认启动 `camera`。保留 `AI_Smart_camera` 监控入口和 `Tofu7_48M_Management` 管理入口。无参数启动均先选择模式。选择「常规工作台」后才进入日常档案与登录流程，可能按已保存的设置自动接入。

## 接入授权设备

第一次只读接入请单独启动「只读检查」或使用 `--read-only`，手填单台 IPv4。仅向 TCP 8888 依次请求版本和模型编号。设备要求登录时会停止。该入口不进入常规工作台。

常规工作台具有写入能力。8888 的模型选项、波段和算法版本与 8089 的图像参数分别显示。只有设备实际返回的字段才可用于核对。设备预置编号无法说明 YOLO 代际、训练权重或其版本。修改电脑上的检测器不会更新设备固件。

V1.2 增加[图像参数、画中画和设备预置模型](docs/vendor-2036.md)的读写核对，以及可选的 [RGB 直传预览](docs/video.md)。验证范围为隔离模拟，固件兼容性和物理动作仍待实机验收。扩展许可激活、远程拼接尚未开放。

**操作提醒**　[数据采集](docs/acquisition.md)默认只在本机保存帧。可选的设备同步会删除电子围栏和全部屏蔽区、向镜头发送指令并关闭 AI 叠加和 AI 模式。停止或失败后不能自动恢复。接入实机前先备份配置。

## 常用资料

| 使用场景 | 文档 |
|---|---|
| 监控与回放 | [自动接入](docs/mac.md) · [视频](docs/video.md) · [ONVIF](docs/onvif.md) · [录像机](docs/nvr.md) · [快捷键](docs/monitor-shortcuts.md) |
| 运维与数据 | [设备参数](docs/device.md) · [48M](docs/tofu.md) · [地图](docs/map.md) · [告警](docs/alarm.md) · [数据库](docs/database.md) |
| 检测与开发 | [Python 和 C++ 扩展](docs/extensions.md) · [ONNX 与 PyTorch](docs/local-ai.md) · [三类预设](docs/three-classes.md) · [隔离测试](docs/simulation.md) |
| 对照与验收 | [原版逐页核验](docs/review.md) · [35 项差异基线](docs/v11-differences.md) · [厂商协议增量](docs/vendor-2036.md) · [历史功能索引](docs/feature-index.md) |

## 协作与许可

从 `main` 创建主题分支，提交小范围变更并附测试，再发起合并请求。参考[协作流程](CONTRIBUTING.md)和[安全说明](SECURITY.md)。仓库访问权限由所有者单独管理。

本项目原创源码与文档采用 [MIT License](LICENSE)。保留版权及许可声明。Qt、FFmpeg、SDL、PyTorch、ONNX Runtime、Ultralytics、其他依赖及 [NASA 全球概览图](docs/map.md)各有自己的许可或使用条件。Git 源码树不含厂商源码、原安装包、现场数据库、区域地图瓦片和模型权重。私有发布附件中的第三方软件、地图和模型按各自条款使用。
