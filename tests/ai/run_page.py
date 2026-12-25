"""Run the Qt page with two local models and check exported pixel coordinates."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_onnx import write_fixture
import cv2
import numpy as np

target, output = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="测试 模型 ") as tmp:
    folder = Path(tmp)
    os.environ.update(YOLO_CONFIG_DIR=str(folder), YOLO_OFFLINE="true", YOLO_AUTOINSTALL="false",
                      YOLO_VERBOSE="false", OMP_NUM_THREADS="2")
    import torch
    import ultralytics
    from ultralytics import YOLO

    torch.manual_seed(23)
    cfg = Path(ultralytics.__file__).resolve().parent / "cfg" / "models" / "11" / "yolo11-obb.yaml"
    YOLO(str(cfg), task="obb").save(folder / "旋转框.pt")
    model = folder / "矩形.onnx"
    write_fixture(model, [[16, 16, 12, 8, 0.90]], {"task": "detect", "names": "{0:'region'}",
                                                       "model_version": "batch-17", "version": "tool-9"})
    image = np.zeros((128, 256, 3), dtype=np.uint8)
    image[20:106, 60:190, 2] = 255
    (folder / "图像.png").write_bytes(cv2.imencode(".png", image)[1].tobytes())
    (folder / "labels.txt").write_text("样例区域\n", encoding="utf-8")
    plugin = target.parent / "adapters" / "example_custom.py"
    subprocess.run([sys.executable, "-B", str(plugin), str(folder / "卷积.pth")], check=True)
    subprocess.run([sys.executable, "-B", str(plugin), "--demo"], cwd=folder, check=True)
    preset = folder / "local" / "flight-eval"
    preset.mkdir(parents=True)
    # Synthetic class IDs intentionally stored in a different dictionary insertion order.
    write_fixture(preset / "three-1280.onnx", [[640, 640, 256, 128, .9, .01, .01]],
                  {"task": "detect", "names": "{2:'鸟', 0:'人', 1:'无人机'}"}, dynamic=True)
    (preset / "sample.jpg").write_bytes(cv2.imencode(".jpg", np.full_like(image, 255))[1].tobytes())
    subprocess.run([str(target), sys.executable, str(folder), str(output)], cwd=folder, check=True, timeout=140)
    for name, expected in (("onnx", [[80,32],[176,32],[176,96],[80,96]]),
                           ("custom", [[60,20],[190,20],[190,106],[60,106]])):
        data = json.loads((output / (name + ".json")).read_text(encoding="utf-8"))
        if (data["origin"],data["backend"],data["width"],data["height"],data["version"]) != (
                "local",name,256,128,"check-01"):
            raise AssertionError(data)
        if data["class_names"] != ["样例区域"]:
            raise AssertionError(data)
        if name == "onnx" and data["model_info"] != dict(names=["region"], model_version="batch-17",
                                                         metadata_version="tool-9"):
            raise AssertionError(data)
        box, = data["detections"]
        if box["label"] != "样例区域" or box["points"] != expected or box["class_id"] != 0:
            raise AssertionError(box)
        if str(folder) in json.dumps(data, ensure_ascii=False):
            raise AssertionError("Local directory leaked in JSON")
print("PASS Qt image / YOLO OBB, local ONNX and custom torch / 48M / optional FFmpeg preview")
