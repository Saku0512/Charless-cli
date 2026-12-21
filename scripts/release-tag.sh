#!/usr/bin/env bash
# Detect net additions over the whole event, not only the last commit.
# A stable publication also requires an explicit matching HEAD commit title.
set -euo pipefail
[[ $# == 2 && $1 =~ ^[a-f0-9]{40}$ && $2 =~ ^[a-f0-9]{40}$ ]] || {
    echo 'Expected before and after commit SHAs' >&2; exit 1;
}
before=$1 after=$2
[[ $(git rev-parse --verify 'HEAD^{commit}') == "$after" ]] || {
    echo 'Release range does not end at the checked-out commit' >&2; exit 1;
}
# Branch creation has no previous tree. Never replay historical release notes.
[[ $before != 0000000000000000000000000000000000000000 ]] || exit 0
# A force push may have removed the old tip from all fetched refs. Request it
# explicitly; if unavailable, do not guess a range or publish from it.
if ! git cat-file -e "$before^{commit}" 2>/dev/null; then
    git fetch --no-tags origin "$before" >&2
fi
git cat-file -e "$before^{commit}"
notes=$(git diff --no-renames --diff-filter=A --name-only "$before" "$after" -- 'releases/v*.md')
[[ -n $notes ]] || exit 0
if [[ ! $notes =~ ^releases/(v[0-9]+\.[0-9]+\.[0-9]+(-rc\.[1-9][0-9]*)?)\.md$ ]]; then
    echo 'Expected one new releases/vX.Y.Z.md or releases/vX.Y.Z-rc.N.md' >&2
    exit 1
fi
printf '%s\n' "${BASH_REMATCH[1]}"
