"""Ultralytics PyTorch checkpoints and compatible TensorRT exports. Load only models from trusted training runs."""
import os
from pathlib import Path
import tempfile


def create(config):
    path = Path(config["model"])
    engine = config["backend"] == "tensorrt"
    if engine:
        if not path.is_absolute() or not path.is_file() or path.suffix.lower() != ".engine":
            raise ValueError("请选择本机 YOLO .engine 文件")
        if config["device"] != "cuda:0":
            raise ValueError("TensorRT 需要 NVIDIA CUDA 0")
    elif path.suffix.lower() != ".pt" or not path.is_absolute() or not path.is_file():
        raise ValueError("选择本地 Ultralytics 训练生成的 .pt 文件")
    # Set these before the first import. Avoid writing to a user's training settings.
    scratch = tempfile.TemporaryDirectory(prefix="camera-yolo-")
    os.environ.update(YOLO_CONFIG_DIR=scratch.name, YOLO_OFFLINE="true", YOLO_AUTOINSTALL="false",
                      YOLO_VERBOSE="false", WANDB_MODE="disabled", HF_HUB_OFFLINE="1")
    import numpy as np
    import torch
    if engine:
        if not torch.cuda.is_available():
            raise ValueError("当前环境没有可用的 NVIDIA CUDA，无法运行 TensorRT 引擎")
        try:
            import tensorrt  # noqa: F401
        except ImportError as exc:
            raise ValueError("请在选定的 Python 环境中安装与显卡及引擎匹配的 TensorRT") from exc
    from ultralytics.utils import downloads

    # Some versions rewrite a filename and look on GitHub even in offline mode.
    # This worker owns one model for its lifetime. Never resolve another asset.
    def only_selected(file, *args, **kwargs):
        if Path(file) != path or not path.is_file():
            raise ValueError("仅可读取当前选定的本地权重")
        return str(path)

    def no_download(*args, **kwargs):
        raise ValueError("本地推理已禁用资源下载")

    downloads.attempt_download_asset = only_selected
    downloads.safe_download = downloads.download = no_download
    from ultralytics import YOLO

    device, task = config["device"], config["task"]
    if device == "mps" and not torch.backends.mps.is_available():
        raise ValueError("当前 PyTorch 环境无法使用 MPS，请尝试 CPU")
    if device == "cuda:0" and not torch.cuda.is_available():
        raise ValueError("当前 PyTorch 环境无法使用 CUDA，请尝试 CPU")
    try:
        model = YOLO(str(path), task=task, verbose=False) if engine else YOLO(str(path), verbose=False)
        if engine:
            # Deserialization and shape checks happen lazily. Validate them before sending ready.
            model.predict(source=np.zeros((config["size"], config["size"], 3), dtype=np.uint8),
                          device=device, imgsz=config["size"], verbose=False, save=False, show=False)
    except (KeyError, AttributeError, TypeError) as exc:
        if engine:
            raise ValueError(f"TensorRT 引擎与当前环境或 YOLO 输出不匹配。{exc}") from exc
        raise ValueError(f"需要完整的 Ultralytics .pt 文件。单独的 state_dict 请选自定义后端。{exc}") from exc
    if model.task != task:
        raise ValueError(f"权重对应任务为 {model.task}，当前设置为 {task}")
    names = model.names
    if set(names) != set(range(len(names))):
        raise ValueError("模型类别编号须从 0 连续排列")
    if config["labels"] and len(config["labels"]) != len(names):
        raise ValueError("自定义类别数与模型类别数不一致，请清空类别表或按训练顺序填写完整")

    @torch.inference_mode()
    def predict(image_rgb):
        # Ultralytics expects a BGR ndarray and maps predictions to input pixels.
        bgr = np.ascontiguousarray(image_rgb[:, :, ::-1])
        result = model.predict(source=bgr, device=device, imgsz=config["size"],
                               conf=config["conf"], iou=config["iou"], max_det=300,
                               verbose=False, save=False, save_txt=False, show=False)[0]
        boxes = result.obb if task == "obb" else result.boxes
        if boxes is None:
            raise ValueError("推理结果不含所选类型的检测框")
        coords = (boxes.xyxyxyxy if task == "obb" else boxes.xyxy).cpu().tolist()
        detections = []
        for cid, score, points in zip(boxes.cls.cpu().tolist(), boxes.conf.cpu().tolist(), coords):
            cls = int(cid)
            if cls != cid:
                raise ValueError("输出类别编号需要整数")
            if task == "detect":
                x1, y1, x2, y2 = points
                points = [[x1, y1], [x2, y1], [x2, y2], [x1, y2]]
            detections.append(dict(class_id=cls, score=score, label=result.names[cls], points=points))
        return detections

    checkpoint = model.ckpt if not engine and isinstance(model.ckpt, dict) else {}
    predict.model_info = {"names": [names[i] for i in range(len(names))],
                          "model_version": checkpoint.get("model_version"),
                          "metadata_version": checkpoint.get("version")}
    predict.settings_dir = scratch
    return predict
