"""Create one local three-class ONNX from two pinned, separately licensed detectors."""
import argparse
import hashlib
import json
import math
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPException
import urllib.request

import numpy as np
import onnx
from onnx import TensorProto as T, compose, helper as h, numpy_helper as nh

ROOT = Path(__file__).resolve().parents[1] / "local" / "flight-eval"
# Both releases declare AGPL-3.0. The source project license does not cover their parameters.
WEIGHTS = {
    "YOLO11s": ("mobilint/YOLO11s", "7612b9ec00f2b934874036a11662edf64682bc3d", "yolo11s.onnx",
                "2b5dd28d7482c98253178abb0f7e8b178206b3b4ef840673d4633728c502e1f6"),
    "yolo26n-drone": ("illimax/yolo26n-drone", "100861421cba83a9a02a16506d9c55e1b320a1cb",
                      "yolo26n-drone-1280.onnx", "5f939cf573a140693eb5a83a777435c921b2cfedd0600a94f4065567cec4eee4"),
}
LABELS = ["人", "无人机", "鸟"]


SIZES = {"YOLO11s": 38003815, "yolo26n-drone": 10359570}


def download(url, size):
    """Validate partial responses and retry short reads before checking the complete file."""
    chunk = 3 * 1024 * 1024

    def read(start):
        end = min(start + chunk, size) - 1
        for suffix in ("", "?download=true", "?raw=true"):
            request = urllib.request.Request(url + suffix, headers={"Range": f"bytes={start}-{end}"})
            try:
                with urllib.request.urlopen(request, timeout=60) as response:
                    if response.status == 200:
                        data = response.read(size + 1)
                        if len(data) == size:
                            return data if not start else data[start:end+1]
                    elif (response.status == 206 and
                          response.headers.get("Content-Range") == f"bytes {start}-{end}/{size}"):
                        data = response.read(end - start + 2)
                        if len(data) == end - start + 1:
                            return data
                    problem = "incomplete or mismatched response"
            except (OSError, HTTPException) as exc:
                problem = str(exc)
        raise OSError(f"Could not fetch bytes {start}-{end}: {problem}")

    first = read(0)
    if len(first) == size:
        return first
    parts = [first]
    with ThreadPoolExecutor(max_workers=4) as pool:
        for part in pool.map(read, range(chunk, size, chunk)):
            parts.append(part)
            print(f"  {min(len(parts)*chunk, size)} / {size} bytes", flush=True)
    return b"".join(parts)


def checked_model(folder, name, fetch):
    repo, rev, filename, sha = WEIGHTS[name]
    path = folder / (name + ".onnx")
    if not path.exists() and fetch:
        folder.mkdir(parents=True, exist_ok=True)
        url = f"https://huggingface.co/{repo}/resolve/{rev}/{filename}"
        print("Downloading", url, flush=True)
        data = download(url, SIZES[name])
        if hashlib.sha256(data).hexdigest() != sha:
            raise ValueError(f"{name}: downloaded weights do not match the pinned revision")
        with path.open("xb") as out:
            out.write(data)
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != sha:
        raise ValueError(f"Missing or mismatched {path}. See docs/three-classes.md.")
    m = onnx.load(str(path), load_external_data=False)
    if any(i.external_data for i in m.graph.initializer):
        raise ValueError("External data is unsupported")
    return m


