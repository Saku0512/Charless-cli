#!/bin/sh
# Install for the current user. The compiler also needs GCC at link time.
install_charless() (
    set -eu
    if [ "$(uname -s)-$(uname -m)" != Linux-x86_64 ]; then
        echo 'Charless requires x86-64 Linux or the Windows x64 installer.' >&2
        exit 1
    fi
    for tool in curl tar make gcc ld objcopy od awk mktemp install; do
        command -v "$tool" >/dev/null || { echo "Missing command: $tool" >&2; exit 1; }
    done
    bin=$CHARLESS_PREFIX/bin
    tmp=$(mktemp -d)
    staged=
    trap 'rm -rf "$tmp"; if [ -n "$staged" ]; then rm -f "$staged"; fi' EXIT
    trap 'exit 1' HUP INT TERM
    curl -fsSL --retry 3 "https://codeload.github.com/Saku0512/Charless-cli/tar.gz/$CHARLESS_REF" -o "$tmp/src.tgz"
    tar -xzf "$tmp/src.tgz" -C "$tmp" --strip-components=1
    make -s -C "$tmp" CC=gcc CFLAGS='-std=c11 -O2' all
    mkdir -p "$bin"
    staged=$(mktemp "$bin/.63-XXXXXX")
    install -m 755 "$tmp/63" "$staged"
    install -Dm 644 "$tmp/LICENSE" "$CHARLESS_PREFIX/share/licenses/Charless/LICENSE"
    mv -fT "$staged" "$bin/63"
    staged=
    echo "Installed $bin/63"
    case ":$PATH:" in
        *":$bin:"*) ;;
        *) echo "Add $bin to PATH to use 63." ;;
    esac
)
: "${CHARLESS_PREFIX:=$HOME/.local}"
: "${CHARLESS_REF:=refs/heads/main}"
install_charless
