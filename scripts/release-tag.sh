#!/usr/bin/env bash
# Only new release notes request a build. A stable publication also requires
# an explicit matching commit title on main (checked in publish.sh).
set -euo pipefail
notes=$(git diff --no-renames --diff-filter=A --name-only HEAD^ HEAD -- 'releases/v*.md')
[[ -n $notes ]] || exit 0
if [[ ! $notes =~ ^releases/(v[0-9]+\.[0-9]+\.[0-9]+(-rc\.[1-9][0-9]*)?)\.md$ ]]; then
    echo 'Expected one new releases/vX.Y.Z.md or releases/vX.Y.Z-rc.N.md' >&2
    exit 1
fi
printf '%s\n' "${BASH_REMATCH[1]}"
