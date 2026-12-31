#!/usr/bin/env bash
set -euo pipefail

# Resolve the user-local symlink without changing the caller's current directory.
root=$(dirname -- "$(readlink -f -- "$0")")
program=camera
case "${1:-}" in
    camera|AI_Smart_camera|Tofu7_48M_Management) program=$1; shift ;;
esac
if [[ ! -x "$root/bin/$program" ]]; then
    echo "程序缺失或没有执行权限，请重新用 tar -xzf 解压完整的 Linux 运行包。" >&2
    exit 1
fi
exec "$root/bin/$program" "$@"
