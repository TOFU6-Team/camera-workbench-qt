#!/bin/bash
# Run from a macOS arm64 checkout after building the Release camera target.
set -euo pipefail
cd "$(dirname "$0")/../.."
build=${1:-build}
output=${2:-dist/TOFU6-macOS-arm64.zip}
if [[ $(uname -s) != Darwin || $(uname -m) != arm64 ]]; then
    echo '请在 Apple 芯片的 Mac 上打包。' >&2
    exit 1
fi
if [[ ! -x "$build/bin/camera" || -e "$output" || -L "$output" ]]; then
    echo '请先构建 camera，并选择一个尚不存在的 ZIP 路径。' >&2
    exit 1
fi
/usr/bin/lipo "$build/bin/camera" -verify_arch arm64
mkdir -p "$(dirname "$output")"
stage=$(mktemp -d "$(dirname "$output")/.tofu-mac.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
stage=$(cd "$stage" && pwd -P)
mkdir "$stage/tools"
export PATH="$stage/tools:${Qt6_ROOT:-$(brew --prefix qtbase)}/bin:$PATH"
for tool in qtpaths macdeployqt; do
    if ! command -v "$tool" >/dev/null; then
        ln -s "$(command -v "${tool}6")" "$stage/tools/$tool"
    fi
    command -v "$tool"
done

name=TOFU6-macOS-arm64
folder="$stage/$name"
mkdir "$folder"
python3 scripts/macos_app.py --build "$build" --output "$folder/TOFU6.app"
for action in Install Start; do
    install -m 755 scripts/mac/launcher.sh "$folder/$action.command"
done
cat > "$folder/README.txt" <<'GUIDE'
TOFU6 指挥系统 · Apple 芯片版

在访达中解压整个 ZIP。此包使用本地临时签名，未经过 Apple 公证。
请从团队私有仓库下载，核对发布页附带的 SHA-256。若系统阻止打开，
请联系管理员核实来源和本机的安全策略。不要关闭系统安全保护。

直接试用    双击 Start.command 启动离线演练。只用虚拟设备。
安装后试用  双击 Install.command，复制到个人“应用程序”目录并启动离线演练。
以后使用    打开 ~/Applications/TOFU6.app，在模式选择页选择“离线演练”。
更新        先退出旧版，把旧的 TOFU6.app 改名备份，再运行 Install.command。
卸载        退出后将安装的 TOFU6.app 移到废纸篓。历史数据和设置会保留。

也可在解压出的 TOFU6-macOS-arm64 目录打开终端，选择一条命令执行

    ./Start.command
    ./Install.command
    ./TOFU6.app/Contents/MacOS/camera --version

本包包含 Qt、SQLite、FFmpeg 和 FFprobe，无需安装 Homebrew 或设备驱动。
本地 AI 推理需要另配 Python 依赖和模型。未附加区域地图或检测权重。
常规工作台可能按已保存的配置接入设备，仅在具备授权时使用。
GUIDE
# ditto preserves executable bits and Qt framework symlinks. Exclude build-host metadata.
/usr/bin/ditto -c -k --norsrc --keepParent "$folder" "$stage/release.zip"
verify="$stage/解压验证 test"
/usr/bin/ditto -x -k "$stage/release.zip" "$verify"
unpacked="$verify/$name"
for action in Install Start; do
    test -x "$unpacked/$action.command"
    /bin/bash -n "$unpacked/$action.command"
done
app="$unpacked/TOFU6.app"
/usr/bin/codesign --verify --deep --strict "$app"
test -f "$app/Contents/PlugIns/platforms/libqcocoa.dylib"
bin="$app/Contents/MacOS"
(
    cd "$verify"
    export PATH=/usr/bin:/bin:/usr/sbin:/sbin QT_QPA_PLATFORM=offscreen
    "$bin/camera" --version
    "$bin/camera" --check-sql
    "$bin/ffmpeg" -version
    "$bin/ffprobe" -version
)
mv "$stage/release.zip" "$output"
shasum -a 256 "$output"
