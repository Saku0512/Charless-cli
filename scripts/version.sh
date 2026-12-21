#!/usr/bin/env bash
# One validated version for the CLI, package display and Windows VERSIONINFO.
# A source checkout without release metadata is explicitly a development build.
set -euo pipefail
die() { echo 'Invalid or conflicting Charless version metadata' >&2; exit 1; }
mode=${1:-display}
[[ $# -le 1 ]] || die
stable=${CHARLESS_STABLE:-}
rc=${CHARLESS_RC:-}
[[ -z $stable || -z $rc ]] || die
part='(0|[1-9][0-9]{0,4})'
base="v$part\.$part\.$part"
[[ -z $stable || $stable =~ ^$base$ ]] || die
[[ -z $rc || $rc =~ ^$base-rc\.[1-9][0-9]*$ ]] || die
tag=${stable:-$rc}
if [[ ${GITHUB_REF_TYPE:-} == tag ]]; then
    ref=${GITHUB_REF_NAME:?Missing tag}
    [[ -z $tag || $tag == "$ref" ]] || die
    tag=$ref
fi
if [[ -n $tag ]]; then
    [[ $tag =~ ^$base(-rc\.[1-9][0-9]*)?$ ]] || die
fi
version=${CHARLESS_VERSION:-}
if [[ -n $tag ]]; then
    [[ -z $version || $version == "${tag#v}" ]] || die
    version=${tag#v}
fi
version=${version:-0.0.0-dev}
if [[ $version == 0.0.0-dev ]]; then
    numeric=0.0.0.0
else
    [[ v$version =~ ^$base(-rc\.[1-9][0-9]*)?$ ]] || die
    (( BASH_REMATCH[1] <= 65535 && BASH_REMATCH[2] <= 65535 && BASH_REMATCH[3] <= 65535 )) || die
    numeric="${BASH_REMATCH[1]}.${BASH_REMATCH[2]}.${BASH_REMATCH[3]}.0"
fi
case $mode in
    display) printf '%s\n' "$version" ;;
    --windows) printf '%s\n' "$numeric" ;;
    --header) printf '#define CHARLESS_BUILD_VERSION "%s"\n' "$version" ;;
    *) die ;;
esac
