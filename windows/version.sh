#!/usr/bin/env bash
# Convert a release tag to the four 16-bit components of a Windows VERSIONINFO.
set -euo pipefail
tag=v0.0.0
if [[ ${GITHUB_REF_TYPE:-} == tag ]]; then
    tag=${GITHUB_REF_NAME:?Missing tag}
elif [[ -n ${CHARLESS_STABLE:-} ]]; then
    [[ -z ${CHARLESS_RC:-} ]] || exit 1
    tag=$CHARLESS_STABLE
elif [[ -n ${CHARLESS_RC:-} ]]; then
    [[ $CHARLESS_RC =~ ^(v[0-9]+\.[0-9]+\.[0-9]+)-rc\.[1-9][0-9]*$ ]] || exit 1
    tag=${BASH_REMATCH[1]}
fi
part='(0|[1-9][0-9]{0,4})'
if [[ ! $tag =~ ^v$part\.$part\.$part$ ]] ||
   (( BASH_REMATCH[1] > 65535 || BASH_REMATCH[2] > 65535 || BASH_REMATCH[3] > 65535 )); then
    echo "Invalid Windows version tag: $tag" >&2
    exit 1
fi
printf '%s.0\n' "${tag#v}"
