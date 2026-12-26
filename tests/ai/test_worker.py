"""Run with python tests/ai/test_worker.py. No model or network downloads."""
import base64
from hashlib import sha256
from importlib.util import find_spec
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ADAPTERS = Path(__file__).resolve().parents[2] / "adapters"
WORKER = ADAPTERS / "worker.py"
CUSTOM = ADAPTERS / "example_custom.py"
NUMPY = find_spec("numpy") is not None

PLUGIN = """
import os

def load(config):
    print("outside protocol")
    os.write(1, b"native log\\n")
    assert config["version"] == "sample-01"
    def predict(rgb):
        assert rgb.flags.c_contiguous and rgb.dtype.name == "uint8"
        assert rgb.shape == (2, 3, 3)
        if rgb[0, 1].tolist() != [255, 0, 0]:
            return []
        points = [[1, 0], [2, 1], [1, 2], [0, 1]]
        return [dict(class_id=1, label="fallback", score=0.76, points=points),
                dict(class_id=0, label="ignore", score=0.1, points=points)]
    return predict
"""


def frame(red=True):
    pixels = bytearray(2 * 3 * 3)
    pixels[3] = 255 if red else 0
    return dict(v=1, type="frame", id=1 if red else 2, width=3, height=2,
                rgb=base64.b64encode(pixels).decode("ascii"))


class WorkerTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="模型 测试 ")
        self.addCleanup(folder.cleanup)
        root = Path(folder.name).resolve()
        self.plugin = root / "适配器.py"
        self.plugin.write_text(PLUGIN, encoding="utf-8")
        self.model = root / "示例模型.pth"
        self.model.touch()
        self.config = dict(v=1, type="init", backend="custom", model=str(self.model),
                           plugin=str(self.plugin), task="obb", device="cpu", size=640,
                           conf=0.5, iou=0.45, labels=["甲", "自定名称"], version="sample-01")

    def exchange(self, *messages, failed=False):
        wire = b"".join((json.dumps(m) + "\n").encode("utf-8") for m in messages)
        process = subprocess.run([sys.executable, "-B", "-u", "-X", "utf8", str(WORKER)], input=wire,
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=45)
        self.assertEqual(process.returncode, int(failed), (process.stdout[:500], process.stderr[:500]))
        replies = [json.loads(s) for s in process.stdout.splitlines()]
        self.assertTrue(all(item["v"] == 1 for item in replies))
        if failed:
            self.assertEqual(replies[-1]["type"], "error")
            self.assertTrue(replies[-1]["message"])
        return replies

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_numpy_detector_and_custom_metadata(self):
        script = ADAPTERS / "example_numpy.py"
        self.model.write_text(json.dumps(dict(minimum_red=180, margin=80, name="red", version="demo-1")),
                              encoding="utf-8")
        cfg = dict(self.config, plugin=str(script), task="detect", size=299, labels=[],
                   include_model_info=True, plugin_sha256=sha256(script.read_bytes()).hexdigest())
        ready, res, empty = self.exchange(cfg, frame(), frame(False))
        self.assertEqual(ready["model_info"], dict(names=["red"], model_version="demo-1"))
        self.assertEqual(res["detections"], [dict(class_id=0, label="red", score=1,
                                                  points=[[1, 0], [2, 0], [2, 1], [1, 1]])])
        self.assertEqual(empty["detections"], [])
        _, alias = self.exchange(dict(cfg, labels=["红色"]), frame())
        self.assertEqual(alias["detections"][0]["label"], "红色")
        error, = self.exchange(dict(cfg, labels=["a", "b"]), failed=True)
        self.assertIn("数量不符", error["message"])

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_custom_validation_before_execution(self):
        digest = sha256(self.plugin.read_bytes()).hexdigest()
        self.plugin.write_text("raise RuntimeError('should not execute')", encoding="utf-8")
        error, = self.exchange(dict(self.config, plugin_sha256=digest), failed=True)
        self.assertIn("适配脚本已更改", error["message"])
        self.plugin.write_text("x = 1", encoding="utf-8")
        error, = self.exchange(self.config, failed=True)
        self.assertIn("load(config)", error["message"])
        self.plugin.write_text("def load(c):\n    f=lambda x: []\n    f.model_info={'names':'red'}\n    return f",
                               encoding="utf-8")
        error, = self.exchange(self.config, failed=True)
        self.assertIn("model_info", error["message"])

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_invalid_xyxy(self):
        for task, bad in (("obb", "[0,0,2,2]"), ("detect", "[2,2,0,0]"),
                          ("detect", "[1,2]"), ("detect", "[0,0,2,2], points=[]")):
            with self.subTest(task=task, bad=bad):
                self.plugin.write_text(f"def load(c): return lambda x: [dict(class_id=0,score=1,xyxy={bad})]",
                                       encoding="utf-8")
                _, error = self.exchange(dict(self.config, task=task), frame(), failed=True)
                self.assertIn("xyxy", error["message"])

    def test_tensorrt_requires_cuda_and_engine(self):
        engine = self.model.with_suffix(".engine")
        engine.touch()
        for path, device, marker in ((engine, "cpu", "CUDA"), (self.model, "cuda:0", ".engine")):
            cfg = dict(self.config, model=str(path), device=device, backend="tensorrt")
            result = self.exchange(cfg, failed=True)
            self.assertIn(marker, result[-1]["message"])

    def test_invalid_init(self):
        for changes in ({"v": True}, {"backend": "unknown"}, {"model": "missing.pt"},
                        {"conf": float("nan")}, {"iou": True}, {"device": "auto"},
                        {"task": "classify"}, {"labels": ["a\nb"]}, {"labels": ["a" * 101]}):
            with self.subTest(changes=changes):
                replies = self.exchange(dict(self.config, **changes), failed=True)
                self.assertEqual(len(replies), 1)

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_rgb_obb_and_labels(self):
        ready, first, second = self.exchange(self.config, frame(), frame(False), dict(v=1, type="stop"))
        self.assertEqual(ready, dict(v=1, type="ready", task="obb", backend="custom"))
        self.assertEqual((first["type"], first["id"], second["id"]), ("result", 1, 2))
        self.assertGreaterEqual(first["ms"], 0)
        self.assertEqual(first["detections"], [dict(class_id=1, label="自定名称", score=0.76,
                                                 points=[[1, 0], [2, 1], [1, 2], [0, 1]])])
        self.assertEqual(second["detections"], [])

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_invalid_frame(self):
        for change in ({"id": True}, {"width": 4097}, {"height": 0}, {"rgb": "!" * 24},
                       {"rgb": "A" * 23 + "="}, {"width": 4000, "height": 4000}):
            with self.subTest(change=change):
                ready, _ = self.exchange(self.config, dict(frame(), **change), failed=True)
                self.assertEqual(ready["type"], "ready")

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_invalid_predictions(self):
        for bad in ("dict(class_id=-1)", "dict(class_id=1, score=float('nan'))",
                    "dict(class_id=0, score=1, points=[[0,float('inf')]]*4)",
                    "dict(class_id=0, score=1, points=[[0,0]]*3)"):
            with self.subTest(bad=bad):
                self.plugin.write_text(f"def load(c): return lambda image: [{bad}]", encoding="utf-8")
                self.exchange(self.config, frame(), failed=True)

    @unittest.skipUnless(NUMPY, "requires NumPy")
    def test_limit_and_skip_collapsed_boxes(self):
        self.plugin.write_text("""
def load(config):
    invisible = dict(class_id=1, score=1.0, points=[[0, 1]] * 4)
    boxes = [dict(class_id=i, score=0.7, points=[[0, 0], [1, 0], [1, 1], [0, 1]])
             for i in range(320)]
    return lambda image: [invisible] + boxes
""", encoding="utf-8")
        _, error = self.exchange(self.config, frame(), failed=True)
        self.assertIn("超出类别表", error["message"])
        _, result = self.exchange(dict(self.config, labels=[]), frame())
        self.assertEqual([d["class_id"] for d in result["detections"]], list(range(300)))

    @unittest.skipUnless(NUMPY and find_spec("torch"), "requires NumPy and torch")
    def test_real_torch_state_dict(self):
        weights = self.model.with_name("demo.pth")
        subprocess.run([sys.executable, "-B", "-X", "utf8", str(CUSTOM), str(weights)], check=True,
                       stdout=subprocess.PIPE, timeout=45)
        config = dict(self.config, plugin=str(CUSTOM), model=str(weights), task="detect", labels=[])
        _, first, second = self.exchange(config, frame(), frame(False))
        self.assertEqual(first["detections"], [dict(class_id=0, label="红色区域示例", score=1.0,
                                                 points=[[1, 0], [2, 0], [2, 1], [1, 1]])])
        self.assertEqual(second["detections"], [])


if __name__ == "__main__":
    unittest.main()
