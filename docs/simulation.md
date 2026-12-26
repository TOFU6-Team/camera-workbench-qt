# 在本机重跑前端和协议测试

使用与日常应用分开的构建目录。图形测试由 Qt 离屏插件执行，配置和数据库写到测试目录或临时目录。测试使用合成图片、回环 TCP/UDP、模拟 RTSP 和临时文件。macOS、Ubuntu 上的串口测试使用伪终端。测试不需要相机地址。请保持本机回环端口 5555 和 8888 可用，别同时运行两套使用相同端口的测试。

[统计回环对照](target-statistics.md)默认使用合成记录。若有授权参考库，设置 `TOFU6_STATS_REFERENCE` 为原包的 `db/video_system.db` 后运行 `admin_review`，仅以只读方式载入两天参考数据。另用 `wiper` 测试[专用雨刷](wiper.md)虚拟机构，验证按钮、动作、回执与复位。该测试无需连接设备。

不写代码也可以在启动页选「离线演练」使用[带界面的虚拟设备](phase1.md)。它会分配临时端口，上文固定端口要求只针对自动测试。

## V1.2 扩展与报表回归

用独立构建目录和新的记录目录运行。要覆盖全部识别与视频操作，先按[本地识别](local-ai.md)配好推理依赖，并安装 FFmpeg、FFprobe。以下示例在 macOS 或 Ubuntu 的仓库根目录执行。

```sh
cmake -S . -B build-trace -DCMAKE_BUILD_TYPE=Release -DCAMERA_UI_TRACE=ON \
  -DCAMERA_AI_TESTS=ON -DCAMERA_MEDIA_TESTS=ON -DCAMERA_VIDEO16_TEST=ON \
  -DPython3_EXECUTABLE="$PWD/.venv/bin/python"
cmake --build build-trace --config Release --parallel 4
trace=$(mktemp -d)
TOFU6_UI_TRACE="$trace" ctest --test-dir build-trace -C Release --output-on-failure
python3 scripts/ui_report.py "$trace" build-trace/controls.tsv --strict
ctest --test-dir build-trace -C Release -R '^(alarm_images|policies|extensions)$' --repeat until-fail:3 --output-on-failure
```

- `extensions` 检查 48M 延迟加载、图像工具注册、阈值变化、导出到中文路径后的 PNG 文件及自研模型菜单。「自研模型」的三个选项由 `ai_page` 在独立示例中继续验证。
- `tofu_buttons` 对串口控制、区域设置和批量参数按帧检查。每笔写入独立触发延迟读回，读回可穿插在后续写入之间。测试强制在两笔操作间留出读回时间，并检查乱序、提前读回、重复读回、分片和心跳。写入顺序和每种报文的内容必须匹配。
- `alarm_images` 使用独立的本机 TCP 连接检查 100 毫秒订阅。订阅开始时立即观察客户端状态，分别验证正常发送、断开取消和重连。刻意推迟 180 毫秒再从服务端检查取消结果，断开后不得收到订阅，重连时只能收到一次。CTest 外层看门狗为长流程留出界面渲染时间，设备和单项操作的等待时间不变。
- `policies` 模拟导出期间权限撤销，强制按低权限刷新一次，核对按钮禁用。恢复身份后再刷新并核对启用，防止上次操作污染下一次。写入前撤权不得生成文件。文件生成后撤权不得打开文件。
- 界面记录按对象名合并。控件被点击过，只能证明入口可触发。核对文件内容、权限和设备应答仍须检查各项断言。记录目录不要复用，以免混入上次测试的事件。

## 重跑

先按 [README](../README.md) 安装 Qt 及 FFmpeg。完整配置还需按 [本地推理指南](local-ai.md) 安装 Python 测试依赖。以下命令适用于 macOS 和 Ubuntu，从工程根目录运行。

```sh
cmake -S . -B build-sim -DCMAKE_BUILD_TYPE=Release \
  -DCAMERA_UI_TRACE=ON -DCAMERA_MEDIA_TESTS=ON -DCAMERA_VIDEO16_TEST=ON \
  -DCAMERA_AI_TESTS=ON -DPython3_EXECUTABLE="$PWD/.venv/bin/python"
cmake --build build-sim --parallel 4
trace="$(mktemp -d "$PWD/build-sim/ui.XXXXXXXX")"
TOFU6_UI_TRACE="$trace" TOFU6_ALARM_TEST="$trace/alarms" CAMERA_UI_OUTPUT="$trace/screens" \
  ctest --test-dir build-sim -C Release --output-on-failure
python3 scripts/ui_report.py "$trace" "$trace.tsv" --strict
```

