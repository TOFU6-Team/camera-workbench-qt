"""One trusted local detector per process. stdin and stdout carry protocol v1 JSONL."""
import base64
import hashlib
import importlib.util
import json
import math
import os
from numbers import Integral, Real
from pathlib import Path
import sys
import time

MAX_PIXELS = 10_000_000
MAX_DETECTIONS = 300


def read_message(limit):
    line = sys.stdin.buffer.readline(limit + 1)
    if not line:
        return None
    if len(line) > limit or not line.endswith(b"\n"):
        raise ValueError("推理请求过长或不完整")
    data = json.loads(line.decode("utf-8"))
    if not isinstance(data, dict) or type(data.get("v")) is not int or data["v"] != 1:
        raise ValueError("接口需要 JSON 对象，协议版本为 1")
    return data


def integer(value, lo, hi, name):
    if isinstance(value, bool) or not isinstance(value, Integral) or not lo <= value <= hi:
        raise ValueError(f"{name} 必须是 {lo} 到 {hi} 之间的整数")
    return int(value)


def number(value, name, probability=False):
    if isinstance(value, bool) or not isinstance(value, Real) or not math.isfinite(value):
        raise ValueError(f"{name} 需要有限数值")
    if probability and not 0 <= value <= 1:
        raise ValueError(f"{name} 超出 0 至 1 范围")
    return float(value)


def label(value):
    if not isinstance(value, str) or not value.strip() or len(value) > 100 or not value.isprintable():
        raise ValueError("类别名须包含 1 至 100 个可显示字符")
    return value


def local_file(value, field):
    if not isinstance(value, str) or not Path(value).is_absolute() or not Path(value).is_file():
        raise ValueError(f"{field} 需要本机已存在文件的绝对路径")
    return Path(value)


def detector(config):
    if config.get("type") != "init" or config.get("backend") not in ("custom", "ultralytics", "onnx", "tensorrt"):
        raise ValueError("请先发送支持的推理后端配置")
    if config.get("task") not in ("detect", "obb"):
        raise ValueError("仅支持 detect 和 obb 两种任务")
    if config.get("device") not in ("cpu", "mps", "cuda:0"):
        raise ValueError("设备须为 cpu、mps 或 cuda:0")
    integer(config.get("size"), 1, 4096, "size")
    for name in ("conf", "iou"):
        number(config.get(name), name, True)
    labels = config.setdefault("labels", [])
    if not isinstance(labels, list):
        raise ValueError("labels 需要按类别编号排列的名称数组")
    for item in labels:
        label(item)
    local_file(config.get("model"), "model")
    if config["backend"] == "custom":
        plugin = local_file(config.get("plugin"), "plugin")
        if plugin.suffix.lower() != ".py":
            raise ValueError("自定义适配器需要 Python 文件")
        # Allow a custom training project to import its own model definition.
        sys.path.insert(0, str(plugin.parent))
        spec = importlib.util.spec_from_file_location("camera_custom_model", plugin)
        module = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = module
        # Execute the exact bytes checked by the GUI, even after rapid same-size edits.
        source = plugin.read_bytes()
        if "plugin_sha256" in config and hashlib.sha256(source).hexdigest() != config["plugin_sha256"]:
            raise ValueError("适配脚本已更改，请核对后手动重新加载")
        exec(compile(source, str(plugin), "exec"), module.__dict__)
        create = getattr(module, "load", None)
        if not callable(create):
            raise ValueError("适配脚本必须提供 load(config) 函数")
    elif config["backend"] in ("ultralytics", "tensorrt"):
        from torch_backend import create
    else:
        from onnx_backend import create
    infer = create(dict(config))
    if not callable(infer):
        raise ValueError("模型加载函数须返回可调用的推理函数")
    return infer


def model_info(config, infer):
    # Expose only ordered labels and explicit version fields. No training paths or other metadata.
    raw = getattr(infer, "model_info", {})
    if not isinstance(raw, dict) or not isinstance(raw.get("names", []), (list, tuple)):
        raise ValueError("model_info 必须为字典，names 需要按类别编号排列的名称数组")
    names = [label(item) for item in raw.get("names", [])]
    labels = config["labels"]
    if config.get("three_preset") and names != ["人", "无人机", "鸟"]:
        raise ValueError("三类预设的内置类别或顺序不符，请核对模型文件")
    if labels and names:
        if len(labels) != len(names):
            raise ValueError("类别表与模型内置类别数量不符")
        original = [v.strip().casefold() for v in names]
        override = [v.strip().casefold() for v in labels]
        if original != override and sorted(original) == sorted(override):
            raise ValueError("类别表与模型内置类别顺序不符，请按类别编号排列")
    info = {"names": names}
    for key in ("model_version", "metadata_version"):
        value = raw.get(key)
        if type(value) in (int, str):
            value = str(value).strip()
            if value and len(value) <= 100 and value.isprintable() and not any(c in value for c in "/\\"):
                info[key] = value
    if len(json.dumps(info, ensure_ascii=False).encode("utf-8")) > 512 * 1024:
        raise ValueError("模型类别表过大")
    return info


