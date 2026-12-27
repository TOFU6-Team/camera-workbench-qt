# Windows x64 原生构建与离线复测

本次从 1.2.2 的 `6755aea` 恢复。原交接包的交叉编译程序在 Windows 11 x64 上执行 `camera.exe --version` 时退出，错误码为 `0xC0000374`。给旧程序更换三个运行库仍然失败。保持 Qt DLL 不变，在本机用 Qt 配套的 MinGW 13.1.0 重编，同一命令输出 `1.2.2` 并正常退出。四组对照将故障缩小到原 EXE 构建，尚未证明某个 DLL 或特定源码行是唯一原因。

## 复现构建

使用 Qt 6.8.3 的 Windows x64 MinGW 套件、配套的 GCC 13.1.0、CMake 3.31.6、Ninja 和 Python 3.12。把这一套工具的 bin 目录以及 FFmpeg、FFprobe 放在当前进程 PATH 前端，Qt6_ROOT 指向对应的 Qt 套件目录。保持编译目录独立。以下命令适用于 PowerShell。

```powershell
cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG" "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=-s" -DCAMERA_MEDIA_TESTS=ON -DCAMERA_VIDEO16_TEST=ON
cmake --build build-win --parallel 6
$env:QT_QPA_FONTDIR = "$env:WINDIR\Fonts"
ctest --test-dir build-win -C Release --output-on-failure
```

默认使用临时设置、合成画面和本机回环。查询测试独占 127.0.0.1 的 TCP 8888 端口，避免同时启动第二套查询测试。控制台取消与管道取消应分别报告 20 个场景。运行 16 路测试期间等待录像全部完成解码。

## 复测便携版

在已核对过清单的开发包副本中，用构建目录 bin 内的三个程序替换 `01_Windows` 中的对应文件。将同一编译器 bin 内的 `libgcc_s_seh-1.dll`、`libstdc++-6.dll`、`libwinpthread-1.dll` 一同部署。使用与构建匹配的 Qt 库、Windows 和 offscreen 平台、SQLite、ODBC、JPEG 与 TLS 插件。保留程序旁的地图、适配器和样图，以及平级的 `03_Resources`。更新许可说明及交付清单。勿把二进制或现场文件纳入仓库。

使用本仓库的 `tests/windows/portable.py` 复测解压后的实际交付目录。第一个参数为包含 `01_Windows` 的根目录，第二个参数为尚未创建的输出目录。

```powershell
python -B tests/windows/portable.py D:\TOFU6 D:\TOFU6-checks
```

脚本使用临时工作目录，把子进程 PATH 限制到系统目录，检查三个入口、SQLite 与 ODBC 插件、两条应答、15 个页面、临时库清理、NumPy 样图的矩形坐标、ONNX 样图、旧安装路径失效后的解释器选择、合成预览和切换通道停止识别。另执行根目录的 `Check-Queries.cmd`。双击监控或 48M 程序仍须选择模式。演练时使用虚拟相机，不依赖常规工作台内的设备和登录资料。

系统需要满足 ONNX Runtime 的运行库依赖。如报缺少 MSVCP140 系列 DLL，请核对微软提供的 [Visual C++ x64 运行库](https://learn.microsoft.com/zh-cn/cpp/windows/latest-supported-vc-redist)。QODBC 插件可加载只说明接口可用。具体数据库仍需匹配的 64 位驱动、数据源以及测试账号。

## Windows 补充测试

开发测试可按[模拟测试说明](simulation.md)配置独立的 CPU 推理环境，启用 `CAMERA_AI_TESTS` 和 `CAMERA_UI_TRACE`。运行前把环境变量 `TOFU6_UI_TRACE` 设为新的绝对路径，运行后用 `scripts/ui_report.py` 统计记录。交付程序关闭跟踪。便携版的示例按钮调用随包的 NumPy 适配器。开发环境保留 PyTorch 固定卷积示例，完整的 PyTorch 开发依赖不随便携包分发。

- `serial_loopback` 使用内存模拟的四个串口收发端，检查实际界面、转发确认、部分写入、分片解析、积压保护、断线和关闭。未打开物理 COM 口。手输小写端口名会转换为大写，保存时检查重名与格式。
- `windows_diagnostic` 把子进程的临时目录指向一个普通文件，确认错误消息包含路径，退出后不留临时数据库。
- `desktop_review` 检查小窗口切换页面、回放进度条与全部断开按钮。高缩放下监控及回放内容可滚动。启动页缩小间距，自动接入的表单可滚动，确认和取消保留在底部。
- `tofu_buttons` 用本机回环核对四方向和停止键。鼠标操作后按空格不能额外移动，控制会话重绑后不能沿用先前的按压、坐标和延迟定位。
- `language` 在英文演练中读取全部 23 项参数，检查动态标题、载荷提示、12 组保存选项和修改视频编码时的确认文本。测试取消修改，不写入现场设备。
- `nvr` 在切换中英文厂家档案时检查实时和回放地址、码流选择、未知厂家回退与手动选择记忆，另用本机 RTSP 回环验证取流。
- 可用 `TOFU6_V4_REFERENCE` 指向本机授权使用的原厂 v4 样例库副本，运行 `sql_workspace`。只读检查 7 张表与 83 列、导出档案计数、停用状态及空码流。用完清除该变量，避免常规回归依赖外部文件。

## 验收范围

Windows 监控入口的演练先显示四分屏，主程序和 48M 入口先显示虚拟图像。顶栏显示系统 CPU 和内存占用。便携目录能定位配套 Python、模型和视频工具。退出时释放工作库和账户库的 SQL 连接。

Windows 默认值参考原厂 TVMS 1.1.0.0 的 `video_system.ini`。普通手动云台的标准速度初值由 13 改为 20，48M 仍为 13。接入前核对设备速度和机械限位。录像机回放默认隐藏，可在基本设置重新开启。告警抓图和短录均默认关闭。若手动开启，短录默认 10 秒，抓图间隔设置为 0 时预览帧最少相隔 200 毫秒，设备上传的有效图片会逐张保存。已有录像和告警偏好优先。原厂短录启动间隔字段的实际作用尚未核实，工作台仍按 3 秒处理。

首次创建本机数据库且没有历史偏好时，Windows 按原厂配置选择 JSON 告警图片。已有的告警来源不会随升级改变，详见[告警图片与设备上传](alarm-images.md)。无预置位数据的设备使用 1 到 20 号的默认表，已有编辑或应答记录的表保留原顺序。

设备参数可按组保存、比对和预填，详见[参数读写](device.md)。文件为 TOFU6 自用格式。48M 页可选用监控端四方向绑定，默认关闭，详见[48M 说明](tofu.md)。快捷键的逐键行为和 JSON 文件格式尚未与原厂 Windows 运行结果核对。

回放页面为时间标签预留宽度，并在窄窗口分两排显示控件。复测用例检查暂停后定位到中间、末尾和快速连续定位，比较前后帧和滑轨宽度。Windows 的视频前端整组测试时限由 78 秒调整为 115 秒，单步断言保持不变。

保留[历史原版差异](phase1-matrix.md)。1.0.9.5 的交接基准为 Linux 客户端，官网 Windows 下载的版本可能不同。对照前记录两个产品版本，区分 Windows 实际操作、原厂配置、历史截图和回环测试。自动化测试通过不能证明设备动作、授权功能或新固件兼容性。
