# 替换检测器与调试 C++ 图像工具

| 需求 | 修改位置 | 是否需要重新编译界面 |
|---|---|---|
| 换成本地 YOLO 或兼容 ONNX 文件 | [本地识别](local-ai.md)中的模型、类别表和运行参数 | 否 |
| 用自己的 PyTorch、传统算法或其他框架输出检测框 | 私有工作目录下的 Python 适配脚本和参数文件 | 否，停止后重新加载 |
| 看一段 C++ 算法对单帧的效果 | [extensions](../extensions) 下的源文件和注册表 | 是，启动脚本会增量构建 |
| 调整相机内部预置类别或波段 | [48M 透传](vendor-2036.md)里的设备预置模型 | 涉及设备写入，和本地检测器相互独立 |

## 用一张测试图检查本地推理

在仓库根目录运行 `python3.12 scripts/setup_example.py`。Windows 使用 `py -3.12 scripts\setup_example.py`。脚本优先复用项目 `.venv`，缺少时建立虚拟环境，只补装 NumPy 并执行示例测试。常规监控和 C++ 调试可以跳过这一步。

1. 用 `./Start.command --ai` 或 `Start.cmd --ai` 启动，在「自研模型」菜单选择「试用 NumPy 示例」。
2. 检查解释器指向项目的 `.venv`。若已保存其他解释器，按脚本输出的路径修改。点「加载并运行」。图片上应只框出右侧红色矩形。示例只检查红色阈值，不能用于评价检测准确率。
3. 停止推理，把 [example_numpy.py](../adapters/example_numpy.py) 复制到 `local/my_detector.py`。另存 `local/params.json`，内容为 `{"minimum_red":180,"margin":80,"name":"red","version":"trial-1"}`。进入「自研模型 → 配置自研模型」，选择这两个本地文件、普通框和 CPU。保留测试图或选本地图片，重新运行。验证识别类别和版本。
4. 把 `load` 中读取 JSON 的部分改为构建网络、载入权重、设为推理模式。加载耗时的工作放在 `load`，逐帧预处理和推理放在 `predict`。示例末尾有 PyTorch 检测器的接法。训练代码、依赖和权重由团队自己提供。
5. 选择实时画面前先在固定图片上核对输出。首帧成功后可通过「恢复上次自研配置」找回设置。恢复后手动运行。脚本修改后应重新检查文件并确认使用。若测试失败，上次通过的配置仍然保留。

## 适配器约定

`load(config)` 接收模型和脚本的绝对路径、任务、运行设备、输入边长、置信度与 IoU 阈值等。返回值是可调用对象。每次调用收到连续的 `uint8` 数组，形状为 `H × W × 3`，通道顺序为 RGB。若自行缩放、补边或裁剪，需把框反算到这张输入图的像素坐标。检测器自行处理重叠框。

```python
def load(config):
    # 用固定输出核对界面坐标。正式使用时换成自己的推理函数。
    def predict(rgb):
        h, w = rgb.shape[:2]
        return [{"class_id": 0, "score": 0.9,
                 "xyxy": [w / 4, h / 4, 3 * w / 4, 3 * h / 4]}]
    predict.model_info = {"names": ["sample"], "model_version": "local-1"}
    return predict
```

- 无目标返回 `[]`。类别从 0 开始，分数取 0 到 1。可用 `model_info.names` 声明完整类别顺序。外部类别表可改显示名称。缺少类别信息时可在框中提供 `label`。
- 普通框 `xyxy` 使用左上和右下坐标。旋转框使用 `points` 的四个周向顶点，普通框也可用四点。两种格式只能选一种。框在界面和导出中统一为四角坐标。
- 只加载可信脚本、依赖和权重。Python 子进程能访问本机文件。脚本校验只提示文件变化，不提供运行隔离。改完脚本后重启识别即可。协议处理见 [worker.py](../adapters/worker.py)，界面与配置见 [LocalAIPage.cpp](../src/ai/LocalAIPage.cpp)。
- 复测用 `.venv/bin/python -B tests/ai/test_worker.py`。未安装 PyTorch 时，对应测试会显示跳过。完整模型测试见[本地识别](local-ai.md)。

## 增加一个 C++ 图像工具

用 `./Start.command --lab` 或 `Start.cmd --lab` 启动。也可以在「系统设置 → 基本设置 → 图像扩展调试」打开。单独启动时无需工作数据库和相机。可切换测试图或本地 PNG/JPEG，调整阈值后点「运行」。左侧为输入，右侧显示结果，底部为本次处理耗时。修改参数会清空旧结果。只有点「导出 PNG」才保存。

例如将以下代码保存为 `extensions/threshold.cpp`。

```cpp
#include "lab/FrameLab.h"

namespace lab {
Tool threshold() {
    return {"Threshold", "Level", 128, [](const QImage &input, int level) {
        auto out = input.convertToFormat(QImage::Format_Grayscale8);
        for (int y = 0; y < out.height(); ++y) {
            auto *row = out.scanLine(y);
            for (int x = 0; x < out.width(); ++x)
                row[x] = row[x] >= level ? 255 : 0;
        }
        return out;
    }};
}
}
```

把 [tools.cmake](../extensions/tools.cmake) 的注册行改为 `set(TOFU_FRAME_TOOLS luminance edges threshold)`。文件名、函数名和注册名须一致。重新运行启动脚本，选择 Threshold。删除注册名并重编译即可停用。新增工具请补相应的像素断言，参见 [extensions.cpp](../tests/device/extensions.cpp)。

```sh
cmake --build build --config Release --target extension_check
ctest --test-dir build -C Release -R "^extensions$" --output-on-failure
```

这个接口用于小型同步调试。工具在界面进程执行，只编译经过团队审查的代码。输入上限为 6400 万像素，预览和导出按最长边 1280 像素的工作图处理，参数取 0 到 255。耗时任务宜使用独立推理进程。这里的处理结果不自动接入实时画面、录像和设备控制。
