#!/usr/bin/env bash
# Installs cargo-about 0.9.3 (the official x86_64 Linux musl binary) into <bindir>.
# The archive is checked against a SHA-256 pinned here before it is extracted.
# Usage: bash install-cargo-about.sh <bindir>
set -euo pipefail

if [ "$#" -ne 1 ]; then
    echo "Usage: $0 <bindir>" >&2
    exit 2
fi
bindir=$1

version=0.9.3
name="cargo-about-$version-x86_64-unknown-linux-musl"
url="https://github.com/EmbarkStudios/cargo-about/releases/download/$version/$name.tar.gz"
sha256=3ad1e94ea1e63d69d1961f4fb15ccbbe9575d906111f96d2cb4dce6df48f71b4

for tool in curl sha256sum tar; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "$tool was not found in PATH." >&2
        exit 1
    fi
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

echo "Downloading $name.tar.gz"
curl -fL --retry 3 -o "$tmp/$name.tar.gz" "$url"
echo "$sha256  $name.tar.gz" > "$tmp/$name.sha256"

# Nothing is extracted before the archive has been verified.
(cd "$tmp" && sha256sum -c "$name.sha256")

mkdir "$tmp/extract"
tar -xzf "$tmp/$name.tar.gz" -C "$tmp/extract"
binary=$(find "$tmp/extract" -type f -name cargo-about | head -n 1)
if [ -z "$binary" ]; then
    echo "cargo-about was not found in the archive." >&2
    exit 1
fi
mkdir -p "$bindir"
install -m 755 "$binary" "$bindir/cargo-about"

if [ ! -x "$bindir/cargo-about" ]; then
    echo "Expected file missing after extraction: $bindir/cargo-about" >&2
    exit 1
fi
echo "cargo-about $version installed in $bindir"
