"""Bundle the existing three-class model and licenses from a verified portable Windows directory."""
import hashlib
from pathlib import Path
import sys
import zipfile

here = Path(__file__).resolve().parent
windows = Path(sys.argv[1])
notices = windows / "03_Resources/notices"
assets = windows / "01_Windows/local/flight-eval"
model = assets / "three-1280.onnx"
expected = (notices / "model-sha256.txt").read_text().split()[0]
if hashlib.sha256(model.read_bytes()).hexdigest() != expected:
    raise SystemExit("Unexpected model SHA-256")

guide = """TOFU6 · Linux / macOS 可选的本地识别组件

先用 install.sh 或 Install.command 安装同一发布页上的新版客户端。
将 TOFU6-AI 完整解压到长期保留的可写目录。使用普通用户在这里打开终端。
需要 Python 3.10 至 3.12 和 venv。初次安装会联网下载推理依赖。

    bash setup.sh
    bash start.sh --check-preset
    bash start.sh

第一条创建独立环境并测试样图，第二条检查客户端实际推理，第三条打开离线演练。
以后仅需第三条。进入「系统设置 → 本地识别」，选择「三类模型」并加载。
如果之前指定过 Python 路径，按启动提示选择此目录中 .venv/bin/python。
搬移目录前请先关闭程序，在新位置重新解压并运行 setup.sh。
组件用于本机 CPU 推理。权重与样图来源、许可和适用范围请看 notices 目录。
"""
with zipfile.ZipFile(sys.argv[2], "x", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
    z.writestr("TOFU6-AI/README.txt", guide)
    for path in (here / "setup.sh", here / "start.sh", here.parents[1] / "adapters/requirements-onnx.txt"):
        z.write(path, "TOFU6-AI/" + path.name)
    for asset in (model, assets / "sample.jpg"):
        z.write(asset, "TOFU6-AI/local/flight-eval/" + asset.name)
    for name in ("Models.md", "model-sha256.txt", "sample-LICENSE.txt", "sample.txt", "yolo26n-drone.md"):
        z.write(notices / name, "TOFU6-AI/notices/" + name)
