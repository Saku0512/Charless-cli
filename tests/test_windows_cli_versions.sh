#!/usr/bin/env bash
# The Windows job executes these stable/RC fixtures in addition to the
# installed build. They are never included in release artifacts.
set -euo pipefail
[[ $# == 1 ]]
dir=$1
mkdir -p "$dir"
unset CHARLESS_VERSION CHARLESS_STABLE CHARLESS_RC GITHUB_REF_TYPE GITHUB_REF_NAME
CHARLESS_STABLE=v2.12.65535 bash windows/build-cli.sh "$dir/stable.exe"
CHARLESS_RC=v2.12.65535-rc.17 bash windows/build-cli.sh "$dir/rc.exe"
"${WINCC:-x86_64-w64-mingw32-gcc}" -std=c11 -Wall -Wextra -Werror -municode -Os -s -static \
    -o "$dir/stage-probe.exe" tests/windows-stage-probe.c -ladvapi32
