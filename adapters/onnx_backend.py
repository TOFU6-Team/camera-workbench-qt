"""CPU inference for raw, anchor-free YOLOv8/11 Detect and OBB ONNX exports."""

import ast
import json
import math
from pathlib import Path

import cv2
import numpy as np
import onnxruntime as ort


def _metadata_value(text):
    # Ultralytics metadata can be a Python literal or JSON. Never execute it.
    if len(text) > 262144:
        raise ValueError("ONNX 元数据过长")
    try:
        return json.loads(text)
    except ValueError:
        return ast.literal_eval(text)


def _names(metadata, labels, task):
    if metadata.get("task", task) != task:
        raise ValueError("所选任务与 ONNX 的 task 不一致")
    args = _metadata_value(metadata["args"]) if metadata.get("args") else {}
    if not isinstance(args, dict):
        raise ValueError("ONNX 的 args 应为字典")
    for info in (metadata, args):
        for key in ("nms", "end2end"):
            if str(info.get(key, False)).lower() not in ("false", "0", "none"):
                raise ValueError("请导出不带内置 NMS 的原始预测，暂不支持端到端输出")

    names = _metadata_value(metadata["names"]) if metadata.get("names") else []
    if isinstance(names, dict):
        keyed = {str(k): v for k, v in names.items()}
        if len(keyed) != len(names) or set(keyed) != {str(i) for i in range(len(names))}:
            raise ValueError("ONNX 类别编号须从 0 连续排列")
        names = [keyed[str(i)] for i in range(len(names))]
    for items in (names, labels):
        if not isinstance(items, list) or any(not isinstance(x, str) or not x.strip() for x in items):
            raise ValueError("类别名应为非空字符串列表")
    if labels and names and len(labels) != len(names):
        raise ValueError("填写的类别数与 ONNX names 不一致")
    if not (labels or names):
        raise ValueError("模型没有 names，请按从 0 开始的顺序填写全部类别名")
    return names


