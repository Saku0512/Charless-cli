#!/usr/bin/env bash
# Verify the assembled Debian artifact and its embedded CLI agree, including
# the Debian prerelease ordering. GUI assets here are disposable fixtures;
# the actual GUI and package installation are exercised by the desktop CI.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset CHARLESS_VERSION CHARLESS_STABLE CHARLESS_RC GITHUB_REF_TYPE GITHUB_REF_NAME
unset MAKEFLAGS MFLAGS MAKEOVERRIDES
cp -R "$root"/{Makefile,src,runtime,scripts,windows,desktop,debian} "$work/"
cd "$work"
make -s clean
# The dependency database is unrelated to the version contract (and may
# not exist in a source-build container). Real dependency resolution is
# tested by the installed package workflow.
mkdir tools
cat > tools/dpkg-shlibdeps <<'DEPS'
#!/bin/sh
set -eu
[ "$1" = -O ] && [ -x "${2#-e}" ] && [ -x "${3#-e}" ]
printf '%s\n' 'shlibs:Depends=libc6'
DEPS
chmod +x tools/dpkg-shlibdeps
export PATH="$PWD/tools:$PATH"
mkdir -p playground/src-tauri/target/release playground/src-tauri/icons playground/build
cp /bin/true playground/src-tauri/target/release/charless-desktop
touch playground/src-tauri/icons/icon.png playground/build/THIRD-PARTY-NOTICES.txt
for spec in '1.2.3|1.2.3' '1.2.3-rc.4|1.2.3~rc.4' '0.0.0-dev|0.0.0~dev'; do
    IFS='|' read -r version metadata <<<"$spec"
    MAKEFLAGS="CHARLESS_VERSION=9.9.9" bash desktop/linux.sh "$version"
    package="dist/Charless-linux-$(dpkg --print-architecture).deb"
    [[ $(dpkg-deb -f "$package" Version) == "$metadata" ]]
    dpkg-deb -x "$package" extracted
    [[ $(extracted/usr/bin/63 76) == "Charless $version" ]]
done
dpkg --compare-versions 1.2.3~rc.4 lt 1.2.3
dpkg --compare-versions 0.0.0~dev lt 0.0.0
