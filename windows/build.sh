#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(bash windows/version.sh)
display=$(bash scripts/version.sh)
export CHARLESS_VERSION=$display
out="$PWD/dist"
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Build the Windows console assembler from a pinned, verified source archive.
rev=225ce90e81e69877ab42505f7713e3d3fd531d42
hash=0a3c2f1fc79f011341a11ec276e843d15050f3f86983d4ce7a7538991c629da8
curl -fsSL --retry 3 "https://codeload.github.com/tgrysztar/fasm/zip/$rev" -o "$tmp/source.zip"
echo "$hash  $tmp/source.zip" | sha256sum --check
unzip -q "$tmp/source.zip" -d "$tmp"
cp "$tmp/fasm-$rev/LICENSE.TXT" "$out/FASM-LICENSE.txt"
(
    cd "$tmp/fasm-$rev/SOURCE"
    # The upstream Windows sources use case-insensitive include names.
    for file in *.INC WIN32/*.INC; do
        name=$(basename "$file")
        ln -s "$name" "$(dirname "$file")/$(echo "$name" | tr A-Z a-z)"
    done
    cd WIN32
    "${FASM:-fasm}" FASM.ASM "$out/fasm.exe"
)
bash windows/build-cli.sh "$out/63.exe"
cc=${WINCC:-x86_64-w64-mingw32-gcc}
flags=(-std=c11 -Wall -Wextra -municode -Os -s -static -Wl,--no-insert-timestamp)
"$cc" "${flags[@]}" -o "$out/path.exe" windows/path.c -ladvapi32 -luser32 -lole32 -luuid
gui=()
setup=Charless-CLI-Setup.exe
if [[ ${CHARLESS_GUI:-0} == 1 ]]; then
    test -s "$out/Charless.exe" && test -s "$out/WebView2Setup.exe" || exit 1
    gui=(-DWITH_DESKTOP)
    setup=Charless-Setup.exe
fi
makensis -V2 "${gui[@]}" -DCHARLESS_DISPLAY="$display" -DCHARLESS_VERSION="$version" -INPUTCHARSET UTF8 windows/setup.nsi
(cd "$out" && sha256sum "$setup" > "$setup.sha256" && sha256sum --check "$setup.sha256")