def assemble(folder, floor=0.50, fetch=False, plain=False):
    """Keep each head's winning original class. Preserve raw scores and per-class NMS downstream."""
    if not math.isfinite(floor) or not 0 <= floor <= 1:
        raise ValueError("Drone minimum must be in [0,1]")
    nodes, constants = [], []

    def tensor(name, data, dtype=np.int64):
        constants.append(nh.from_array(np.array(data, dtype=dtype), name))
        return name

    def op(kind, name, *ins, **kwargs):
        nodes.append(h.make_node(kind, list(ins), [name], name=name, **kwargs))
        return name

    def branch(model_name, prefix, input_name):
        model = checked_model(folder, model_name, fetch)
        if model.opset_import[0].version != 19:
            model = onnx.version_converter.convert_version(model, 19)
        graph = compose.add_prefix(model, prefix).graph
        for node in graph.node:
            for i, key in enumerate(node.input):
                if key == graph.input[0].name:
                    node.input[i] = input_name
        nodes.extend(graph.node)
        constants.extend(graph.initializer)
        return graph.output[0].name

    small = op("AveragePool", "half", "images", kernel_shape=[2, 2], strides=[2, 2])
    common = branch("YOLO11s", "common/", small)
    sky = branch("yolo26n-drone", "sky/", "images")
    xywh = tensor("xywh", [0, 1, 2, 3])
    zero = tensor("zero", 0, np.float32)

    def best(output, count, key):
        scores = op("Gather", key + "scores", output, tensor(key + "ids", range(4, count + 4)), axis=1)
        return op("ArgMax", key + "top", scores, axis=1, keepdims=1)

    def select(output, winners, index, key):
        mask = op("Equal", key + "mask", winners, tensor(key + "id", index))
        prob = op("Gather", key + "raw", output, tensor(key + "channel", [index+4]), axis=1)
        return op("Where", key + "score", mask, prob, zero)

    common_top = best(common, 80, "general")
    person = select(common, common_top, 0, "person")
    bird = select(common, common_top, 14, "bird")
    drone = select(sky, best(sky, 4, "air"), 0, "drone")
    allowed = op("GreaterOrEqual", "pass_floor", drone, tensor("floor", floor, np.float32))
    drone = op("Where", "qualified", allowed, drone, zero)
    # Branches have 8400 and 33600 candidate rows. Do not pair anchors by index.
    person_boxes = op("Gather", "common640", common, xywh, axis=1)
    scaled = op("Mul", "common1280", person_boxes, tensor("scale", 2, np.float32))
    air_boxes = op("Gather", "air1280", sky, xywh, axis=1)
    count = 42000
    if not plain:
        # Keep the dense heads intact for --plain. For conflict checks cap pairwise work at 512².
        limit = tensor("count", [512])
        flat = tensor("flat", [512])
        half = tensor("ratio", 0.5, np.float32)

        def shortlist(score, key):
            nodes.append(h.make_node("TopK", [score, limit], [key+"values", key+"indices"], axis=2))
            indices = op("Reshape", key+"vector", key+"indices", flat)
            def take(name, rows):
                return op("Gather", key+name, rows, indices, axis=2)
            return key+"values", take

        def edges(key, boxes, column):
            coords = []
            for i, name in enumerate(["x", "y", "w", "h"]):
                item = op("Gather", key+name, boxes, tensor(key+name+"idx", [i]), axis=1)
                if column:
                    item = op("Transpose", key+name+"col", item, perm=[0, 2, 1])
                coords.append(item)
            x, y, w, height = coords
            hw = op("Mul", key+"hw", w, half)
            hh = op("Mul", key+"hh", height, half)
            return (op("Sub", key+"left", x, hw), op("Sub", key+"top_y", y, hh),
                    op("Add", key+"right", x, hw), op("Add", key+"bottom", y, hh),
                    op("Mul", key+"area", w, height))

        airplane = select(common, common_top, 4, "airplane")
        general, take_common = shortlist(op("Max", "competitor", person, bird, airplane), "c")
        drone, take_air = shortlist(drone, "u")
        scaled, air_boxes = take_common("boxes", scaled), take_air("boxes", air_boxes)
        person, bird = take_common("person", person), take_common("bird", bird)
        x, y, X, Y, s = edges("g", scaled, False)
        l, t, r, b, z = edges("d", air_boxes, True)

        def intersect(a, b, c, d, key):
            lower = op("Max", key+"lo", a, c)
            upper = op("Min", key+"hi", b, d)
            return op("Max", key+"intersection", op("Sub", key+"delta", upper, lower), zero)

        inter = op("Mul", "intersection", intersect(x, X, l, r, "x"), intersect(y, Y, t, b, "y"))
        union = op("Sub", "union", op("Add", "sumarea", s, z), inter)
        overlap = op("Greater", "overlap", inter, op("Mul", "required", union, tensor("iou", .45, np.float32)))
        # Scores across two detectors are not calibrated. This is a heuristic, not a probability.
        rival = op("Where", "matched_common", overlap, general, zero)
        strongest = op("ReduceMax", "rival", rival, tensor("cols", [2]), keepdims=1)
        best_other = op("Transpose", "common_rival", strongest, perm=[0, 2, 1])
        veto = op("Greater", "veto", best_other, op("Add", "margin", drone, tensor("gap", .10, np.float32)))
        drone = op("Where", "resolved_drone", veto, zero, drone)
        # Suppress duplicate bird labels for the same object when a stronger drone survives.
        other = op("Transpose", "remaining_air", drone, perm=[0, 2, 1])
        rival = op("Where", "matched_air", overlap, other, zero)
        best_air = op("ReduceMax", "drone_rival", rival, tensor("rows", [1]), keepdims=1)
        bird = op("Where", "resolved_bird", op("Greater", "prefer_drone", best_air, bird), zero, bird)
        count = 1024
    blank1 = op("Mul", "blank1", person, zero)
    blank2 = op("Mul", "blank2", drone, zero)
    g = op("Concat", "ground", scaled, person, blank1, bird, axis=1)
    a = op("Concat", "air", air_boxes, blank2, drone, blank2, axis=1)
    op("Concat", "predictions", g, a, axis=2)
    graph = h.make_graph(nodes, "camera_three", [h.make_tensor_value_info("images", T.FLOAT, [1,3,1280,1280])],
                         [h.make_tensor_value_info("predictions", T.FLOAT, [1,7,count])], constants)
    result = h.make_model(graph, producer_name="camera-workbench-qt", ir_version=9,
                          opset_imports=[h.make_opsetid("", 19)])
    h.set_model_props(result, {
        "task": "detect", "names": json.dumps(dict(enumerate(LABELS)), ensure_ascii=False),
        "imgsz": "[1280,1280]", "args": '{"nms": false}', "drone_min": str(floor),
        "description": "COCO YOLO11s person and bird + YOLO26n-drone, no retraining",
        "conflict_rule": "off" if plain else "iou0.45-margin0.10-top512", "sources": json.dumps(WEIGHTS), "license": "Upstreams declare AGPL-3.0. See source model cards."
    })
    onnx.checker.check_model(result)
    return result


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--plain", action="store_true", help="omit cross-model conflict rules")
    ap.add_argument("--fetch", action="store_true", help="download missing pinned third-party weights")
    ap.add_argument("--models", type=Path, default=ROOT / "models")
    ap.add_argument("--output", type=Path, default=ROOT / "three-1280.onnx")
    ap.add_argument("--drone-min", type=float, default=0.50)
    args = ap.parse_args()
    if args.output.exists():
        ap.error("Output exists. Please choose a new --output filename.")
    data = assemble(args.models, args.drone_min, args.fetch, args.plain).SerializeToString()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("xb") as file:
        file.write(data)
    print(args.output, len(data), hashlib.sha256(data).hexdigest())
