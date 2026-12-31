#!/usr/bin/env bash
# Usage after cmake --build build on Ubuntu x86_64:
# bash scripts/linux/package.sh build dist/TOFU6-Linux-x86_64.tar.gz
set -euo pipefail
if [[ $(uname -sm) != 'Linux x86_64' || $# != 2 ]]; then
    echo "在 Ubuntu x86_64 上运行 bash scripts/linux/package.sh build dist/TOFU6-Linux-x86_64.tar.gz" >&2
    exit 2
fi
src=$(cd "$(dirname "$0")/../.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
pkg="$scratch/TOFU6-Linux"
cmake --install "$1" --config Release --prefix "$pkg"
install -m 755 "$src"/scripts/linux/{start,install}.sh "$pkg/"
install -m 644 "$src/LICENSE" "$pkg/"
cat > "$pkg/README.txt" <<'EOF'
TOFU6 指挥系统 · Ubuntu 22.04 及以上桌面版 · x86_64

在解压后的 TOFU6-Linux 目录打开终端，使用普通账号操作。

  ./install.sh
  ~/.local/bin/tofu6 --simulate

第一条命令先核对文件。缺少 Qt 6、SQLite 插件、FFmpeg、中文字体等依赖时，
脚本会询问是否用 sudo apt-get 安装。只在本人确认后联网，不安装驱动。
程序安装在 ~/.local/opt/tofu6，下次可在应用菜单选择「TOFU6 离线演练」。
更新时先关闭旧版本，再解压新包并重新执行 ./install.sh。

已备齐依赖的电脑可用 ./install.sh --offline 安装，不调用 apt。
也可直接运行下列命令，不复制程序、不创建菜单项。
  ./start.sh --simulate
  ./start.sh --version
  ./start.sh demo --json
  ./start.sh --check-sql
  ./start.sh AI_Smart_camera --simulate
  ./start.sh Tofu7_48M_Management --simulate

只补充运行依赖可用 ./install.sh --deps-only。运行包包含三个编译好的程序和
Python 适配器，Qt 和 FFmpeg 使用 Ubuntu 系统包。自备 Python 环境和模型后
才可启用本地识别。高级视频功能建议使用 FFmpeg 5 或更新版本。
启动时省略 --simulate 会出现模式选择框。离线验收请始终选「离线演练」。

卸载时可删除 ~/.local/bin/tofu6 启动链接、~/.local/opt/tofu6 下的程序版本
和 ~/.local/share/applications/tofu6.desktop（如已设置 XDG_DATA_HOME，
菜单文件在该目录的 applications 下）。个人配置和数据库与程序分开保存。
EOF
(
    cd "$pkg"
    find bin start.sh install.sh README.txt LICENSE -type f -print0 |
        LC_ALL=C sort -z | xargs -0 sha256sum > SHA256SUMS
)
# Test the actual archive in a fresh location with spaces, including reinstall.
tar -C "$scratch" -czf "$scratch/release.tar.gz" TOFU6-Linux
testdir="$scratch/解压 检查"
mkdir -p "$testdir"
tar -C "$testdir" -xzf "$scratch/release.tar.gz"
(
    export HOME="$scratch/test home" QT_QPA_PLATFORM=offscreen
    export XDG_DATA_HOME="$HOME/.local/share" XDG_CONFIG_HOME="$HOME/.config"
    mkdir -p "$HOME"
    cd "$testdir/TOFU6-Linux"
    ./install.sh --offline
    ./install.sh --offline
    for program in camera AI_Smart_camera Tofu7_48M_Management; do
        "$HOME/.local/bin/tofu6" "$program" --version
    done
    "$HOME/.local/bin/tofu6" demo --json | python3 -c 'import json,sys; assert json.load(sys.stdin)["example"] is True'
    test -s "$XDG_DATA_HOME/applications/tofu6.desktop"
)
mkdir -p -- "$(dirname "$2")"
mv -T -- "$scratch/release.tar.gz" "$2"
sha256sum "$2"
