#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")"
program=camera
case "${1:-}" in
    AI_Smart_camera|Tofu7_48M_Management|camera) program=$1; shift ;;
esac
if ! command -v cmake >/dev/null; then
    echo "需要 CMake 3.21 及以上，请参阅 README.md。" >&2
    exit 1
fi
if [ "$(uname -s)" = Darwin ] && [ -z "${Qt6_ROOT:-}" ] && [ -z "${CMAKE_PREFIX_PATH:-}" ] && command -v brew >/dev/null; then
    Qt6_ROOT=$(brew --prefix qtbase 2>/dev/null || true)
    export Qt6_ROOT
fi
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release >&2
cmake --build build --config Release --target "$program" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}" >&2
exec "./build/bin/$program" "$@"
