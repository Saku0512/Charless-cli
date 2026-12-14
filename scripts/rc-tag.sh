#!/usr/bin/env bash
# A new RC note in the merge diff is an explicit release request.
# Editing existing notes or rebuilding an ordinary commit does not publish.
set -euo pipefail
notes=$(git diff --no-renames --diff-filter=A --name-only HEAD^ HEAD -- 'releases/v*-rc.*.md')
[[ -n $notes ]] || exit 0
if [[ ! $notes =~ ^releases/(v[0-9]+\.[0-9]+\.[0-9]+-rc\.[1-9][0-9]*)\.md$ ]]; then
    echo 'Expected exactly one new releases/vMAJOR.MINOR.PATCH-rc.N.md' >&2
    exit 1
fi
printf '%s\n' "${BASH_REMATCH[1]}"