Windows 下使用对应的 Qt SDK 和编译器，把 Python 路径替换为 `.venv\Scripts\python.exe`。在 PowerShell 设置 `$env:TOFU6_UI_TRACE` 为新建空目录的绝对路径。用 `cmake --build build-sim --config Release` 构建，运行 CTest 时指定 `-C Release`。Windows 跳过伪终端测试。部分开关仅在 macOS 可操作。

只运行基础功能时可以关闭三个扩展测试选项。此时不宜使用 `--strict` 判断整体操作覆盖。单独复查某项时用 `ctest --test-dir build-sim -V -R '^admin_review$'`，将测试名替换为下表中的名称。实际启用的测试清单以 `ctest --test-dir build-sim -N` 为准。

v0.16.0 的 Mac 完整配置列出 40 项，Ubuntu 基础配置列出 27 项。测试总数随平台和构建选项变化。通过数、失败数与跳过项请查看当次 CTest 结果。

## 核对什么

| 测试程序或 CTest 项 | 验证范围 |
| --- | --- |
| device_session | 参数逐项读写、读回不符、取消、控制请求、20 行预置位、变倍、聚焦模式、校准、单次和循环扫描、拼接图定位、扩展方向、网络设置、会话中断 |
| ranging | 只读连接、断开、粘包与分包、模拟十行命令、模板保存和载入、清空、窗口缩放。只在本机回环监听 |
| paired_session、access_options | 接入表单、全自动接入条件、8888 和 8089 联动、登录失败、重启倒计时及取消、两种倍率表传输、吊舱选项、断开、图像缩略图、历史图固定、恢复跟随和突发队列 |
| lens_table | 五种 TXT 校验、转换及 SQLite 重开，检查非法行、重复、错误类型和已有输出保护 |
| tofu_buttons、tofu | 48M 手动操作、图像分片与标注、历史统计、时间计划、右键标定、维护与合成文件递送 |
| admin_review、desktop_review | 前台菜单及设备树、三类档案、用户登录和权限、事件确认、跨页导出、打印预览、统计、连接建立中退出 |
| tips | 九档普通提示、计时与手动关闭、禁用后保留确认框、抓图与采集、倍率表和拼接提示 |
| sql_workspace | 默认检查七个数据库选项、启动选择、返回本机库、取消、无效参数、服务不可用和密码清除。真实服务器实例另测 |
| discovery_ui、onvif、offline_map | 回环发现、媒体服务、地图切换、坐标、设备标注与瓦片回退 |
| policies、serial | 临时启动项、过期文件检查与清理、IO 和二维码抓图、四路伪串口 |
| nvr、video_front、video_extensions、rtsp、video16、video | 录像机取流模板、暂停与继续、布局、通道组、鼠标菜单、拖入和互换通道、分段录像、下载、删除还原及视频解码 |
| ai_page、ai_bridge、ai_export、test_models、test_onnx、test_worker | 适配器、推理、前端操作和导出。测试模型及样图见本地推理指南 |
| verify、check_cli、demo、device、desktop | 命令行返回值、离线样例、只读通信、桌面导航与窗口截图 |

## 解读记录

- 每次测试创建一个新目录，避免把旧版本的点击算进当前版本。默认发布构建关闭 `CAMERA_UI_TRACE`。打开时记录 Qt 控件标识、事件名及进程号，不保存账号、文本框内容或实际设备地址。
- `clicked` 表示执行了按钮点击，`pressed` 也可用于按住操作，`triggered` 表示执行了菜单动作。自动化既有在控件上发送鼠标事件，也有调用 Qt 控件的 `click()`。同名标识合并统计。仅出现 `shown`、`created`、`offered` 或被程序改为勾选都不计为直接操作。
- 原版隐藏指示灯 `btnAlarm` 没有点击动作。仅在始终隐藏、视频前端测试观察到高亮、恢复和停闪事件时单列为模拟信号。
- 用户管理权限 `right5` 只能随管理员身份联动。核验禁用、管理员切换和普通用户权限，不会人为解锁。Qt 文件框自带导航不计入应用按钮。
- 按钮总数指当前测试生成的不同标识。未命名控件、条件分支、操作系统对话框和原厂程序没有统一分母。不能从数字推导原版覆盖率。结合构建目录 `checks` 下的截图与导出文件、CTest 日志和[逐页核验](review.md)判断操作结果。
- 固件测试使用生成数据和模拟接收端。打印止于预览，声音使用虚拟输出，地图网络请求发至本机模拟图源。系统启动项、永久删除、账号和设备控制仅在隔离环境验证。没有对真实设备执行升级、重启、改址或运动。

