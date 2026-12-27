# TOFU6 指挥系统

用同一套 C++17 和 Qt 6 源码完成视频监控、48M 图像接入、设备管理与本地识别。支持 Windows x64、Ubuntu 和 macOS。仓库保持私有，获得授权的同事可以克隆、修改和提交合并请求。

[安装与首次使用](docs/start.md) · [接入自己的模型](docs/extensions.md) · [离线演练与只读检查](docs/phase1.md) · [原版差异](docs/phase1-matrix.md) · [本地测试](CONTRIBUTING.md#自动化验证) · [版本记录](CHANGELOG.md) · [MIT 许可](LICENSE)

## 从源码启动

接受仓库邀请后，用自己的 GitHub 账号执行以下命令。

```sh
git clone https://github.com/tbw121/camera-workbench-qt.git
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

首次打开选 **离线演练**。虚拟设备会在 48M 页面推送带目标的图像。使用顶栏试参数、发告警、切换异常或模拟掉线。演练使用独立临时库。也可直接运行 `./Start.command --simulate` 或 `Start.cmd --simulate`。详见[第一阶段验收指南](docs/phase1.md)。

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

本项目原创源码与文档采用 [MIT License](LICENSE)。保留版权及许可声明。Qt、FFmpeg、SDL、PyTorch、ONNX Runtime、Ultralytics、其他依赖及 [NASA 全球概览图](docs/map.md)各有自己的许可或使用条件。仓库不含厂商源码、原安装包、现场数据库、区域地图瓦片和模型权重。
