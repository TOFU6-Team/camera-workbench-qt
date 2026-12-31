#!/bin/bash
# Installed as Start.command and Install.command inside the release ZIP.
set -euo pipefail
cd "$(dirname "$0")"
app="$PWD/TOFU6.app"
if [[ $(uname -s) != Darwin || $(uname -m) != arm64 || $EUID == 0 ]]; then
    echo '请在 Apple 芯片的 Mac 上用普通用户运行，无需 sudo。' >&2
    exit 1
fi
if [[ ! -x "$app/Contents/MacOS/camera" || -L "$app" ]]; then
    echo '找不到 TOFU6.app，请完整解压下载的 ZIP，保留目录结构。' >&2
    exit 1
fi
/usr/bin/codesign --verify --deep --strict "$app"
case "${0##*/}" in
    Install.command)
        dest="$HOME/Applications/TOFU6.app"
        if [[ -e "$dest" || -L "$dest" ]]; then
            echo "已保留 $dest，请先退出旧版并将其改名备份，再安装。" >&2
            exit 1
        fi
        mkdir -p "$HOME/Applications"
        /usr/bin/ditto "$app" "$dest"
        /usr/bin/codesign --verify --deep --strict "$dest"
        app="$dest"
        echo "已安装到 $app"
        ;;
    Start.command) ;;
    *) echo '请使用原始名称 Start.command 或 Install.command 启动。' >&2; exit 1 ;;
esac
exec /usr/bin/open -n "$app" --args --simulate
