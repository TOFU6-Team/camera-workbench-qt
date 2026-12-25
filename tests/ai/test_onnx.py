"""Exercise real ONNX Runtime sessions without downloading weights or contacting a camera."""

import base64
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "adapters"))
from onnx_backend import create


def write_fixture(path, rows, metadata, transposed=False, dynamic=False):
    """Generate a tiny graph whose confidence depends on the center pixel's red channel."""
    data = np.asarray(rows, dtype=np.float32)
    base = data.copy()
    base[:, 4:] = 0
    if metadata.get("task") == "obb":
        base[:, -1] = data[:, -1]
    if not transposed:
        base, data = base.T, data.T
    source_shape = [1, 3, "height", "width"] if dynamic else [1, 3, 32, 32]
    graph = helper.make_graph(
        [helper.make_node("GatherND", ["image", "index"], ["red"]),
         helper.make_node("Mul", ["red", "probabilities"], ["weighted"]),
         helper.make_node("Add", ["base", "weighted"], ["prediction"])],
        "synthetic",
        [helper.make_tensor_value_info("image", TensorProto.FLOAT, source_shape)],
        [helper.make_tensor_value_info("prediction", TensorProto.FLOAT, [1, *base.shape])],
        [numpy_helper.from_array(np.array([0, 0, 16, 16], dtype=np.int64), "index"),
         numpy_helper.from_array((data - base)[None], "probabilities"),
         numpy_helper.from_array(base[None], "base")])
    model = helper.make_model(graph, ir_version=8, opset_imports=[helper.make_opsetid("", 13)])
    helper.set_model_props(model, metadata)
    onnx.checker.check_model(model)
    onnx.save(model, str(path))


class OnnxTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.path = Path(scratch.name) / "检测 样例.onnx"
        self.cfg = dict(model=str(self.path), task="detect", device="cpu", labels=[],
                        size=32, conf=0.25, iou=0.45)
        self.meta = dict(task="detect", names="{1: '杯子', 0: '盒子'}", args="{'nms': False}")
        self.image = np.zeros((32, 64, 3), dtype=np.uint8)
        self.image[:, :, 0] = 255
        # YOLO P5 at 32x32 has 4*4 + 2*2 + 1*1 candidates.
        self.rows = np.zeros((21, 6), dtype=np.float32)
        self.rows[:5] = [[16, 16, 12, 8, .90, .03], [16, 16, 12, 8, .8, .1],
                         [16, 16, 12, 8, .05, .85], [31, 12, 1, 1, .08, .1],
                         [15, 10, 0, 1, .98, .01]]

    def test_input_rgb_letterbox_and_class_nms(self):
        write_fixture(self.path, self.rows, self.meta)
        predict = create(self.cfg)
        results = predict(self.image)
        self.assertEqual([item["label"] for item in results], ["盒子", "杯子"])
        self.assertEqual([item["class_id"] for item in results], [0, 1])
        self.assertAlmostEqual(results[0]["score"], .9)
        np.testing.assert_allclose(results[0]["points"], [[20, 8], [44, 8], [44, 24], [20, 24]])
        blue = self.image[:, :, ::-1].copy()
        self.assertEqual(predict(blue), [])
        self.assertEqual(len(create(dict(self.cfg, conf=.88))(self.image)), 1)

    def test_jsonl_worker(self):
        write_fixture(self.path, self.rows, self.meta)
        hello = dict(self.cfg, v=1, type="init", backend="onnx", version="fixture")
        frames = [dict(v=1, type="frame", id=i, width=64, height=32,
                       rgb=base64.b64encode(image.tobytes()).decode("ascii"))
                  for i, image in enumerate([self.image, np.zeros_like(self.image)], 1)]
        stream = "".join(json.dumps(msg) + "\n" for msg in [hello, *frames, dict(v=1, type="stop")])
        worker = Path(__file__).resolve().parents[2] / "adapters" / "worker.py"
        run = subprocess.run([sys.executable, "-B", "-u", str(worker)], input=stream.encode("utf-8"),
                             capture_output=True, timeout=30)
        self.assertEqual(run.returncode, 0, (run.stdout, run.stderr))
        ready, red, black = [json.loads(line) for line in run.stdout.splitlines()]
        self.assertEqual(ready["type"], "ready")
        self.assertEqual((red["id"], black["id"]), (1, 2))
        self.assertEqual([obj["label"] for obj in red["detections"]], ["盒子", "杯子"])
        self.assertEqual(black["detections"], [])

    def test_label_order_and_revision(self):
        write_fixture(self.path, self.rows, dict(self.meta, model_version="batch-12", version="8.3",
                                               training_path="/private/training"))
        worker = Path(__file__).resolve().parents[2] / "adapters" / "worker.py"

        def start(**options):
            cfg = dict(self.cfg, v=1, type="init", backend="onnx", include_model_info=True)
            cfg.update(options)
            run = subprocess.run([sys.executable, "-B", "-u", str(worker)],
                                 input=(json.dumps(cfg) + "\n").encode(), capture_output=True, timeout=30)
            return json.loads(run.stdout)

        native = start()
        self.assertEqual(native["model_info"], dict(names=["盒子", "杯子"], model_version="batch-12",
                                                     metadata_version="8.3"))
        self.assertEqual(start(labels=["box", "cup"])["model_info"], native["model_info"])
        self.assertIn("顺序", start(labels=["杯子", "盒子"])["message"])
        self.assertIn("三类预设", start(three_preset=True)["message"])
        write_fixture(self.path, self.rows, dict(self.meta, model_version="/private/version"))
        self.assertEqual(start()["model_info"], dict(names=["盒子", "杯子"]))
        graph = onnx.load(self.path)
        graph.model_version = 42
        onnx.save(graph, self.path)
        self.assertEqual(start()["model_info"]["model_version"], "42")

    def test_transposed_dynamic_and_supplied_labels(self):
        write_fixture(self.path, self.rows, {}, transposed=True, dynamic=True)
        with self.assertRaisesRegex(ValueError, "names"):
            create(self.cfg)
        cfg = dict(self.cfg, labels=["item", "cup"])
        results = create(cfg)(self.image.transpose(1, 0, 2).copy())
        self.assertEqual(results[0]["label"], "item")
        np.testing.assert_allclose(results[0]["points"], [[4, 24], [28, 24], [28, 40], [4, 40]])

    def test_obb_radians_and_rotated_nms(self):
        rows = np.zeros((21, 7), dtype=np.float32)
        rows[:4] = [[16, 16, 12, 2, .93, .1, 0], [16, 16, 12, 2, .75, .1, 0],
                    [16, 16, 12, 2, .86, .1, math.pi / 2], [16, 16, 12, 2, .1, .71, 0]]
        write_fixture(self.path, rows, dict(self.meta, task="obb"))
        with self.assertRaisesRegex(ValueError, "task"):
            create(self.cfg)
        results = create(dict(self.cfg, task="obb"))(self.image)
        self.assertEqual([item["class_id"] for item in results], [0, 0, 1])
        np.testing.assert_allclose(np.sort(results[1]["points"], axis=0),
                                   [[30, 4], [30, 4], [34, 28], [34, 28]], atol=1e-4)

    def test_empty_and_invalid_outputs(self):
        write_fixture(self.path, self.rows[:0], self.meta)
        self.assertEqual(create(self.cfg)(self.image), [])
        self.rows[0, 4] = np.nan
        write_fixture(self.path, self.rows, self.meta)
        with self.assertRaisesRegex(ValueError, "概率"):
            create(self.cfg)(self.image)

    def test_export_mismatches(self):
        write_fixture(self.path, self.rows, self.meta)
        for bad in [dict(labels=["single"]), dict(size=64), dict(device="mps")]:
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                create(dict(self.cfg, **bad))
        for rows, meta in [(self.rows, dict(self.meta, args='{"nms":true}')),
                           (self.rows, dict(self.meta, end2end="True")),
                           (np.zeros((300, 6)), self.meta),
                           (np.zeros((6, 6)), self.meta),
                           (np.zeros((21, 7)), self.meta)]:
            write_fixture(self.path, rows, meta, transposed=True)
            with self.subTest(shape=rows.shape, meta=meta), self.assertRaises(ValueError):
                create(self.cfg)