## 0.14 版前台复测

在完成构建后，可集中运行以下测试。默认使用临时配置、本机回环和临时数据库。

```sh
ctest --test-dir build-sim -C Release --output-on-failure \
  -R '^(policies|admin_review|desktop_review|tips|sql_workspace|entry_points)$'
```

| 测试 | 复核方法 |
| --- | --- |
| `policies` | 从基本设置开启[仪表盘](operating-options.md#目标统计)，通过回放入口查询三天、两通道的模拟数据。检查双日跳过中间日期、同日不重复、无数据、通道和来源过滤、开关重开。查看 `checks/policies/dashboard.png`、`dashboard-empty.png` 和 `dashboard.pdf`。导出前更新临时库，核对明细与图表使用同一批数据 |
| `admin_review`、`desktop_review` | [日志报表](local-log-reports.md)从 65 条跨年记录中筛出 63 条，在第 3 页发起全部导出。检查六列画面、含通道的七列报表、完整明细、CSV、XLS、XLSX、PDF、打印预览、取消和数量限制 |
| `tips` | 查看 `checks/tips`。核对提示替换、倒计时、禁用后仍要求确认，以及 IO 采集部分保存失败。装有 FFmpeg 时还检查合成画面抓图和回环重复开流。详见[普通提示](tips.md) |
| `entry_points`、`sql_workspace` | 检查本机 SQLite 只读测试、初始化、备份、启动库选择及错误处理。数据库选择界面截图在 `checks/workspace`。默认运行不会连接 PostgreSQL、MySQL 或 ODBC 服务 |

服务器实测独立于上述 CTest。Mac 的 PostgreSQL 18.7、Ubuntu 的 PostgreSQL 14 和 MariaDB 10.6.23 已在回环临时实例上核对初始化、重连、数据写入和查询、账号隔离以及不完整表结构保护。测试会主动修改库结构，只能使用专用可丢弃的空库。Ubuntu 上还可通过 unixODBC 使用独立的 SQLite3 和 PostgreSQL 数据源验证工作库。三类仅测试连接的入口与驱动要求见[数据库说明](database.md)。

## 0.8 版新增前台复测

| CTest 名称 | 验证方法 |
| --- | --- |
| policies | 在临时设置中切换四种导航布局、三种配色、标志和工具栏，检查全屏指针及警情显示、提示音定时器和数据库记录数 |
| admin_review、access_options | 本机登录、记忆和退出，模拟存取失败和失效。临时统计库验证取消、日期和完整来源删除、清空、权限变化、并发新增及事务回滚 |
| open_stream | 启用 CAMERA_MEDIA_TESTS。向监控树发送双击信号，检查 FFmpeg 发给本机 HTTP 服务的实际路径和通道序号，验证取消和确认替换 |
| video_front、video_extensions | 回环视频和合成画面验证定时采集、批量队列、网络卡流重连、编码后预览恢复及停止 |
| device_session | 模拟 2.1.3.8 和 2.1.3.9，等待实际的 10 秒恢复及 13 秒解锁。检验负应答、断线、读回不符和扫描偏好。另在回环设备上验证[采集前设置](acquisition.md)的五项写入、三项读回及中途停止 |
| offline_map、tofu_buttons | 离线地图及授权回环会话，校验本地保存和设备提交分离，覆盖坐标精度、错地址、取消、失联和原时长超时 |

回环控件测试会使用进程内的 Qt 信号、按钮 click()、菜单或鼠标事件。协议断言与实际文件会另做核验。未出现的控件、操作系统原生窗口及外部硬件不计为已测。

## 0.9 版新增前台复测

- `language` 在临时设置里切换到英文，重新建立主窗口。检查 15 页、1024/1280/1440 宽度下的监控面板、设备档案原名、告警确认和统计分类。语言选项只改变显示，不更改数据库匹配字段。运行期拼接消息和图表未逐字验收。
- `discovery_ui` 在模拟发现与临时档案里检查单选按下编辑、多选双击编辑、未保存修改、跨行取消及确认、批量移除、选择返回。
- `paired_session` 在回环 TCP 连接中选择两种告警来源并发送合成图片。检查 8089 实际订阅、分片未完成时不保存、相邻两张事件不丢、保存间隔和 JPEG 逐字节一致。`tofu_buttons` 和 `tofu` 另外检查取消、手动停止、错误校验和断线。
- 启用 CAMERA_MEDIA_TESTS 后，可单独执行 `build/bin/video_front --sampling`。没有桌面的环境可设置 `QT_QPA_PLATFORM=offscreen`。该入口还会启用额外的 HTTP 卡流检查。
