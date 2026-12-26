# 把自训模型接入TOFU6指挥系统

第一次接入自己的识别器，建议从[仅依赖 NumPy 的示例](extensions.md)开始。自研脚本支持可选的 `predict.model_info` 类别和版本元数据，普通框可返回 `xyxy`，旋转框保留原有四点接口。

还没有自训权重时，可以先运行[人、无人机、鸟三类检测](three-classes.md)。

先确认训练产物。保留一张非敏感的验收图片、训练时的类别顺序和一份参考预测。程序默认只从一个画面来源取样。设备的模型编号、波段和算法版本仍然从「设备参数」读取。

| 训练端交付 | 「本地推理」的选择 | 需要额外提供 |
| --- | --- | --- |
| Ultralytics 训练得到的检测或 OBB `best.pt` | Ultralytics · PyTorch | 匹配训练版本的 Python 环境。模型内含类别时可留空类别表 |
| YOLOv8 / YOLO11 的原始输出 `.onnx` | ONNX Runtime | 导出时的边长，若没有 names 则提供完整类别表 |
| 与 Ultralytics 兼容的 YOLO 检测引擎 `.engine` | TensorRT | 匹配引擎的 NVIDIA GPU、CUDA、TensorRT 和 Ultralytics 环境，仅尝试第一块 CUDA 设备 |
| 自定义网络的 `state_dict`、专用权重或其他格式 | 自定义 PyTorch / Python | 权重、结构定义和包含 `load(config)` 的脚本。扩展名本身无法确定网络结构 |

可按 Ctrl / ⌘ + 9 进入，或用 `./run.sh --ai`、`run.cmd --ai` 启动。点击「加载并运行」或在视频监控页点「本地识别」会启动本机 Python。适配器由 CMake 复制到可执行文件旁的 `adapters` 目录，改动仓库内脚本后重新构建即可同步。

## 让监控页使用两个通道各自的模型

1. 在「系统设置 → 基本设置 → 本地识别」保留「监控页优先使用通道模型」，点通道 1 或 2 旁的「…」选文件。取消选择会保留原路径。点「清除」可撤销该通道的指定。
2. 点该行「打开」，核对「本地推理」里的来源、模型、解释器、输入边长、任务、类别顺序和阈值。在对应监控通道有画面时点「加载并运行」。只有成功加载才会记住配置。
3. 回到「视频监控」选择对应通道，点「本地识别」。首次使用、换文件或文件大小、修改时间发生变化时要重新核对参数。外部类别表改动、丢失或旧配置没有记录类别表校验值时，也会停在配置页，请核对后手动加载。已指定的文件不可读时会提示修正，避免悄悄换用其他权重。未指定模型、关闭优先选项或使用其他通道时走三类预设，需安装该预设。
4. 两通道的配置分开保存，同一时刻只有一个本地推理进程。这里只处理客户端拿到的画面，不会读取、替换或升级相机固件里的模型。

原版 `frmConfigSystem` 和 `AppConfig` 分别处理两个路径和配置读写。在隔离环境中，原版两个选择框可写入不同的 `.engine` 路径。试验用的是占位文件，只验证路径，无法从扩展名判断厂商的网络架构或兼容性。新版按格式选择加载器。Mac 上选择引擎会提示 CUDA 要求，请用同一训练产物导出的兼容 ONNX。没有 NVIDIA 实机数据，厂商私有引擎、动态尺寸和自定义算子也未验证。只加载来源可信的文件。

## 环境和试跑

建议在项目根目录使用 Python 3.12 的 64 位本机版本。Apple Silicon 选择 arm64 解释器。若训练时用了自定义算子，可直接在页面选择已准备好的训练环境解释器。解释器栏只填程序路径，不填命令行参数。

macOS 和 Ubuntu 使用以下命令。只用一种后端时，可只安装相应的 requirements 文件。只用 ONNX 时跳过 PyTorch 示例。

```sh
python3.12 -m venv .venv
.venv/bin/python -m pip install -r adapters/requirements-pytorch.txt -r adapters/requirements-onnx.txt
.venv/bin/python adapters/example_custom.py --demo
./run.sh --ai
```

Windows 请在已经配置 Qt 和编译器的终端中执行。

```bat
py -3.12 -m venv .venv
.venv\Scripts\python.exe -m pip install -r adapters\requirements-pytorch.txt -r adapters\requirements-onnx.txt
.venv\Scripts\python.exe adapters\example_custom.py --demo
run.cmd --ai
```

页面优先回填上次成功加载的配置。首次从默认 build 目录启动时会查找项目中的 `.venv`。如果使用不同的构建目录，请核对 Python 路径。

