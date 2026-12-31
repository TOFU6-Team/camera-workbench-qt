#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
case "$(uname -s)" in
    Linux)  app="$HOME/.local/bin/tofu6" ;;
    Darwin) app="$HOME/Applications/TOFU6.app/Contents/MacOS/camera" ;;
    *) echo "此启动脚本适用于 Linux 和 macOS。" >&2; exit 1 ;;
esac
[[ -x "$app" ]] || { echo "请先安装桌面运行包，未找到 $app。" >&2; exit 1; }
if [[ ! -x .venv/bin/python3 || ! -s local/flight-eval/three-1280.onnx || ! -s local/flight-eval/sample.jpg ]]; then
    echo "请完整解压 AI 包，先运行 bash setup.sh。" >&2
    exit 1
fi
unset PYTHONHOME PYTHONPATH
export VIRTUAL_ENV="$PWD/.venv"
export PATH="$VIRTUAL_ENV/bin:$PATH"
if [[ ${1:-} == --check-preset ]]; then
    export QT_QPA_PLATFORM=offscreen
    exec "$app" --check-preset
fi
echo "请在「系统设置 → 本地识别」点击「三类模型」，确认图片后点击「加载并运行」。"
echo "若界面保留了旧的 Python 路径，请手动选择 $VIRTUAL_ENV/bin/python。"
exec "$app" --simulate
