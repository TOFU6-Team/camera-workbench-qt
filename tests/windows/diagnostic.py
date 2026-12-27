"""Verify a Windows startup failure without touching a regular workspace."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def check(camera):
    if os.name != "nt":
        raise RuntimeError("native Windows is required")
    with tempfile.TemporaryDirectory(prefix="TOFU6 diagnostic ") as folder:
        # A regular file cannot contain a session directory, even for an administrator.
        blocked = Path(folder) / "不可用 TEMP"
        blocked.write_bytes(b"marker")
        env = os.environ.copy()
        env.update(TEMP=str(blocked), TMP=str(blocked), QT_QPA_PLATFORM="offscreen")
        run = subprocess.run([camera, "--check-sql"], env=env, cwd=folder,
                             capture_output=True, timeout=30)
        message = run.stderr.decode("utf-8", errors="replace")
        if run.returncode != 1 or "TEMP/TMP" not in message or blocked.name not in message:
            raise RuntimeError(f"missing temporary directory diagnostic (exit {run.returncode}): {message}")
        if list(Path(folder).iterdir()) != [blocked] or blocked.read_bytes() != b"marker":
            raise RuntimeError("unexpected files after failed startup")
        print("PASS invalid Windows TEMP/TMP reported with Unicode path")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("camera", type=Path, help="path to camera.exe")
    check(parser.parse_args().camera.resolve(strict=True))
