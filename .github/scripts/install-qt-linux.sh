#!/usr/bin/env bash
# Installs the Qt 6.12.1 gcc_64 modules this project needs (qtbase, qtsvg,
# ICU, qthttpserver, qtwebsockets) from download.qt.io into <root>/6.12.1/gcc_64.
# Every archive is checked against a SHA-256 pinned here before any is extracted.
# Usage: bash install-qt-linux.sh <root>
set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "Usage: $0 <root>" >&2
    exit 2
fi
root=$1

base_url='https://download.qt.io/online/qtsdkrepository/linux_x64/desktop/qt6_6121/qt6_6121/'
prefix='6.12.1-0-202611180427'
archives=(
    "${prefix}qtbase-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z"
    "${prefix}qtsvg-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z"
    "${prefix}icu-linux-Rhel8.6-x86_64.7z"
    "${prefix}qthttpserver-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z"
    "${prefix}qtwebsockets-Linux-RHEL_9_6-GCC-Linux-RHEL_9_6-X86_64.7z"
)
# The folder of each one in the repository.
dirs=(
    qt.qt6.6121.linux_gcc_64
    qt.qt6.6121.linux_gcc_64
    qt.qt6.6121.linux_gcc_64
    qt.qt6.6121.addons.qthttpserver.linux_gcc_64
    qt.qt6.6121.addons.qtwebsockets.linux_gcc_64
)
hashes=(
    4d788ab11c38af56f0d6fead23cf6e133e5fb9c8c31ffe41bfc1df2a21c1dc39
    7f1be015cf4adb403e671410931605da3ec4d446cd18407fdac16199dab2e75e
    5e2f2e0016e4c3264a2eb38073e65f4a39b7aea8d48424e205551b3ac44c5937
    4537642ea8ed90634f7e8ad3ab2b38daf987a34cad682d18032ffe7705dded2b
    9952c01342416ceec7ac7167c80a454e95c7a837fa255ccc96190a90ff5fbf97
)
# The ICU libraries go in lib/, the others extract into the Qt prefix.
subdirs=("" "" "lib" "" "")

target="$root/6.12.1/gcc_64"
if [ -e "$target" ]; then
    echo "'$target' already exists; refusing to overwrite it." >&2
    exit 1
fi
for tool in 7z curl sha256sum; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "$tool was not found in PATH." >&2
        exit 1
    fi
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

for i in "${!archives[@]}"; do
    echo "Downloading ${archives[$i]}"
    curl -fL --retry 3 -o "$tmp/${archives[$i]}" "$base_url${dirs[$i]}/${archives[$i]}"
    echo "${hashes[$i]}  ${archives[$i]}" > "$tmp/$i.sha256"
done

# Nothing is extracted before all the archives have been verified.
for i in "${!archives[@]}"; do
    (cd "$tmp" && sha256sum -c "$i.sha256")
done

mkdir -p "$target"
for i in "${!archives[@]}"; do
    echo "Extracting ${archives[$i]}"
    7z x -y "-o$target/${subdirs[$i]}" "$tmp/${archives[$i]}" >/dev/null
done

for rel in lib/cmake/Qt6/Qt6Config.cmake lib/cmake/Qt6HttpServer/Qt6HttpServerConfig.cmake lib/libQt6Core.so.6 plugins/platforms/libqoffscreen.so; do
    if [ ! -e "$target/$rel" ]; then
        echo "Expected file missing after extraction: $rel" >&2
        exit 1
    fi
    echo "Found: $rel"
done
echo "Qt 6.12.1 installed in $target"