def decode(data, np):
    width = integer(data.get("width"), 1, 4096, "width")
    height = integer(data.get("height"), 1, 4096, "height")
    pixels = width * height
    encoded = data.get("rgb")
    if pixels > MAX_PIXELS or not isinstance(encoded, str) or len(encoded) != 4 * pixels:
        raise ValueError("图像尺寸或 RGB 数据长度不正确")
    raw = base64.b64decode(encoded, validate=True)
    if len(raw) != pixels * 3:
        raise ValueError("RGB 图像需要每像素 3 字节")
    return np.frombuffer(raw, dtype=np.uint8).reshape(height, width, 3).copy()


def normalize(items, config):
    if not isinstance(items, list):
        raise ValueError("推理函数须返回检测结果列表")
    labels = config["labels"]
    output = []
    for obj in items:
        if not isinstance(obj, dict):
            raise ValueError("每个检测结果须为字典")
        cls = integer(obj.get("class_id"), 0, 2**31 - 1, "class_id")
        score = number(obj.get("score"), "score", True)
        if score < config["conf"]:
            continue
        if labels and cls >= len(labels):
            raise ValueError("检测结果类别编号超出类别表范围")
        name = labels[cls] if labels else label(obj.get("label", str(cls)))
        points = obj.get("points")
        if "xyxy" in obj:
            if "points" in obj or config["task"] != "detect":
                raise ValueError("xyxy 仅适用于普通检测框，请勿与 points 混用")
            rect = obj["xyxy"]
            if not isinstance(rect, (list, tuple)) or len(rect) != 4:
                raise ValueError("xyxy 需要四个像素坐标")
            x1, y1, x2, y2 = (number(v, "xyxy") for v in rect)
            if x1 >= x2 or y1 >= y2:
                raise ValueError("xyxy 的右下角必须在左上角右下方")
            points = [[x1, y1], [x2, y1], [x2, y2], [x1, y2]]
        if not isinstance(points, (list, tuple)) or len(points) != 4:
            raise ValueError("检测框需要四个顶点")
        corners = []
        for point in points:
            if not isinstance(point, (list, tuple)) or len(point) != 2:
                raise ValueError("每个顶点需要一对像素坐标")
            corners.append([number(p, "坐标") for p in point])
        # Clipping to the input image can collapse a detection in letterbox padding.
        xs, ys = zip(*corners)
        if min(xs) == max(xs) or min(ys) == max(ys):
            continue
        output.append(dict(class_id=cls, label=name, score=score, points=corners))
    return sorted(output, key=lambda box: box["score"], reverse=True)[:MAX_DETECTIONS]


def run(stream):
    def send(kind, **fields):
        payload = json.dumps(dict(v=1, type=kind, **fields), ensure_ascii=False,
                             allow_nan=False, separators=(",", ":"))
        stream.write(payload.encode("utf-8", errors="replace") + b"\n")
        stream.flush()

    try:
        config = read_message(512 * 1024)
        if config is None or config.get("type") == "stop":
            return 0
        infer = detector(config)
        import numpy as np
        info = model_info(config, infer)
        if config["backend"] == "custom" and not config["labels"] and info["names"]:
            config["labels"] = info["names"]
        fields = {"model_info": info} if config.get("include_model_info") else {}
        send("ready", backend=config["backend"], task=config["task"], **fields)
        while True:
            data = read_message(4 * MAX_PIXELS + 1024)
            if data is None or data.get("type") == "stop":
                return 0
            if data.get("type") != "frame":
                raise ValueError("模型就绪后只接受图像或停止指令")
            serial = integer(data.get("id"), 1, 2**53 - 1, "id")
            image = decode(data, np)
            del data
            start = time.perf_counter()
            detections = normalize(infer(image), config)
            ms = round((time.perf_counter() - start) * 1000, 3)
            send("result", id=serial, ms=ms, detections=detections)
            del image
    except Exception as exc:
        message = " ".join(str(exc).split())[:500]
        send("error", message=f"{type(exc).__name__} · {message}")
        return 1


if __name__ == "__main__":
    # Redirect both native libraries and Python prints before importing any ML code.
    with os.fdopen(os.dup(sys.stdout.fileno()), "wb") as protocol:
        os.dup2(sys.stderr.fileno(), sys.stdout.fileno())
        sys.stdout = sys.stderr
        sys.exit(run(protocol))