def _check_output(shape, features, size, obb):
    if len(shape) != 3 or (isinstance(shape[0], int) and shape[0] != 1):
        raise ValueError("ONNX 仅支持批次为 1 的三维原始预测")
    if not all(isinstance(n, int) for n in shape[1:]):
        return  # Dynamic dimensions are checked again after inference.
    rows, columns = shape[1:]
    if (rows == features) == (columns == features):
        raise ValueError(f"输出 {shape} 无法确定唯一的 {features} 维特征轴，请核对类别和导出格式")
    count = columns if rows == features else rows
    # With two classes, raw boxes and post-NMS detections have the same
    # feature count. Require a full standard P5 grid for this ambiguous case.
    if features == (7 if obb else 6) and count and count != sum((size // s) ** 2 for s in (8, 16, 32)):
        raise ValueError("两类模型须输出步长 8、16、32 的完整预测网格，请关闭导出时的 NMS")


def _letterbox(image, size, dtype):
    if (not isinstance(image, np.ndarray) or image.dtype != np.uint8
            or image.ndim != 3 or image.shape[2] != 3 or not image.size):
        raise ValueError("ONNX 输入须为 RGB uint8 图像")
    h, w = image.shape[:2]
    gain = size / max(h, w)
    nw, nh = max(1, round(w * gain)), max(1, round(h * gain))
    left, top = (size - nw) // 2, (size - nh) // 2
    canvas = np.full((size, size, 3), 114, dtype=np.uint8)
    canvas[top:top + nh, left:left + nw] = cv2.resize(image, (nw, nh), interpolation=cv2.INTER_LINEAR)
    tensor = np.ascontiguousarray(canvas.transpose(2, 0, 1)[None], dtype=dtype)
    tensor /= 255
    return tensor, gain, left, top


def _decode(output, names, obb, size, conf, iou, transform):
    features = 4 + len(names) + int(obb)
    _check_output(output.shape, features, size, obb)
    rows = output[0].T if output.shape[1] == features else output[0]
    if not len(rows):
        return []
    rows = rows.astype(np.float32, copy=False)
    probs = rows[:, 4:4 + len(names)]
    if not np.isfinite(rows).all() or np.any(probs < 0) or np.any(probs > 1):
        raise ValueError("ONNX 输出应为有限坐标和 0 到 1 的类别概率")
    ids = probs.argmax(axis=1)
    scores = probs.max(axis=1)
    valid = (scores > conf) & (rows[:, 2] > 0) & (rows[:, 3] > 0)
    rows, ids, scores = rows[valid], ids[valid], scores[valid]
    if not len(rows):
        return []

    if obb:
        boxes = [((float(r[0]), float(r[1])), (float(r[2]), float(r[3])), math.degrees(r[-1]))
                 for r in rows]
        suppress = cv2.dnn.NMSBoxesRotated
    else:
        xywh = rows[:, :4].copy()
        xywh[:, :2] -= xywh[:, 2:] * 0.5
        boxes = xywh.tolist()
        suppress = cv2.dnn.NMSBoxes

    kept = []
    for cid in np.unique(ids):
        group = np.flatnonzero(ids == cid)
        indices = suppress([boxes[i] for i in group], scores[group].tolist(), 0.0, iou)
        kept.extend(group[np.asarray(indices, dtype=int).reshape(-1)])
    gain, left, top = transform
    detections = []
    for idx in sorted(kept, key=lambda i: -float(scores[i]))[:300]:
        if obb:
            corners = cv2.boxPoints(boxes[idx])
        else:
            x, y, w, h = boxes[idx]
            corners = [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
        points = [[(float(x) - left) / gain, (float(y) - top) / gain] for x, y in corners]
        cid = int(ids[idx])
        detections.append(dict(class_id=cid, label=names[cid], score=float(scores[idx]), points=points))
    return detections


def create(config):
    """Return an RGB HWC uint8 -> list of detections callable. No network or model downloads."""
    model = Path(config["model"])
    if not model.is_file() or model.suffix.lower() != ".onnx":
        raise ValueError("请选择本地 .onnx 模型文件")
    if config["device"] != "cpu":
        raise ValueError("ONNX 后端仅支持 CPU，请选择 cpu")
    task, size = config["task"], config["size"]
    conf, iou = float(config["conf"]), float(config["iou"])
    if task not in ("detect", "obb") or not 0 <= conf <= 1 or not 0 <= iou <= 1:
        raise ValueError("请检查识别任务、置信度和 IoU 阈值")
    if not isinstance(size, int) or not 32 <= size <= 4096 or size % 32:
        raise ValueError("ONNX 输入边长须为 32 的倍数，范围 32 到 4096")
    options = ort.SessionOptions()
    options.intra_op_num_threads = 2
    session = ort.InferenceSession(str(model), sess_options=options, providers=["CPUExecutionProvider"])
    if len(session.get_inputs()) != 1 or len(session.get_outputs()) != 1:
        raise ValueError("需要一个输入和一个原始预测输出，暂不支持分割或多输出模型")
    source, target = session.get_inputs()[0], session.get_outputs()[0]
    types = {"tensor(float)": np.float32, "tensor(float16)": np.float16}
    if source.type not in types or target.type not in types:
        raise ValueError("ONNX 输入和输出须为 float32 或 float16")
    if len(source.shape) != 4 or any(isinstance(n, int) and n != required
                                     for n, required in zip(source.shape, (1, 3, size, size))):
        raise ValueError(f"模型要求 {source.shape}，请使用 NCHW 并核对输入边长 {size}")
    model_meta = session.get_modelmeta()
    meta = model_meta.custom_metadata_map
    embedded = _names(meta, config.get("labels", []), task)
    names = config.get("labels") or embedded
    obb = task == "obb"
    _check_output(target.shape, 4 + len(names) + int(obb), size, obb)

    def predict(image):
        tensor, *transform = _letterbox(image, size, types[source.type])
        output = session.run([target.name], {source.name: tensor})[0]
        return _decode(output, names, obb, size, conf, iou, transform)

    # "version" is often the exporting tool's version. Do not call it the model revision.
    # ONNX Runtime reports INT64_MAX on some builds if the model_version field is absent.
    revision = model_meta.version
    if not (0 < revision < 2**63 - 1):
        revision = meta.get("model_version")
    predict.model_info = {"names": embedded, "model_version": revision, "metadata_version": meta.get("version")}
    return predict
