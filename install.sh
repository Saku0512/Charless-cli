#!/bin/sh
# Install for the current user. The compiler also needs GCC at link time.
install_charless() (
    set -eu
    if [ "$(uname -s)-$(uname -m)" != Linux-x86_64 ]; then
        echo 'Charless requires x86-64 Linux or the Windows x64 installer.' >&2
        exit 1
    fi
    for tool in curl tar make gcc ld objcopy od awk mktemp install bash; do
        command -v "$tool" >/dev/null || { echo "Missing command: $tool" >&2; exit 1; }
    done
    bin=$CHARLESS_PREFIX/bin
    license=$CHARLESS_PREFIX/share/licenses/Charless/LICENSE
    # Both leaf names denote files, not directories or indirections. Check
    # them before changing either destination (including on an upgrade).
    for file in "$bin/63" "$license"; do
        if [ -L "$file" ] || { [ -e "$file" ] && [ ! -f "$file" ]; }; then
            echo "Cannot install Charless: $file is not a regular file." >&2
            exit 1
        fi
    done
    tmp=$(mktemp -d)
    staged=
    trap 'rm -rf "$tmp"; if [ -n "$staged" ]; then rm -f "$staged"; fi' EXIT
    trap 'exit 1' HUP INT TERM
    # A tag names a release, but a branch or SHA is a development build.
    # Resolve short release tags explicitly instead of accepting a same-named
    # branch, and ignore metadata of the caller's unrelated CI build.
    ref=$CHARLESS_REF
    # This script can be downloaded by itself, so only identify the shape
    # here. The fetched build's shared validator checks the actual tag.
    if bash -c '[[ $1 =~ ^v(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})(-rc\.[1-9][0-9]*)?$ ]]' _ "$ref"; then
        ref=refs/tags/$ref
    fi
    curl -fsSL --retry 3 "https://codeload.github.com/Saku0512/Charless-cli/tar.gz/$ref" -o "$tmp/src.tgz"
    tar -xzf "$tmp/src.tgz" -C "$tmp" --strip-components=1
    unset CHARLESS_VERSION CHARLESS_STABLE CHARLESS_RC GITHUB_REF_TYPE GITHUB_REF_NAME
    # A parent make may export command-line overrides via these variables;
    # they must not change the identity of the selected archive.
    unset MAKEFLAGS MFLAGS MAKEOVERRIDES GNUMAKEFLAGS
    case "$ref" in
        refs/tags/v*)
            export GITHUB_REF_TYPE=tag GITHUB_REF_NAME="${ref#refs/tags/}" ;;
    esac
    make -s -C "$tmp" CC=gcc CFLAGS='-std=c11 -O2' all
    mkdir -p "$bin"
    staged=$(mktemp "$bin/.63-XXXXXX")
    install -m 755 "$tmp/63" "$staged"
    install -DTm 644 "$tmp/LICENSE" "$license"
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
