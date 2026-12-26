#!/bin/sh
# Source launcher. Ask before installing packages, and never run the GUI as root.
set -eu
cd "$(dirname "$0")"
confirm() {
    if [ "${TOFU_NO_INSTALL:-0}" = 1 ] || [ ! -t 0 ]; then return 1; fi
    printf '%s [y/N] ' "$1"
    read -r answer || return 1
    case "$answer" in y|Y|yes|YES) return 0;; *) return 1;; esac
}
# Preserve the application's stdout for --version and JSON commands.
# Route setup advice and package manager output to the terminal's stderr.
case "$(uname -s)" in
    Darwin)
        PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
        export PATH
        if ! xcrun --find clang++ >/dev/null 2>&1; then
            echo "缺少 Apple 命令行开发工具。安装结束后请重新打开 Start.command。"
            if confirm "现在打开 Apple 安装窗口吗？"; then xcode-select --install; fi
            exit 1
        fi
        missing=""
        if ! command -v cmake >/dev/null; then missing="cmake"; fi
        if [ -z "${Qt6_ROOT:-}${CMAKE_PREFIX_PATH:-}" ] && ! command -v qtpaths6 >/dev/null &&
            ! { command -v brew >/dev/null && [ -d "$(brew --prefix qtbase)/lib/cmake/Qt6" ]; }; then
            missing="$missing qtbase"
        fi
        if ! command -v ffmpeg >/dev/null || ! command -v ffprobe >/dev/null; then
            missing="$missing ffmpeg"
        fi
        if [ -n "$missing" ]; then
            echo "建议安装 $missing。视频需要 FFmpeg，纯图片调试可以跳过它。"
            if ! command -v brew >/dev/null; then
                echo "可先安装 Homebrew (https://brew.sh) 或按 docs/start.md 设置已有 Qt。"
            elif confirm "使用本机 Homebrew 安装上述依赖吗？"; then
                # Only package names hardcoded above are expanded here.
                brew install $missing
            fi
        fi
        ;;
    Linux)
        if [ -f /etc/os-release ] && grep -q '^ID=ubuntu$' /etc/os-release; then
            missing=""
            for pkg in build-essential cmake qt6-base-dev libqt6sql6-sqlite qt6-qpa-plugins libgl-dev libxkbcommon-dev ffmpeg fonts-noto-cjk; do
                case "$pkg" in qt6-*|libqt6*)
                    if [ -n "${Qt6_ROOT:-}${CMAKE_PREFIX_PATH:-}" ]; then continue; fi ;;
                esac
                if ! dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null | grep -q 'ok installed'; then missing="$missing $pkg"; fi
            done
            if [ -n "$missing" ]; then
                echo "建议安装 $missing"
                if confirm "运行 sudo apt-get update 并安装上述依赖吗？"; then
                    sudo apt-get update
                    sudo apt-get install $missing
                fi
            fi
        fi
        ;;
esac >&2
exec ./run.sh "$@"
