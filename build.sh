#!/bin/sh
# Builds the native app: remux-toolkit (the window, Qt 6), rtk (command line),
# rtk-gpu (the GPU worker, when torch is installed) and every library they use
# from libs/, with our own ffmpeg and ffprobe. Qt 6 is the host's; torch is a
# shared install outside the repo (mk/torch.mk).
#
#   ./build.sh            debug build    -> dist/debug/
#   ./build.sh release    release build  -> dist/release/
#   ./build.sh test [pytest arguments]
#                         debug build, then every test (tests/); e.g.
#                         ./build.sh test -k settings
#   ./build.sh torch      download and unpack the pinned torch into TORCH_DIR
#   ./build.sh format     clang-format over src/ and tests/unit/
#   ./build.sh lint       clang-tidy over src/
#   ./build.sh clean      removes build/ and dist/
#
# Only the finished programs land in dist/<mode>/; everything else stays in
# build/<mode>/. Running it again rebuilds only what changed.
set -e
cd "$(dirname "$0")"

mode=${1:-debug}
case $mode in
    debug|release|clean|torch|format|lint) ;;
    test) shift ;;
    *) echo "usage: $0 [debug|release|test [pytest arguments]|torch|format|lint|clean]" >&2; exit 2 ;;
esac

need() {
    missing=
    for tool in "$@"; do
        command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
    done
    if [ -n "$missing" ]; then
        echo "build.sh: missing tools:$missing" >&2
        exit 1
    fi
}

case $mode in
    clean) exec make clean ;;
    torch) need curl unzip sha256sum; exec make MODE=release torch ;;
    format) need clang-format; exec make MODE=debug format ;;
    lint) need clang-tidy; exec make MODE=debug lint ;;
esac

tools="cc c++ make nasm pkg-config cmake"
[ "$mode" = test ] && tools="$tools python3"
# shellcheck disable=SC2086
need $tools
# the window links the host's Qt 6 (every other library is built from libs/)
if ! pkg-config --exists Qt6Widgets 2>/dev/null; then
    echo "build.sh: missing the Qt 6 Widgets development files, which the window (remux-toolkit) is built" >&2
    echo "          with (Debian / Ubuntu: qt6-base-dev; Fedora: qt6-qtbase-devel; Arch: qt6-base)" >&2
    exit 1
fi

[ "$mode" = test ] && exec make test PYTEST_ARGS="$*"
exec make "$mode"
