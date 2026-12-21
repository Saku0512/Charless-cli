#!/usr/bin/env bash
# Offline rehearsal of the actual installer using a source archive, not a
# checkout. Only transport is substituted; make and the installed CLI are real.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/source" "$work/tools"
cp -R "$root"/{Makefile,src,runtime,scripts,windows,LICENSE} "$work/source/"
make -s -C "$work/source" clean
tar -czf "$work/source.tgz" -C "$work" source
cat > "$work/tools/curl" <<'CURL'
#!/bin/sh
set -eu
while [ "$#" -gt 0 ]; do
    case $1 in
        https://codeload.github.com/Saku0512/Charless-cli/tar.gz/*)
            [ "$1" = "$EXPECTED_URL" ] || { echo "Unexpected archive URL: $1" >&2; exit 1; } ;;
        -o) shift; cp "$FIXTURE_ARCHIVE" "$1"; exit 0 ;;
    esac
    shift
done
exit 1
CURL
chmod +x "$work/tools/curl"
export FIXTURE_ARCHIVE="$work/source.tgz"
export PATH="$work/tools:$PATH"
unset MAKEFLAGS MFLAGS MAKEOVERRIDES
# Ambient workflow release metadata must not label a different source archive.
export GITHUB_REF_TYPE=tag GITHUB_REF_NAME=v9.9.9 CHARLESS_STABLE=v9.9.9 CHARLESS_VERSION=9.9.9
for spec in 'v1.2.3|refs/tags/v1.2.3|1.2.3' \
            'refs/tags/v1.2.3-rc.4|refs/tags/v1.2.3-rc.4|1.2.3-rc.4' \
            'refs/heads/v1.2.3|refs/heads/v1.2.3|0.0.0-dev' \
            'v2-feature|v2-feature|0.0.0-dev' \
            '0123456789abcdef0123456789abcdef01234567|0123456789abcdef0123456789abcdef01234567|0.0.0-dev'; do
    IFS='|' read -r ref archive version <<< "$spec"
    export EXPECTED_URL="https://codeload.github.com/Saku0512/Charless-cli/tar.gz/$archive"
    MAKEFLAGS="CHARLESS_VERSION=9.9.9 CHARLESS_RC=v9.9.9-rc.1 GITHUB_REF_TYPE=branch" \
        GNUMAKEFLAGS="CHARLESS_VERSION=8.8.8" CHARLESS_REF=$ref CHARLESS_PREFIX="$work/install" sh "$root/install.sh"
    [[ $("$work/install/bin/63" 76) == "Charless $version" ]]
    cmp "$work/install/share/licenses/Charless/LICENSE" "$root/LICENSE"
done
# An explicitly selected malformed release tag cannot bypass validation
# by being interpreted as the otherwise valid development version.
export EXPECTED_URL="https://codeload.github.com/Saku0512/Charless-cli/tar.gz/refs/tags/v0.0.0-dev"
if CHARLESS_REF=refs/tags/v0.0.0-dev CHARLESS_PREFIX="$work/invalid" sh "$root/install.sh"; then
    echo 'Malformed release tag accepted' >&2; exit 1
fi
test ! -e "$work/invalid/bin/63"
# A directory at the exact license destination is not a valid installation.
# GNU install without -T treats it as a destination directory and can silently
# create LICENSE/LICENSE. It must leave the existing CLI and directory intact.
export EXPECTED_URL="https://codeload.github.com/Saku0512/Charless-cli/tar.gz/refs/tags/v1.2.3"
prefix="$work/install"
license="$prefix/share/licenses/Charless/LICENSE"
cp "$prefix/bin/63" "$work/prior-cli"
rm "$license"
mkdir "$license"
printf 'unrelated content\n' > "$license/keep.txt"
if CHARLESS_REF=v1.2.3 CHARLESS_PREFIX="$prefix" sh "$root/install.sh"; then
    echo 'Installer accepted a directory instead of the LICENSE file' >&2; exit 1
fi
cmp "$prefix/bin/63" "$work/prior-cli"
test "$(cat "$license/keep.txt")" = 'unrelated content'
test ! -e "$license/LICENSE"
test -z "$(find "$prefix/bin" -maxdepth 1 -name '.63-*' -print)"
rm "$license/keep.txt"
rmdir "$license"
# Fixing the obstruction and running the same installer completes the upgrade.
CHARLESS_REF=v1.2.3 CHARLESS_PREFIX="$prefix" sh "$root/install.sh"
[[ $("$prefix/bin/63" 76) == 'Charless 1.2.3' ]]
cmp "$license" "$root/LICENSE"
# A non-file CLI destination must likewise prevent a license replacement.
printf 'existing license\n' > "$license"
rm "$prefix/bin/63"
mkdir "$prefix/bin/63"
printf 'existing CLI directory\n' > "$prefix/bin/63/keep.txt"
if CHARLESS_REF=v1.2.3 CHARLESS_PREFIX="$prefix" sh "$root/install.sh"; then
    echo 'Installer accepted a directory instead of the CLI file' >&2; exit 1
fi
test "$(cat "$license")" = 'existing license'
test "$(cat "$prefix/bin/63/keep.txt")" = 'existing CLI directory'
test ! -e "$prefix/bin/63/63"
rm "$prefix/bin/63/keep.txt"
rmdir "$prefix/bin/63"
# Do not treat a symlink to some other file as an installed license.
rm "$license"
printf 'unrelated license\n' > "$work/other-license"
ln -s "$work/other-license" "$license"
if CHARLESS_REF=v1.2.3 CHARLESS_PREFIX="$prefix" sh "$root/install.sh"; then
    echo 'Installer accepted a symbolic link instead of the LICENSE file' >&2; exit 1
fi
test -L "$license"
test "$(cat "$work/other-license")" = 'unrelated license'
test ! -e "$prefix/bin/63"
