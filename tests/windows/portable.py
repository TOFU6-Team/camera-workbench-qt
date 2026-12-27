"""Run the unpacked Windows applications with no developer tools on PATH."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def check(root, output):
    program = root / "01_Windows"
    camera = program / "camera.exe"
    output.mkdir(parents=True, exist_ok=False)
    env = os.environ.copy()
    for name in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QT_QPA_FONTDIR", "PYTHONHOME",
                 "PYTHONPATH", "QML2_IMPORT_PATH"):
        env.pop(name, None)
    win = Path(os.environ["SystemRoot"])
    env.update(PATH=os.pathsep.join(map(str, (win / "System32", win))), QT_QPA_PLATFORM="offscreen",
               PYTHONDONTWRITEBYTECODE="1", QT_FORCE_STDERR_LOGGING="1")

    with tempfile.TemporaryDirectory(prefix="TOFU6 portable ") as session:
        env.update(TEMP=session, TMP=session)

        def run(label, *args, exe=camera):
            p = subprocess.run([exe, *args], cwd=session, env=env, capture_output=True, timeout=150)
            (output / (label + ".stdout")).write_bytes(p.stdout)
            (output / (label + ".stderr")).write_bytes(p.stderr)
            require(p.returncode == 0, f"{label} exited 0x{p.returncode & 0xffffffff:08X}")
            require(not list(Path(session).rglob("*.sqlite*")), f"{label} left a temporary database")
            require(b"QTemporaryDir: Unable to remove" not in p.stderr, f"{label} cleanup failed")
            return p

        version = run("camera", "--version").stdout.strip()
        require(version and version.count(b".") == 2, "missing version")
        for name in ("AI_Smart_camera", "Tofu7_48M_Management"):
            require(run(name, "--version", exe=program / (name + ".exe")).stdout.strip() == version,
                    f"inconsistent version for {name}")
        print("PASS three Windows entry points", version.decode("ascii"), flush=True)
        drivers = json.loads(run("sqlite", "--check-sql").stdout)
        require(drivers.get("QSQLITE") is True, "no QSQLITE")
        require(drivers.get("QODBC") is True, "no QODBC")
        require(len(json.loads(run("demo", "demo", "--json").stdout)["replies"]) == 2, "bad demo")
        print("PASS SQLite and ODBC plugins and two replies", flush=True)
        ui = output / "ui"
        result = run("desktop", "--check-ui", str(ui))
        require(b"PASS 15 pages" in result.stderr, "UI check incomplete")
        require(b"Cannot find font directory" not in result.stderr, "missing font directory")
        for page in ("video", "review", "map", "logs", "basic", "device", "tofu", "fleet",
                     "onvif", "events", "local-ai", "nvr", "search", "users", "other"):
            require((ui / (page + ".png")).read_bytes().startswith(b"\x89PNG\r\n\x1a\n"), page)
        print("PASS 15 UI pages and temporary database cleanup", flush=True)
        example = json.loads(run("example", "--check-example").stdout)
        require(example["backend"] == "custom" and example["origin"] == "local", "bad example backend")
        box, = example["detections"]
        require(box["label"] == "red" and box["points"] == [[272, 64], [448, 64], [448, 256], [272, 256]],
                "NumPy sample did not locate just the red rectangle")
        print("PASS portable NumPy example and exact red rectangle", flush=True)
        ai = json.loads(run("preset", "--check-preset").stdout)
        require(ai["backend"] == "onnx" and ai["origin"] == "local" and ai["detections"], "bad preset")
        print("PASS bundled ONNX sample", len(ai["detections"]), flush=True)
        moved = json.loads(run("relocated", "--check-relocated").stdout)
        require(moved["backend"] == "onnx" and moved["detections"], "stale portable Python path")
        print("PASS moved portable runtime with stale settings", flush=True)
        result = run("monitor", "--check-monitor")
        require(b"PASS live preview" in result.stderr, "monitor did not reach inference")
        print("PASS synthetic preview, live ONNX and channel switch", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path, help="root containing 01_Windows and 03_Resources")
    parser.add_argument("output", type=Path, help="new directory for screenshots and logs")
    args = parser.parse_args()
    require(os.name == "nt", "native Windows is required")
    check(args.package.resolve(strict=True), args.output.resolve())
