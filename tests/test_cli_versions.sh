#!/usr/bin/env bash
# Build actual CLI artifacts in a disposable source tree; do not alter the
# caller's compiler, even when invoked during a release build.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset CHARLESS_VERSION CHARLESS_STABLE CHARLESS_RC GITHUB_REF_TYPE GITHUB_REF_NAME
# Don't inherit make variable overrides from the outer invocation.
unset MAKEFLAGS MFLAGS MAKEOVERRIDES
cd "$root"
# Verify public metadata and Windows numeric version conversion against literals.
[[ $(bash scripts/version.sh) == 0.0.0-dev ]]
[[ $(bash windows/version.sh) == 0.0.0.0 ]]
[[ $(CHARLESS_STABLE=v2.12.65535 bash scripts/version.sh) == 2.12.65535 ]]
[[ $(CHARLESS_RC=v2.12.65535-rc.17 bash scripts/version.sh) == 2.12.65535-rc.17 ]]
[[ $(GITHUB_REF_TYPE=tag GITHUB_REF_NAME=v0.0.0 bash scripts/version.sh) == 0.0.0 ]]
[[ $(GITHUB_REF_TYPE=tag GITHUB_REF_NAME=v1.2.3-rc.2 bash scripts/version.sh) == 1.2.3-rc.2 ]]
[[ $(GITHUB_REF_TYPE=tag GITHUB_REF_NAME=v1.2.3-rc.2 bash windows/version.sh) == 1.2.3.0 ]]
for invalid in v01.2.3 v1.2.65536 v1.2.3-rc.0 v1.2.3-rc.01 v1.2.3-dev v1.2.3-rc.1evil; do
    if GITHUB_REF_TYPE=tag GITHUB_REF_NAME="$invalid" bash scripts/version.sh >"$work/invalid" 2>&1; then
        echo "Invalid tag accepted: $invalid" >&2; exit 1
    fi
done
if CHARLESS_STABLE=v1.2.3 CHARLESS_RC=v1.2.3-rc.1 bash scripts/version.sh >/dev/null 2>&1; then exit 1; fi
if CHARLESS_VERSION=1.2.4 CHARLESS_STABLE=v1.2.3 bash scripts/version.sh >/dev/null 2>&1; then exit 1; fi
if CHARLESS_VERSION='1.2.3"; bad' bash scripts/version.sh >/dev/null 2>&1; then exit 1; fi

mkdir "$work/src-tree"
cp -R Makefile src runtime windows scripts tests "$work/src-tree/"
cd "$work/src-tree"
make -s clean
# Always use the same build directory. Changing only release metadata must
# rebuild the embedded version, even when the compiler sources have not changed.
for version in 0.0.0-dev 2.12.65535 2.12.65535-rc.17 2.12.65535-rc.18 0.0.0 0.0.0-dev; do
    CHARLESS_VERSION=$version make -s -j2 all vm
    [[ $(./63 76) == "Charless $version" ]]
    [[ $(./build/vm/63 76) == "Charless $version" ]]
    printf 'Native and VM CLI version %s verified\n' "$version"
done
# The build must reject malformed metadata even with up-to-date objects.
if CHARLESS_VERSION=1.02.3 make -s all vm >/dev/null 2>&1; then exit 1; fi
