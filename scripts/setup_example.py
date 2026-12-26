"""Install the dependency of the offline example into a project virtual environment."""
from pathlib import Path
import os
import subprocess
import sys
import venv


def main():
    root = Path(__file__).resolve().parents[1]
    env = root / ".venv"
    python = env / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
    if not env.exists():
        if sys.version_info < (3, 10):
            raise SystemExit("Create the environment with Python 3.10+ (3.12 recommended).")
        venv.EnvBuilder(with_pip=True).create(env)
    if not (env / "pyvenv.cfg").is_file() or not python.is_file():
        raise SystemExit("Existing .venv is incomplete. Keep your files and check docs/start.md.")
    if subprocess.call([str(python), "-I", "-c",
                        "import importlib.util as u,sys; sys.exit(u.find_spec('numpy') is None)"]):
        subprocess.run([str(python), "-I", "-m", "pip", "install", "--only-binary=:all:", "numpy>=1.23,<3"],
                       check=True)
    subprocess.run([str(python), "-I", "-c", "import numpy; print('NumPy', numpy.__version__)"], check=True)
    subprocess.run([str(python), "-B", str(root / "tests/ai/test_worker.py"),
                    "WorkerTest.test_numpy_detector_and_custom_metadata"], check=True, cwd=root)
    print("Python:", python)
    print("Start.cmd --ai" if os.name == "nt" else "./Start.command --ai")


if __name__ == "__main__":
    main()
