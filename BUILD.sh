#!/bin/sh
# Copyright (c) 2026 DIVIDE-Studio

usage() {
    echo "Usage: ./BUILD.sh [-R | Release | -D | Debug | -h | --help]"
    echo "Build the editor and Project Manager without launching. Default: Release."
}

if [ "$#" -gt 1 ]; then
    usage >&2
    exit 2
fi

case "${1-Release}" in
    -[Rr]|[Rr][Ee][Ll][Ee][Aa][Ss][Ee]) configuration=Release; variant=release ;;
    -[Dd]|[Dd][Ee][Bb][Uu][Gg]) configuration=Debug; variant=debug ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
esac

CDPATH='' cd -P -- "$(dirname -- "$0")" || exit 1
case "$(uname -s)" in
    Linux) preset=linux-gcc ;;
    Darwin)
        arch=$(uname -m)
        case "$arch" in
            arm64|x86_64) preset="macos-clang-$arch" ;;
            *) echo "Unsupported macOS architecture: $arch" >&2; exit 1 ;;
        esac
        ;;
    *) echo "BUILD.sh supports Linux and macOS. On Windows use BUILD.bat." >&2; exit 1 ;;
esac

build_failed() {
    echo "Could not build $preset-editor. Check the errors above and the prerequisites in README.md." >&2
    exit "$1"
}

build_dir="Output/Build/$preset-editor"
echo "Building $configuration editor and Project Manager ($preset-editor)..."
if [ ! -f "$build_dir/build-$configuration.ninja" ] ||
   ! grep -q '^DIVIDE_STARTUP_TYPE:.*=IN_EDITOR$' "$build_dir/CMakeCache.txt" 2>/dev/null; then
    cmake --preset "$preset-editor" || build_failed "$?"
fi
cmake --build --preset "$preset-$variant-editor" --target Divide-Project-Manager || build_failed "$?"

output="$build_dir/bin/$configuration"
for executable in Divide-Framework Divide-Project-Manager; do
    if [ ! -f "$output/$executable" ] || [ ! -x "$output/$executable" ]; then
        echo "Error: missing or non-executable $output/$executable." >&2
        exit 1
    fi
done
echo "Built $configuration editor and Project Manager in $output."
