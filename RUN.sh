#!/bin/sh
# Copyright (c) 2026 DIVIDE-Studio

usage() {
    echo "Usage: ./RUN.sh [-R | Release | -D | Debug | -h | --help]"
    echo "Prefer Release, falling back to Debug. Use -D to require Debug."
}

if [ "$#" -gt 1 ]; then
    usage >&2
    exit 2
fi

case "${1-Release}" in
    -[Rr]|[Rr][Ee][Ll][Ee][Aa][Ss][Ee]) configuration=Release ;;
    -[Dd]|[Dd][Ee][Bb][Uu][Gg]) configuration=Debug ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
esac

CDPATH='' cd -P -- "$(dirname -- "$0")" || exit 1
case "$(uname -s)" in
    Linux)
        set -- linux-gcc linux-clang
        ;;
    Darwin)
        arch=$(uname -m)
        case "$arch" in
            arm64|x86_64) set -- "macos-clang-$arch" ;;
            *) echo "Unsupported macOS architecture: $arch" >&2; exit 1 ;;
        esac
        ;;
    *) echo "RUN.sh supports Linux and macOS. On Windows use RUN.bat." >&2; exit 1 ;;
esac

launch_if_ready() {
    directory="Output/Build/$1-editor/bin/$2"
    manager="$directory/Divide-Project-Manager"
    engine="$directory/Divide-Framework"
    if [ -f "$manager" ] && [ -x "$manager" ] && [ -f "$engine" ] && [ -x "$engine" ]; then
        if [ "$configuration" != "$2" ]; then
            echo "No complete Release build found. Using Debug."
        fi
        echo "Launching $2 Project Manager ($1-editor)..."
        exec "$manager"
    fi
}

# Prefer a complete Release pair from either compiler over a Debug pair.
for preset in "$@"; do
    launch_if_ready "$preset" "$configuration"
done
if [ "$configuration" = Release ]; then
    for preset in "$@"; do
        launch_if_ready "$preset" Debug
    done
fi

sh ./BUILD.sh "$configuration" || exit "$?"
launch_if_ready "$1" "$configuration"
echo "Build finished but $directory lacks an executable Project Manager or engine." >&2
exit 1
