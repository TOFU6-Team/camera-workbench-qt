#!/usr/bin/env bash
# Install only for the current user. Never run the GUI or this installer with sudo.
set -euo pipefail
case "${1:-}" in
    ''|--offline|--deps-only) mode=${1:-} ;;
    *) echo "用法：./install.sh [--offline | --deps-only]" >&2; exit 2 ;;
esac
if [[ $(uname -sm) != 'Linux x86_64' || $EUID == 0 ]]; then
    echo "请在 Ubuntu x86_64 桌面环境使用普通用户运行本脚本，不要加 sudo。" >&2
    exit 1
fi
cd "$(dirname -- "$(readlink -f -- "$0")")"
sha256sum -c --quiet SHA256SUMS

# Runtime libraries only. Newer Ubuntu releases renamed some packages with t64.
if [[ "$mode" != --offline ]]; then
    if [[ ! -r /etc/os-release ]] || ! grep -qx 'ID=ubuntu' /etc/os-release; then
        echo "自动补充依赖仅支持 Ubuntu。依赖已齐全时请用 ./install.sh --offline。" >&2
        exit 1
    fi
    missing=()
    installed() {
        [[ $(dpkg-query -W -f='${db:Status-Status}' "$1" 2>/dev/null) == installed ]]
    }
    for pkg in libqt6widgets6 libqt6network6 libqt6printsupport6 libqt6concurrent6 \
               libqt6sql6-sqlite qt6-qpa-plugins libsdl2-2.0-0 libsecret-1-0 ffmpeg fonts-noto-cjk; do
        if ! installed "$pkg" && ! installed "${pkg}t64"; then
            missing+=("$pkg")
        fi
    done
    if (( ${#missing[@]} )); then
        echo "缺少以下运行依赖：${missing[*]}"
        if [[ ! -t 0 ]] || ! read -r -p "使用 sudo apt-get 更新索引并安装这些依赖吗？[y/N] " answer ||
           [[ ! "$answer" =~ ^([Yy]|[Yy][Ee][Ss])$ ]]; then
            echo "未安装依赖。可在已有运行环境的机器上执行 ./install.sh --offline。" >&2
            exit 1
        fi
        sudo apt-get update
        packages=()
        for pkg in "${missing[@]}"; do
            if apt-cache show "${pkg}t64" >/dev/null 2>&1; then pkg="${pkg}t64"; fi
            packages+=("$pkg")
        done
        sudo apt-get install --no-install-recommends "${packages[@]}"
    fi
fi

./start.sh --version
QT_QPA_PLATFORM=offscreen ./start.sh --check-sql
for tool in ffmpeg ffprobe; do
    if ! command -v "$tool" >/dev/null; then
        echo "未发现 $tool，视频功能需要 FFmpeg。" >&2
    fi
done
if [[ "$mode" == --deps-only ]]; then exit 0; fi

# Versioned directories leave the previous installation intact during updates.
base="$HOME/.local/opt/tofu6"
launcher="$HOME/.local/bin/tofu6"
menu="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
entry="$menu/tofu6.desktop"
if [[ -e "$launcher" || -L "$launcher" ]]; then
    if [[ ! -L "$launcher" || $(readlink "$launcher") != "$base"/*/start.sh ]]; then
        echo "已存在其他启动器，保留原文件：$launcher" >&2
        exit 1
    fi
fi
if [[ -L "$entry" ]] || { [[ -e "$entry" ]] && ! grep -qx 'X-TOFU6-Installer=true' "$entry"; }; then
    echo "已存在其他菜单项，保留原文件：$entry" >&2
    exit 1
fi
mkdir -p -- "$base" "$(dirname "$launcher")" "$menu"
digest=$(sha256sum SHA256SUMS)
target="$base/${digest:0:16}"
if [[ ! -e "$target" ]]; then
    stage=$(mktemp -d "$base/.install-XXXXXXXX")
    trap 'rm -rf -- "$stage"' EXIT
    cp -a bin start.sh install.sh README.txt LICENSE SHA256SUMS "$stage/"
    (cd "$stage" && sha256sum -c --quiet SHA256SUMS)
    mv -T -- "$stage" "$target"
    trap - EXIT
else
    (cd "$target" && sha256sum -c --quiet -) < SHA256SUMS
fi
ln -sfnT -- "$target/start.sh" "$launcher"
# Quote the literal executable path using the two escaping layers of Desktop Entry.
quoted=$(printf '%s' "$launcher" | sed 's/["`$\\]/\\&/g; s/\\/\\\\/g; s/%/%%/g')
temp=$(mktemp "$menu/.tofu6-XXXXXXXX")
trap 'rm -f -- "$temp"' EXIT
cat > "$temp" <<EOF
[Desktop Entry]
Type=Application
Name=TOFU6 离线演练
Exec="$quoted" --simulate
Icon=camera-video
Categories=AudioVideo;Video;
Terminal=false
X-TOFU6-Installer=true
EOF
mv -T -- "$temp" "$entry"
trap - EXIT
echo "安装完成。请在应用菜单打开「TOFU6 离线演练」，或执行 ~/.local/bin/tofu6 --simulate。"
