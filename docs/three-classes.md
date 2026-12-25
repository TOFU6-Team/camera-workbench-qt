# 人、无人机、鸟三类检测

这是一组可替换的本地试验权重，采用两个预训练检测器和一套跨模型的重叠框规则。它可以测试从画面取样到显示结果的整个过程。未读取相机内部网络或参数，不会修改设备、发送画面或产生设备告警。

## 首次使用

先按 [README](../README.md) 安装 Qt 6 和 CMake。下面使用 Python 3.12。已有相应虚拟环境时跳过创建步骤。只在主动运行 `--fetch` 时下载公开权重。建议先查看下方两个模型的许可和用途。

macOS、Ubuntu 在项目根目录执行

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r adapters/requirements-onnx.txt "onnx>=1.16,<2"
.venv/bin/python scripts/compose_three.py --fetch
./run.sh --ai
```

Windows PowerShell 在项目根目录执行

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r adapters/requirements-onnx.txt "onnx>=1.16,<2"
.\.venv\Scripts\python.exe scripts\compose_three.py --fetch
.\run.cmd --ai
```

1. 在「系统设置 → 本地识别」点击「三类模型」。会填入 ONNX Runtime、CPU、矩形框、1280 px、置信度 0.25 和 NMS IoU 0.45。类别名从模型读取。检查 Python 指向本项目的虚拟环境。预设缺失、空文件或不可读时不会调用先前手动选择的同名模型。预设启动还会核对内置类别顺序，只有按 0 人、1 无人机、2 鸟排列的模型才会继续。若自训模型顺序不同，请用「模型文件」直接选择。
2. 选一张图片，或者先在「视频监控」或「本地回放」打开画面，再切换画面来源。若准备了 `local/flight-eval/sample.jpg` 且当前图片栏为空，预设会自动填入这张图。
3. 点击「加载并运行」。可用「类别与版本…」核对实际类别名称，再导出当前帧 JSON。组合脚本未声明模型版本，显示「未提供」属正常现象。图片检测后自动卸载，连续画面会按指定频率取样。脚本只需成功运行一次，后续可离线运行。标准仓库不含权重和测试图片。

脚本拒绝覆盖既有输出。若没有网络，请把以下两个固定版本的文件按表中名称放到 `local/flight-eval/models/`，运行相同命令并省略 `--fetch`。脚本按 SHA-256 核对全部参数文件，校验失败不会加载。只使用可信来源。可指定 `--models`、`--output` 改用其他目录。

| 公开参数 | 本地文件名 | 使用的类别 |
| --- | --- | --- |
| [mobilint/YOLO11s](https://huggingface.co/mobilint/YOLO11s/blob/7612b9ec00f2b934874036a11662edf64682bc3d/yolo11s.onnx) | `YOLO11s.onnx` | COCO 的 0 人、14 鸟。4 飞机只参与冲突判断 |
| [illimax/yolo26n-drone](https://huggingface.co/illimax/yolo26n-drone/blob/100861421cba83a9a02a16506d9c55e1b320a1cb/yolo26n-drone-1280.onnx) | `yolo26n-drone.onnx` | 原模型的 0 无人机 |

两个模型卡均标注 AGPL-3.0。[无人机模型说明](https://huggingface.co/illimax/yolo26n-drone)建议只使用无人机输出，并提到部分训练集的商用条款未明确。对外分发或部署前应另行核实权重、训练数据和依赖的授权。项目 MIT 许可仅适用于本项目原创代码。

## 接口和参数

[组合脚本](../scripts/compose_three.py) 生成 `local/flight-eval/three-1280.onnx`。两个分支仍保有各自的参数，未做联合训练。一次调用运行两套网络。

- 输入为 `float32[1,3,1280,1280]`。按比例缩放、居中填充 114、RGB 除以 255。通用分支通过 2 × 2 平均池化接收 640 图像，输出坐标乘 2。无人机分支使用 1280 图像。
- 每个候选只保留原网络类别中得分最高的一类。默认无人机分数须 ≥ 0.50，所有输出还须大于界面全局阈值。降低界面阈值无法突破模型内部门槛。要试其他下限，请用 `--drone-min 0.40 --output local/flight-eval/trial.onnx` 重新组合并手动选择新文件。
- 在两支各取最高的 512 个候选。若 IoU > 0.45 且人、鸟或飞机的得分比无人机高出 0.10 以上，移除对应无人机候选。仍保留的无人机可压制得分更低的重叠鸟框。分数没有跨模型校准，可能出现同物多标签，也可能压掉相邻真实目标。
- 输出为 `float32[1,7,1024]`，按 `cx, cy, w, h, 人, 无人机, 鸟` 排列。类别编号依次为 0、1、2。应用继续按类别执行 NMS，最后还原到原图像素。内部冲突判断独立于界面 NMS。`--plain` 关闭冲突判断及候选截断，输出为 `[1,7,42000]`，无人机分数下限不变。
- [离线单元测试](../tests/ai/test_three.py) 用确定性张量检查类别映射、坐标、分支重叠、阈值和文件校验。测试命令为 `python -B tests/ai/test_three.py`，无需联网或真实参数。

## 后续换成自训模型

团队若训练单一三类 YOLO，可以沿用 `0 人、1 无人机、2 鸟`，模型本身已有其他顺序时按其实际类别表读取。按[自训模型指南](local-ai.md)直接选用可信的 `best.pt`、原始输出 ONNX 或自定义适配器，按训练格式设置输入尺寸和类别。上面的组合脚本绑定了两份特定权重的输入、输出和类别，不能通过改文件名来接入其他模型。

验收时应按场地、摄像头和拍摄日期隔离训练与测试视频，三类对象同时标注，补入飞机、风筝、昆虫、树影和无目标时段。除逐类精确率与召回率，还应记录每小时误报、连续漏检时长、目标像素尺寸及视频端到端延迟。
