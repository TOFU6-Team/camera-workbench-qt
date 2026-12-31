#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
for file in requirements-onnx.txt local/flight-eval/{three-1280.onnx,sample.jpg}; do
    [[ -s "$file" ]] || { echo "缺少 $file，请完整解压 AI 包。" >&2; exit 1; }
done
supported() {
    "$1" -I -c 'import sys; sys.exit(not (3,10) <= sys.version_info[:2] <= (3,12))' 2>/dev/null
}
if [[ ! -e .venv && ! -L .venv ]]; then
    for py in python3.12 python3.11 python3.10 python3; do
        if supported "$py"; then
            "$py" -I -m venv .venv || { echo "请检查 Python 的 venv 组件。" >&2; exit 1; }
            break
        fi
    done
fi
if [[ -L .venv || ! -f .venv/pyvenv.cfg ]] || ! supported .venv/bin/python; then
    echo "需要 Python 3.10–3.12 和 venv。若已有旧 .venv，请先将其改名备份。" >&2
    exit 1
fi
echo "正在为此目录的 .venv 安装 ONNX 推理依赖，首次安装需要联网。"
.venv/bin/python -I -m pip --require-virtualenv install --only-binary=:all: -r requirements-onnx.txt
.venv/bin/python -I - <<'PY'
import cv2
import numpy as np
import onnxruntime as ort

sample = cv2.imread("local/flight-eval/sample.jpg")
if sample is None:
    raise SystemExit("无法读取 sample.jpg")
session = ort.InferenceSession("local/flight-eval/three-1280.onnx", providers=["CPUExecutionProvider"])
rgb = cv2.cvtColor(cv2.resize(sample, (1280, 1280)), cv2.COLOR_BGR2RGB)
data = np.ascontiguousarray(rgb.transpose(2, 0, 1)[None], dtype=np.float32) / 255
output, = session.run(None, {session.get_inputs()[0].name: data})
if output.shape[:2] != (1, 7) or not output.size or not np.isfinite(output).all():
    raise SystemExit("三类模型输出异常")
print("三类模型已在 CPU 上完成样图推理。请运行 bash start.sh。")
PY