def export_check():
    """Optional round trip from the installed PyTorch architecture YAML files, using random weights."""
    def offline(event, _args):
        if event in ("socket.connect", "socket.sendto", "socket.getaddrinfo"):
            raise RuntimeError("The export test must run offline")

    # The export check runs in its own process and only uses locally installed packages.
    sys.addaudithook(offline)
    previous = Path.cwd()
    with tempfile.TemporaryDirectory(prefix="onnx-export-") as tmp:
        folder = Path(tmp).resolve()
        os.environ.update(YOLO_CONFIG_DIR=str(folder), YOLO_OFFLINE="true",
                          YOLO_AUTOINSTALL="false", YOLO_VERBOSE="false", TORCH_HOME=str(folder),
                          MPLCONFIGDIR=str(folder), HF_HUB_OFFLINE="1", WANDB_MODE="disabled")
        try:
            os.chdir(folder)
            import torch
            import ultralytics
            from ultralytics import YOLO

            torch.manual_seed(21)
            torch.set_num_threads(2)
            cfg = Path(ultralytics.__file__).resolve().parent / "cfg" / "models"
            image = np.full((100, 200, 3), 100, dtype=np.uint8)
            for series in ("v8", "11"):
                for task, suffix in (("detect", ""), ("obb", "-obb")):
                    yaml = folder / f"yolo{series}n{suffix}.yaml"
                    shutil.copyfile(cfg / series / f"yolo{series}{suffix}.yaml", yaml)
                    net = YOLO(str(yaml), verbose=False)
                    path = net.export(format="onnx", imgsz=128, batch=1, dynamic=False,
                                      simplify=False, opset=17, device="cpu")
                    options = dict(model=str(path), task=task, labels=[], size=128, device="cpu", iou=.45)
                    detector = create(dict(options, conf=0.0))
                    if detector.model_info["names"] != [net.names[i] for i in range(len(net.names))]:
                        raise AssertionError(f"{yaml.stem} class order changed during ONNX export")
                    raw = detector(image)
                    filtered = create(dict(options, conf=.25))(image)
                    if not 1 <= len(raw) <= 300 or len(filtered) > len(raw):
                        raise AssertionError(f"{yaml.stem} unexpected candidate count")
                    if any(not np.isfinite(box["points"]).all() or len(box["points"]) != 4 for box in raw):
                        raise AssertionError(f"{yaml.stem} invalid coordinates")
                    print(f"PASS {yaml.stem} · PyTorch → ONNX Runtime · {len(raw)} boxes at conf=0")
        finally:
            os.chdir(previous)


if __name__ == "__main__" and sys.argv[1:] == ["--export-check"]:
    export_check()
elif __name__ == "__main__":
    unittest.main()
