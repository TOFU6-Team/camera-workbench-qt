"""Test the actual composed graph using predictable local ONNX heads, without weights or network."""
from io import BytesIO
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
from onnx import TensorProto, helper as h, numpy_helper

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "adapters"), str(ROOT / "scripts")]
import compose_three as three
from onnx_backend import create


def head(_, name, fetch):
    assert not fetch
    common = name == "YOLO11s"
    size = 640 if common else 1280
    data = np.zeros((1, 84 if common else 8, 8400 if common else 33600), dtype=np.float32)
    if common:
        # Person, bird, airplane, bird, unrelated class with a runner-up person.
        for i, (cls, score) in enumerate([(0, .91), (14, .95), (4, .93), (14, .43), (1, .96)]):
            data[0, :4, i] = [50 + i * 100, 100, 20, 30]
            data[0, 4 + cls, i] = score
        data[0, 4, 4] = .8
    else:
        # First three conflict with stronger rivals, fourth wins, fifth below floor,
        # sixth is not the winning class, final has equal-to-floor score.
        for i, score in enumerate([.7, .71, .77, .83, .49, .61, .50]):
            data[0, :4, i] = [100 + i * 200, 200 if i < 6 else 500, 40, 60]
            data[0, 4, i] = score
        data[0, 5, 5] = .85
        data[0, 0, 6] = 700
    graph = h.make_graph(
        [h.make_node("Constant", [], ["out"], value=numpy_helper.from_array(data))],
        "test", [h.make_tensor_value_info("im", TensorProto.FLOAT, [1, 3, size, size])],
        [h.make_tensor_value_info("out", TensorProto.FLOAT, data.shape)])
    return h.make_model(graph, opset_imports=[h.make_opsetid("", 19)], ir_version=9)


class ThreeClasses(unittest.TestCase):
    @patch.object(three, "checked_model", head)
    def test_combination(self):
        with tempfile.TemporaryDirectory() as tmp:
            for plain in (True, False):
                path = Path(tmp) / "trial.onnx"
                path.write_bytes(three.assemble(path.parent, plain=plain).SerializeToString())
                predict = create(dict(model=str(path), task="detect", labels=[], device="cpu",
                                      size=1280, iou=.45, conf=.25))
                boxes = predict(np.zeros((1280, 1280, 3), dtype=np.uint8))
                actual = sorted((d["label"], *d["points"][0]) for d in boxes)
                expected = [("人", 80, 170), ("鸟", 280, 170), ("无人机", 680, 170), ("无人机", 680, 470)]
                if plain:
                    expected += [("鸟", 680, 170)] + [("无人机", x, 170) for x in (80, 280, 480)]
                self.assertEqual(actual, sorted(expected))

    def test_download(self):
        data = b"o" * (3 * 1024 * 1024) + b"nnx"

        def reply(request, timeout):
            start, end = (int(v) for v in request.get_header("Range")[6:].split("-"))
            result = BytesIO(data[start:end+1])
            result.status = 206
            result.headers = {"Content-Range": f"bytes {start}-{end}/{len(data)}"}
            return result

        url = "https://example.invalid/model"
        with patch.object(three.urllib.request, "urlopen", side_effect=reply) as fake:
            self.assertEqual(three.download(url, len(data)), data)
            self.assertEqual(fake.call_count, 2)
        full = BytesIO(data)
        full.status = 200
        with patch.object(three.urllib.request, "urlopen", side_effect=[TimeoutError(), full]):
            self.assertEqual(three.download(url, len(data)), data)

    def test_local_integrity(self):
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "YOLO11s.onnx").write_bytes(b"wrong model")
            with self.assertRaisesRegex(ValueError, "mismatched"):
                three.checked_model(Path(tmp), "YOLO11s", True)
            with self.assertRaises(ValueError):
                three.assemble(Path(tmp), float("nan"))


if __name__ == "__main__":
    unittest.main()
