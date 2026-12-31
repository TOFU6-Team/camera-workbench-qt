# 团队协作

## 加入团队

本仓库为私有。请把准确的 GitHub 用户名交给仓库所有者。所有者在仓库设置的 Collaborators 页面核对账号后发送邀请。收到邀请后使用自己的账号接受，并按[安装指南](docs/start.md)克隆。MIT 许可声明见 [LICENSE](LICENSE)。厂商示例、权重和现场数据不属于本项目原创授权范围。

## 第一个改动

- 想试自研检测器或调试 C++ 图像算法，可从[两个完整示例](docs/extensions.md)开始。私有脚本放在忽略目录 `local/`。团队可复用的示例请放在 `adapters/` 或 `extensions/`，并提交不依赖现场数据的测试。
- 修改设备行为前先写回环测试，覆盖旧包、超时、权限变化和读回不一致。将发送成功、设备回报和人工观察的物理效果分开记录。
- 推送前先在本地构建并运行[自动化验证](#自动化验证)。提交时注明系统、测试结果和未验证项。交叉编译、兼容层运行和原生系统测试分别记录。

## 仓库与分支

项目地址为 [TOFU6-Team/camera-workbench-qt](https://github.com/TOFU6-Team/camera-workbench-qt)，主分支为 `main`。首次克隆后先用 `git remote -v` 核对所有者。每人使用自己的 GitHub 身份，不共享部署密钥。以下示例假定 GitHub 远端名为 `origin`。保留本机镜像作为 origin 的维护者，请将示例中的远端名换为 `github`。

| 用途 | 做法 |
|---|---|
| 新功能、修复与维护 | 从最新主线创建 `feature/主题`、`fix/主题` 或 `chore/主题`，每次提交聚焦一个改动 |
| 合并 | 向 main 提交拉取请求，附复现步骤、实测平台、风险和回退方式。检查通过后保留合并提交。删除已合并分支前确认提交仍可从主线访问 |
| 版本 | 使用带说明的 `v主版.次版.修订版` 标签，写明对应提交和验证范围。历史标签不移动 |
| 回退 | 在修复分支执行 `git revert`，保留原有提交和审查记录，避免重写共享主线 |

从离线包克隆后，先核对 `origin` 确实指向该快照，再切换到项目远端。

```sh
git remote set-url origin https://github.com/TOFU6-Team/camera-workbench-qt.git
git fetch origin --tags
git branch --set-upstream-to=origin/main main
git pull --ff-only
```

## 做一次修改

```sh
git switch main
git pull --ff-only
git switch -c feature/stream-status
# 修改源码和测试
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCAMERA_MEDIA_TESTS=ON
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
git add -p
git diff --cached
python3 scripts/audit.py
git commit -m "说明本次变更及原因"
git push -u origin HEAD
```

新增文件使用 `git add 文件名`。Windows 可用 `python` 或 `py -3`。分支推送后在团队平台创建合并请求，列明复现步骤、设备和固件适用范围、测试命令及未验证项。合并后检出 main 并快进拉取。若仓库只在共享磁盘上，维护者可拉取分支、本地审查和合并，再将 main 推回裸仓库。

## 自动化验证

默认在本地测试。推送代码、创建拉取请求和合并都不会自动启动本项目的 GitHub Actions。需要云端补测时，先和仓库所有者确认用量，再在 [Qt build](https://github.com/TOFU6-Team/camera-workbench-qt/actions/workflows/build.yml) 手动选择一个系统。测试只运行所选系统，会使用账户额度。另有手动触发的 [桌面版打包](https://github.com/TOFU6-Team/camera-workbench-qt/actions/workflows/desktop-packages.yml)，选择 linux、macos 或 both，产物临时保留三天。正式下载请用 [Releases](https://github.com/TOFU6-Team/camera-workbench-qt/releases)。Windows 云端任务不含 FFmpeg 回归，完整 PyTorch、ONNX 与多路压力测试请在本地执行。准备测试新版本时请勿重跑旧记录，旧记录仍使用当时的工作流。

基础测试使用 Qt 及其 SQLite、图像和 offscreen 插件。安装 Python 3.9 或更高版本后，CMake 将自动纳入命令行及本机设备回环。开启 `CAMERA_MEDIA_TESTS` 还需要 FFmpeg 与 ffprobe。第一次运行启动脚本后若仅编译了某个入口，执行测试前请先编译完整项目。CTest 使用回环端口，TCP 8888 必须可用，不会访问实体设备。

| CTest 项目 | 检查点 |
| --- | --- |
| device、demo | 帧检查、组合字节、参数编解码、离线演示 |
| device_session | 图形会话、参数读写、告警、云台释放、波段回读及注销 |
| verify、verify_pipe、check_cli | 分别用控制台信号和[关闭管道](docs/start.md#让外部脚本取消查询)跑同一组 20 个回环场景，另测管道输入检查、JSON 和错误码。Windows 的 Ctrl+Break 结果单独记录 |
| desktop | 十五个工作页离屏绘制、档案导入回滚、统计与地图、CSV 转义 |
| tofu | JPEG 拆分与还原、图号匹配、屏蔽、双机调度、TCP 和停止指令 |
| onvif | 四个本机 SOAP 操作以及地址限制 |
| video、rtsp | 四路合成源、告警短录、媒体回放与单路 RTSP 预览/录制 |
| ai_bridge | 进程启动、RGB 行对齐、分片返回、旋转框、异常和取消重启。只需 Python 标准库 |
| test_worker、test_models、test_onnx、ai_page、ai_export（可选） | 本机 PyTorch、ONNX、Qt 取帧和模型导出，详见[测试步骤](docs/local-ai.md) |
| video16（可选） | 同时启动 16 路合成源，逐路检查 JPEG 和 MP4 全片解码 |

单独启用 16 路短测时，配置 CMake 加上 `-DCAMERA_VIDEO16_TEST=ON`。编译后运行 `ctest --test-dir build -C Release -R '^video16$' --output-on-failure`。也可用[视频页面的测试命令](docs/video.md)直接运行。

截图和媒体保存在构建目录，不会进入 Git。测试图和事件均为合成数据。接入实机后另行核对视频通道数量、设备应答、运动停止、断流恢复与稳定性。

## 代码位置

- [模拟器](src/simulation)负责双口应答、故障模拟与演练隔离。增加设备接口时，在传输入口限制演练目标，并补充[回环用例](tests/simulation)。避免让模拟端直接返回客户端断言所用的结果。
- [首次只读检查](src/inspection)独立于日常设备会话。涉及发送范围的修改请同时核对[全部发包断言](tests/inspection/readonly.cpp)和[首次检查步骤](docs/phase1.md)。

- [桌面与数据](src/desk) 连接各模块，维护 SQLite、地图、档案、日志和事件。
- [8888](src/device) 负责设备会话、参数和命令行。[8089](src/tofu) 负责消息流、图像和控制。
- [本地模型](src/ai) 管理取帧、进程与结果预览。[适配器](adapters) 负责模型加载和解码。新模型的私有代码、数据集和权重放在本地忽略目录 `local/` 内。
- [视频](src/video) 管理预览、录像、告警及本地文件。[ONVIF](src/onvif) 只处理指定设备的查询。
- [入口](src/main.cpp) 根据 CMake 目标选择默认页面和测试入口。
- [工作流](.github/workflows/build.yml) 配置三系统编译及回归测试。托管服务上的执行结果以实际日志为准。

## 共享前检查

遵循 [格式配置](.clang-format)。不要提交账号、设备连接串、真实抓包、私人路径、现场图片、厂商程序或二进制依赖。测试优先在内存中生成数据，明确操作是否会改变设备状态。源码检查只查看 Git 暂存区，发布前须人工检查历史提交和许可。

在 main 上导出新快照可用 `git bundle create ../camera-workbench-qt-new.bundle HEAD refs/heads/main --tags`。再用 `git bundle verify ../camera-workbench-qt-new.bundle` 核对。请为每次分发选择新文件名。
