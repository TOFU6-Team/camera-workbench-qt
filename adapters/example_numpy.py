"""Minimal custom detector. The Qt example supplies a local JSON model, e.g.
{"minimum_red": 180, "margin": 80, "name": "red", "version": "demo-1"}.
The returned rectangle encloses all qualifying pixels. No training or network access.
"""

import json
from pathlib import Path

import numpy as np


def load(config):
    """Load once. Replace this part with your own trusted weights and network."""
    if config["task"] != "detect" or config["device"] != "cpu":
        raise ValueError("NumPy example requires detect and CPU")
    params = json.loads(Path(config["model"]).read_text(encoding="utf-8"))
    red, margin = params["minimum_red"], params["margin"]
    if any(type(x) is not int or not 1 <= x <= 255 for x in (red, margin)):
        raise ValueError("minimum_red and margin must be integers in 1…255")

    def predict(rgb):
        # Input is an H x W x 3 uint8 array, RGB. Coordinates refer to this exact image.
        r, g, b = rgb.transpose(2, 0, 1)
        mask = (r >= red) & (r.astype(np.int16) - np.maximum(g, b) >= margin)
        if not mask.any():
            return []
        # Project onto the two axes instead of allocating coordinates for every pixel.
        x = np.flatnonzero(mask.any(axis=0))
        y = np.flatnonzero(mask.any(axis=1))
        return [dict(class_id=0, score=float(r.max(where=mask, initial=0)) / 255,
                     xyxy=[int(x[0]), int(y[0]), int(x[-1]) + 1, int(y[-1]) + 1])]

    predict.model_info = {"names": [params["name"]], "model_version": params["version"]}
    return predict


# For a torchvision-style detector with one-based foreground IDs, replace load()
# above with this outline, importing your own build_model() and ordered class list.
# Adjust normalization and coordinate conversion to your training pipeline.
#
# def load(config):
#     import torch
#     from my_network import build_model, names
#     model = build_model()
#     model.load_state_dict(torch.load(config["model"], map_location="cpu", weights_only=True))
#     model.to(config["device"]).eval()
#
#     @torch.inference_mode()
#     def predict(rgb):
#         x = torch.from_numpy(rgb).permute(2, 0, 1).float().div(255).to(config["device"])
#         out = model([x])[0]
#         return [dict(class_id=i-1, score=s, xyxy=box) for i, s, box in
#                 zip(out["labels"].tolist(), out["scores"].tolist(), out["boxes"].tolist())]
#
#     predict.model_info = {"names": list(names)}
#     return predict