点击「填入示例」，核对本机文件后点击「加载并运行」。示例使用一个固定参数的 PyTorch 卷积查找红色区域。合成图尺寸为 768 × 432，预期只框出右侧红色矩形，四角从 (368, 136) 到 (592, 296)。左侧蓝色圆形不应被框选。示例权重与测试图在 `local/ai-demo/`，只需生成一次。它们不参与 Git 同步。

## 换成自己的模型

1. 先用一张训练端已经验证过的图片。选择「本地图片」及对应的后端、任务、模型文件。普通框选「目标检测」，有角度的目标选「旋转检测」。
2. 先用 CPU 确认输入输出，再测试 PyTorch 的 Apple MPS 或 CUDA 0。CUDA 需要与机器匹配的驱动和 PyTorch 环境，详见 [PyTorch 安装说明](https://pytorch.org/get-started/locally/)。本项目的 ONNX 路径使用 CPU。
3. 输入边长取 32 的倍数，初值 640。置信度初值 0.25，IoU 初值 0.45。版本备注留给训练批次或自有版本号。改选权重后会清空旧类别表路径和版本备注，请按新模型重新填写。若同一路径的文件大小、修改时间或实际指向改变，会先提示重新核对。
4. 有内置类别时，类别表可以留空。需要中文名称时给出 UTF-8 文本，第一行对应 ID 0，随后逐行排列。不要写编号、表头或空行。类别数和顺序都要和训练时一致。只改显示名不会改变模型的分类行为。填写与内置名称相同但排列不同的整份类别表会被拒绝。不同语言、全新的别名或无内置类别的模型仍需人工核对每个 ID。
5. 单图完成后自动卸载。选择视频时先在「视频监控」启动对应通道，也可选择本地回放或 48M 当前预览。点击「加载并运行」后持续取样。点击「暂停取帧」时已发出的帧仍会完成。要切换来源或模型，点击「停止并卸载」。全局「全部断开」也会停止推理。
6. 在结果预览中核对框、类别 ID、类别名和分数。点击「导出结果 JSON」保存按下按钮时的这一帧记录。默认不会将本地结果混进 8089 统计、触发录像、控制云台或修改设备。

建议至少检查一张空场景、一张边缘目标、一张横竖比例不同的图片和一张多类别图片。OBB 还应检查接近竖直的目标。不同后端各自执行预处理和抑制，边缘位置、临界分数及重叠框可能存在差异。

## 在前台核对类别和版本

加载成功后点「类别与版本…」。单图推理完成并卸载后，在改动设置或换图前仍能查看该次结果。每行按从 0 开始的类别 ID 对照模型原名和最终显示名。模型没有内置名称时，模型原名列显示「未提供」。自定义脚本只在预测时返回名称、又没有指定类别表时，结果只保留本帧实际检测到的类别，无法据此得出完整类别表。

- `model_version` 优先记录 ONNX 文件声明的正整数版本，忽略 0 和运行库表示缺失的最大整数。没有此值时读取 ONNX 自定义元数据或 PyTorch 检查点明确填写的 `model_version`。未提供时不从文件名猜测版本。
- 元数据 `version` 常指训练或导出工具版本，单独显示。两类版本只取简短、可显示且不含路径分隔符的字符串或整数。手填「版本备注」单独保存。三者均不能证明当前连接的设备使用该模型。
- JSON 中 `class_names` 按 ID 列出本机显示名，`model_info.names` 保留内置顺序，`model_info.model_version` 和 `model_info.metadata_version` 只在相应信息可用时输出。顶层 `version` 仍为手填备注。模型文件按实际路径、大小和修改时间检查，类别表按内容检查，无法识别原路径、长度和修改时间全部保持不变的权重替换。

## Ultralytics 和 ONNX 约定

[PyTorch 适配器](../adapters/torch_backend.py) 接收本机已存在的 Ultralytics 检测或 OBB 权重。普通框使用 xyxy，旋转框使用四角顶点。示例参考 [Ultralytics 预测接口](https://docs.ultralytics.com/modes/predict/)。自行更改过模型定义时，需要安装相应项目依赖，也可使用自定义适配器。

[ONNX 适配器](../adapters/onnx_backend.py) 可独立运行，不依赖 PyTorch。下例在训练或导出环境中执行。导出环境另需 onnx，参考 [Ultralytics 导出说明](https://docs.ultralytics.com/modes/export/)。

```python
from pathlib import Path
from ultralytics import YOLO

weights = Path("runs/detect/train/weights/best.pt").resolve(strict=True)
model = YOLO(str(weights))
print(model.export(format="onnx", imgsz=640, batch=1, dynamic=False,
                   simplify=False, opset=17, device="cpu"))
```

- 选择原始检测头输出，不在图内做 NMS。一个 RGB NCHW 输入，形状 [1,3,S,S]，float32 或 float16。按长边等比缩放，常量 114 居中补边，像素除以 255。
- 一个浮点输出，形状 [1,C,N] 或 [1,N,C]。C 依次为中心 x、中心 y、宽、高、所有类别概率。OBB 最后多一个弧度角。无单独 objectness 通道。坐标使用输入像素单位。
- 按类别分别抑制重复框，逆向扣除补边并还原尺度。存在维度歧义时拒绝解释。二分类模型要求步长 8、16、32 的完整预测网格。端到端输出、额外 objectness、多输出分割头、姿态估计、纯分类模型及厂商 .engine 需另写适配器。
- 验证导出过程时，使用 `python -B tests/ai/test_onnx.py --export-check`。测试构建随机参数的 YOLOv8n、YOLO11n 及各自的 OBB 网络，在临时目录导出和运行，不下载训练权重。

## 自定义 PyTorch 接口

从 [example_custom.py](../adapters/example_custom.py) 复制一份到自己的训练目录，替换网络结构、权重加载、预处理与输出解码。仅保存参数时，先构建相同结构，再加载 `state_dict`，参考 [PyTorch 保存与加载](https://docs.pytorch.org/tutorials/beginner/saving_loading_models.html)。样例使用 `weights_only=True`、严格参数匹配、`eval()` 与 `inference_mode()`。按需要自行实现 NMS 和坐标逆变换。

- `load(config)` 每次启动调用一次，返回 `predict(image_rgb)`。脚本目录加入 Python 导入路径，便于复用同目录下的网络定义。
- `config` 提供 model、plugin 的本地绝对路径，backend、task、device、size、conf、iou、labels、version。device 取 cpu、mps 或 cuda:0。
- 输入是 H × W × 3 的连续 NumPy uint8 RGB 数组。返回一个列表，每个条目包含从 0 开始的整数 class_id、可显示的 label、0 到 1 的 score 及 4 个按周向排列的像素点。没有目标时返回空列表。指定了类别表时，输出的类别编号必须在表内。普通框也可改用 xyxy 四坐标，程序会自动转为四角，图像左上角是原点，x 向右，y 向下。

```json
[{"class_id":0,"label":"样例区域","score":0.93,"points":[[10,20],[90,20],[90,75],[10,75]]}]
```

[Qt 进程管理](../src/ai/Inference.cpp) 和 [Python 入口](../adapters/worker.py) 以本地标准输入、输出交换 UTF-8 JSON 行，协议版本 v=1。先 init → ready，再逐个 frame → result，失败返回 error。每帧只传序号、宽、高和去除行尾填充的 RGB 字节（Base64）。退出时关闭输入。内置路径无需网络推理服务。自定义脚本拥有当前用户权限，只运行可信脚本和权重。

## 结果含义与限制

- 一次只加载一个模型，处理一个来源。默认最高 5 帧/秒，可改为 1 至 30。忙时跳过中间帧。相同静态预览不重复送检。加载上限 120 秒，单帧上限 60 秒。成功结果最多保留 300 个框。总耗时包含传输与处理，推理耗时含适配器的预处理及后处理。
- 结果使用实际送检图像的像素坐标。长边超过 3100 的单图会缩小。48M 按预览分辨率处理，视频使用已解码预览。旋转框顶点可能超出图像，显示时裁剪。不要直接将这些坐标用于原始 48M 图像，当前未实现全分辨率切片。
- 导出数据包含本地来源、采样时间、尺寸、会话内帧序号、模型文件名、手填版本备注、配置与四角坐标。模型、脚本和类别文件的路径保存在本机应用设置中。不要把私有权重、数据集或测试画面提交到 Git。
- 可选后端使用第三方软件，分发前请核对对应版本和权重的许可，参见 [Ultralytics 许可说明](https://www.ultralytics.com/license)。

## 开发者复测

在已配置 Qt、CMake 的仓库根目录执行。基础构建不需要安装 AI 依赖。下列命令启用可选模型测试。Windows 将解释器换成 `.venv\Scripts\python.exe`，多配置生成器使用 Release。

```sh
.venv/bin/python -m pip install -r adapters/requirements-test.txt
cmake -S . -B build-ai -DCMAKE_BUILD_TYPE=Release -DCAMERA_AI_TESTS=ON -DPython3_EXECUTABLE="$PWD/.venv/bin/python"
cmake --build build-ai --config Release --parallel 4
ctest --test-dir build-ai -C Release -R 'ai_|test_worker|test_models|test_onnx' --output-on-failure
```

生成的图片和 JSON 位于 `build-ai/checks/ai/`。可用 `.venv/bin/python tests/ai/test_models.py --device mps` 单独检查 Apple 加速，或在可用的显卡环境中传 `--device cuda:0`。这些用例核对加载、推理、输出及坐标，不测业务准确率。
