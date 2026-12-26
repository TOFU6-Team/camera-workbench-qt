"""Create a local macOS app with Qt and FFmpeg, optionally with the project's ONNX preset."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import sysconfig
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run(*args):
    subprocess.run(args, check=True)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def copy(source, target):
    target.parent.mkdir(exist_ok=True, parents=True)
    shutil.copy2(source, target)
    target.chmod(target.stat().st_mode | 0o200)


def deploy(app, build):
    contents = app / "Contents"
    binary = contents / "MacOS"
    resources = contents / "Resources"
    resources.mkdir(parents=True)
    version = output(build / "camera", "--version")
    for name in ("camera", "ffmpeg", "ffprobe"):
        source = build / name if name == "camera" else shutil.which(name)
        if not source:
            raise SystemExit(f"Missing {name}")
        copy(source, binary / name)
    for name in ("worker.py", "torch_backend.py", "onnx_backend.py", "example_custom.py", "example_numpy.py"):
        copy(build / "adapters" / name, resources / "adapters" / name)
    (binary / "adapters").symlink_to("../Resources/adapters", target_is_directory=True)
    plist = dict(CFBundleIdentifier="com.cameraworkbench.CameraWorkbenchQt",
                 CFBundleExecutable="camera", CFBundlePackageType="APPL", CFBundleName="TOFU6指挥系统",
                 CFBundleDisplayName="TOFU6指挥系统", CFBundleShortVersionString=version, CFBundleVersion=version,
                 CFBundleIconFile="Camera.icns", CFBundleDevelopmentRegion="zh_CN",
                 NSHighResolutionCapable=True,
                 NSLocalNetworkUsageDescription="按你的操作发现局域网中的 ONVIF 设备，连接指定相机并读取状态、图像和视频流。")
    (contents / "Info.plist").write_bytes(plistlib.dumps(plist))
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        run(build / "camera", "--check-ui", root)
        icons = root / "Camera.iconset"
        icons.mkdir()
        for size in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                pixels = str(size * scale)
                suffix = "@2x" if scale == 2 else ""
                run("sips", "-z", pixels, pixels, root / "brand.png",
                    "--out", icons / f"icon_{size}x{size}{suffix}.png")
        run("iconutil", "-c", "icns", icons, "-o", resources / "Camera.icns")
    # Include the actual platform plugin used by all offline checks.
    plugins = Path(output("qtpaths", "--query", "QT_INSTALL_PLUGINS"))
    offscreen = contents / "PlugIns/platforms/libqoffscreen.dylib"
    copy(plugins / "platforms" / offscreen.name, offscreen)
    run("macdeployqt", app, "-no-codesign", "-verbose=1",
        f"-executable={binary / 'ffmpeg'}", f"-executable={binary / 'ffprobe'}",
        f"-executable={offscreen}")
    # SDL2-compat loads SDL3 dynamically. macdeployqt cannot find that dependency via otool.
    for line in output("otool", "-L", build / "camera").splitlines()[1:]:
        library = Path(line.strip().split(" (compatibility", 1)[0])
        if not library.name.startswith("libSDL2") or not library.is_file():
            continue
        license_file = library.resolve().parents[1] / "LICENSE.txt"
        if license_file.is_file():
            copy(license_file, resources / "Notices/SDL2-LICENSE.txt")
        if b"@loader_path/libSDL3.dylib" not in library.read_bytes():
            continue
        candidates = [library.parent / "libSDL3.dylib", library.parents[2] / "sdl3/lib/libSDL3.dylib",
                      Path(output("qtpaths", "--query", "QT_INSTALL_PREFIX")).parent / "sdl3/lib/libSDL3.dylib"]
        sdl3 = next((p.resolve() for p in candidates if p.is_file()), None)
        if not sdl3:
            raise SystemExit("SDL2-compat requires the SDL3 runtime")
        target = contents / "Frameworks/libSDL3.dylib"
        copy(sdl3, target)
        run("install_name_tool", "-id", "@loader_path/libSDL3.dylib", target)
        notice = sdl3.parents[1] / "LICENSE.txt"
        if notice.exists():
            copy(notice, resources / "Notices/SDL3-LICENSE.txt")
        break
    (resources / "qt.conf").write_text("[Paths]\nPlugins = PlugIns\n", encoding="utf8")
    copy(ROOT / "LICENSE", resources / "Notices/Workbench-LICENSE")
    copy(ROOT / "docs/map.md", resources / "Notices/Map.md")
    if (build / "earth.mbtiles").is_file():
        copy(build / "earth.mbtiles",resources / "earth.mbtiles")
    copy(ROOT / "docs/three-classes.md", resources / "Notices/Models.md")


def include_preset(resources):
    # This requires a standalone, relocatable Python build. No developer home or venv symlinks.
    runtime = resources / "runtime"
    python = runtime / "bin/python3"
    copy(Path(sys.executable).resolve(), python)
    lib = runtime / "lib" / f"python{sys.version_info.major}.{sys.version_info.minor}"
    ignore = shutil.ignore_patterns("__pycache__", "*.pyc", "site-packages", "tests", "test", "idlelib",
                                   "tkinter", "turtledemo", "ensurepip")
    shutil.copytree(sysconfig.get_path("stdlib"), lib, ignore=ignore)
    site = Path(sysconfig.get_path("purelib"))
    dest = lib / "site-packages"
    for package in ("numpy", "cv2", "onnxruntime", "flatbuffers", "google", "packaging"):
        shutil.copytree(site / package, dest / package, ignore=ignore)
    for package in ("numpy", "opencv_python", "onnxruntime", "flatbuffers", "protobuf", "packaging"):
        for meta in site.glob(f"{package}-*.dist-info"):
            shutil.copytree(meta, dest / meta.name)
    data = ROOT / "local/flight-eval"
    model = data / "three-1280.onnx"
    # Verify the locally selected model and keep its fingerprint with the build.
    for filename in ("three-1280.onnx", "sample.jpg"):
        copy(data / filename, resources / "flight-eval" / filename)
    notices = resources / "Notices"
    (notices / "model-sha256.txt").write_text(hashlib.sha256(model.read_bytes()).hexdigest() + "\n")
    copy(ROOT / "local/air-audit/ser_LICENSE", notices / "sample-LICENSE.txt")
    (notices / "sample.txt").write_text(
        "Sample 130740.jpg, unmodified. Seraphim Drone Detection Dataset, CC BY 4.0.\n"
        "https://huggingface.co/datasets/lgrzybowski/seraphim-drone-detection-dataset\n")
    run(python, "-I", "-B", "-c", "import numpy, cv2, onnxruntime, sys; print(sys.prefix)")


def fix_paths(app):
    # Some Homebrew libraries use @rpath for a sibling but search ../lib instead.
    frameworks = app / "Contents/Frameworks"
    for path in frameworks.glob("*.dylib"):
        if path.is_symlink():
            continue
        edits = []
        for entry in output("otool", "-L", path).splitlines()[1:]:
            old = entry.strip().split(" (compatibility", 1)[0]
            if not old.startswith("@rpath/"):
                continue
            name = Path(old).name
            if name != path.name and (frameworks / name).is_file():
                edits += ["-change", old, "@loader_path/" + name]
        if edits:
            path.chmod(path.stat().st_mode | 0o200)
            run("install_name_tool", *edits, path)


def sign(app):
    # Sign modified libraries before their enclosing frameworks and executable.
    contents = app / "Contents"
    frameworks = contents / "Frameworks"
    code = list(frameworks.glob("*.dylib")) + list((contents / "PlugIns").rglob("*.dylib"))
    code += [contents / "MacOS" / name for name in ("ffmpeg", "ffprobe")]
    for path in code + list(frameworks.glob("*.framework")):
        if not path.is_symlink():
            run("codesign", "--force", "--sign", "-", "--timestamp=none", path)
    run("codesign", "--force", "--sign", "-", "--timestamp=none", app)
    run("codesign", "--verify", "--deep", "--strict", app)


def check(app, preset):
    binary = app / "Contents/MacOS"
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(PATH="/usr/bin:/bin:/usr/sbin:/sbin", HOME=tmp, CFFIXED_USER_HOME=tmp, TMPDIR=tmp,
                   QT_QPA_PLATFORM="offscreen", LANG="en_US.UTF-8")
        for cmd in (["ffmpeg", "-version"], ["ffprobe", "-version"], ["camera", "--self-test-device"],
                    ["camera", "--check-ui", tmp], ["camera", "--check-tofu", tmp + "/images"]):
            subprocess.run([binary / cmd[0], *cmd[1:]], cwd=tmp, env=env, check=True, timeout=90)
        if preset:
            result = json.loads(subprocess.check_output([binary / "camera", "--check-preset"],
                                                        cwd=tmp, env=env, timeout=60))
            if not any(x["label"] == "无人机" and x["score"] > .5 for x in result["detections"]):
                raise RuntimeError("The preset did not recognize the sample")
            subprocess.run([binary / "camera", "--check-monitor"], cwd=tmp, env=env, check=True, timeout=70)
            print("PASS packaged detector", result["model"], result["detections"][0]["score"])


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build", type=Path, default=ROOT / "build")
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--preset", action="store_true", help="include local ONNX preset and standalone Python")
    ap.add_argument("--alarm-wav", type=Path, help="include your local PCM alarm sound as sound/arming.wav")
    ap.add_argument("--sql-plugins", type=Path, help="directory of matching Qt MySQL, PostgreSQL and ODBC drivers")
    ap.add_argument("--sql-root", type=Path, action="append", default=[], help="additional Homebrew package root")
    args = ap.parse_args()
    target = args.output.absolute()
    if sys.platform != "darwin" or target.suffix != ".app" or target.exists() or target.is_symlink():
        ap.error("Use macOS and specify a new .app location")
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as temp:
        app = Path(temp) / "Camera.app"
        deploy(app, args.build.absolute() / "bin")
        if args.alarm_wav:
            import wave
            if args.alarm_wav.stat().st_size > 4*1024*1024:
                ap.error("Alert WAV must fit in 4 MiB")
            with wave.open(str(args.alarm_wav), "rb") as source:
                if (source.getsampwidth() not in (1, 2) or source.getnchannels() not in (1, 2) or
                    not 8000 <= source.getframerate() <= 96000 or
                    not 0 < source.getnframes() <= source.getframerate() * 10):
                    ap.error("Use mono or stereo PCM WAV, 8/16 bit, 8–96 kHz, at most 10 seconds")
            copy(args.alarm_wav, app / "Contents/Resources/sound/arming.wav")
        if args.preset:
            include_preset(app / "Contents/Resources")
        if args.sql_plugins:
            import macos_sql
            macos_sql.bundle(app / "Contents", args.sql_plugins, args.sql_root)
        fix_paths(app)
        sign(app)
        check(app, args.preset)
        if args.sql_plugins:
            result = json.loads(subprocess.check_output([app / "Contents/MacOS/camera", "--check-sql"],
                                                        env=dict(PATH="/usr/bin:/bin", QT_QPA_PLATFORM="offscreen"),
                                                        timeout=20))
            if not all(result.get(k) for k in ("QSQLITE", "QPSQL", "QODBC", "QMYSQL")):
                raise RuntimeError(f"SQL driver unavailable: {result}")
        app.rename(target)
    print(target)
