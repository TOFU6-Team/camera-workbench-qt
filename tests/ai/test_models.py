"""Integration checks with locally initialized, untrained YOLO11 checkpoints."""
import argparse
import base64
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

WORKER = Path(__file__).resolve().parents[2] / "adapters" / "worker.py"


def check(task, model, folder, device):
    width, height = 160, 128
    config = dict(v=1, type="init", backend="ultralytics", model=str(model), task=task,
                  device=device, size=160, conf=0.0, iou=0.5, labels=[], version="random-test",
                  include_model_info=True)
    rgb = base64.b64encode(bytes([80, 120, 200]) * (width * height)).decode("ascii")
    frame = dict(v=1, type="frame", id=17, width=width, height=height, rgb=rgb)
    wire = "".join(json.dumps(m) + "\n" for m in [config, frame, dict(v=1, type="stop")])
    run = subprocess.run([sys.executable, "-B", "-u", "-X", "utf8", str(WORKER)], cwd=folder,
                         input=wire.encode("utf-8"), capture_output=True, timeout=45)
    if run.returncode:
        raise RuntimeError((run.stdout + run.stderr).decode("utf-8", errors="replace")[:2000])
    ready, reply = [json.loads(line) for line in run.stdout.splitlines()]
    info = ready.pop("model_info")
    if not info["names"] or info.get("model_version") == "random-test":
        raise AssertionError(info)
    if ready != dict(v=1, type="ready", backend="ultralytics", task=task):
        raise AssertionError(ready)
    boxes = reply["detections"]
    if reply["id"] != 17 or reply["type"] != "result" or not 1 <= len(boxes) <= 300:
        raise AssertionError("Expected predictions at zero threshold from initialized network")
    for box in boxes:
        if info["names"][box["class_id"]] != box["label"]:
            raise AssertionError("Label does not match the class ID in the checkpoint")
        if len(box["points"]) != 4 or not 0 <= box["score"] <= 1:
            raise AssertionError(box)
        if task == "detect":
            p1, p2, p3, p4 = box["points"]
            if not (p1[0] < p3[0] <= width and p1[1] < p3[1] <= height
                    and p2 == [p3[0], p1[1]] and p4 == [p1[0], p3[1]]):
                raise AssertionError(box)
    if task == "obb" and not any(len({round(x, 2) for x, _ in b["points"]}) > 2 for b in boxes):
        raise AssertionError("Expected at least one rotated box")
    print(f"PASS {task} · YOLO11 {device} · {len(boxes)} boxes · {reply['ms']} ms")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", choices=("cpu", "mps", "cuda:0"), default="cpu")
    device = parser.parse_args().device
    with tempfile.TemporaryDirectory(prefix="YOLO 接口 ") as tmp:
        folder = Path(tmp).resolve()
        os.environ.update(YOLO_CONFIG_DIR=str(folder), YOLO_OFFLINE="true", YOLO_VERBOSE="false",
                          YOLO_AUTOINSTALL="false", OMP_NUM_THREADS="2", MKL_NUM_THREADS="2")
        import torch
        import ultralytics
        from ultralytics import YOLO
        torch.manual_seed(23)
        cfg = Path(ultralytics.__file__).resolve().parent / "cfg" / "models" / "11"
        for task, filename in [("detect", "yolo11.yaml"), ("obb", "yolo11-obb.yaml")]:
            config = cfg / filename
            if not config.is_file():
                raise FileNotFoundError(config)
            net = YOLO(str(config), task=task)
            model = folder / f"本地模型 {task}.pt"
            net.save(model)
            check(task, model, folder, device)


if __name__ == "__main__":
    main()
