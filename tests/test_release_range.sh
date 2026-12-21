#!/usr/bin/env bash
# Rehearse lifecycle and non-fast-forward push ranges in a disposable tree.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
git init -q
git config user.name test
git config user.email test@example.com
git commit -qm initial --allow-empty
initial=$(git rev-parse HEAD)
zero=0000000000000000000000000000000000000000
unknown=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
detect() { bash "$root/scripts/release-tag.sh" "$1" "$2"; }
assert_detect() {
    local actual
    actual=$(detect "$1" "$2")
    [[ $actual == "$3" ]]
}
add_note() { mkdir -p releases; echo note >"releases/$1.md"; git add releases; git commit -qm "$2"; }
# Exercise the exact version-job entry point, not just its range helper.
unset CHARLESS_VERSION CHARLESS_STABLE CHARLESS_RC
export GITHUB_OUTPUT="$work/outputs" GITHUB_ENV="$work/env"
metadata() {
    : >"$GITHUB_OUTPUT"
    : >"$GITHUB_ENV"
    BEFORE=$1 AFTER=$2 GITHUB_EVENT_NAME=$3 GITHUB_REF_TYPE=$4 GITHUB_REF_NAME=$5 \
        PR_BASE=${6:-$1} GITHUB_SHA=$(git rev-parse HEAD) \
        bash "$root/scripts/build-version.sh"
}
output() { grep -Fxq "$1" "$GITHUB_OUTPUT"; }
add_note v1.0.0-rc.1 rc
rc=$(git rev-parse HEAD)
git commit -qm 'ordinary change' --allow-empty
tip=$(git rev-parse HEAD)
assert_detect "$initial" "$tip" v1.0.0-rc.1
metadata "$initial" "$tip" push branch main
output rc=v1.0.0-rc.1
output package=1.0.0-rc.1
output version=1.0.0.0
metadata "$initial" "$tip" pull_request branch 123/merge
output package=1.0.0-rc.1
# A pull_request synchronize payload has before/after HEAD SHAs, not
# base and synthetic merge SHAs. They must not override the PR range.
metadata "$unknown" "$rc" pull_request branch 123/merge "$initial"
output package=1.0.0-rc.1
# The event's after may be a real PR head unrelated to the merge checkout;
# only the PR base -> actual checked-out merge is used for development metadata.
metadata "$unknown" "$unknown" pull_request branch 123/merge "$tip"
output package=0.0.0-dev
metadata "$initial" "$tip" workflow_dispatch branch main
output package=0.0.0-dev
if grep -Eq '^(rc|stable)=' "$GITHUB_OUTPUT"; then exit 1; fi
metadata "$zero" "$tip" push branch main
output package=0.0.0-dev
if grep -Eq '^(rc|stable)=' "$GITHUB_OUTPUT"; then exit 1; fi
metadata "$unknown" "$unknown" push tag v2.0.1
output stable=v2.0.1
output package=2.0.1
metadata "$unknown" "$unknown" push tag v2.0.1-rc.2
output rc=v2.0.1-rc.2
output package=2.0.1-rc.2
assert_detect "$rc" "$tip" ""
metadata "$rc" "$tip" push branch main
output package=0.0.0-dev
assert_detect "$zero" "$tip" ""
if detect "$unknown" "$tip" >/dev/null 2>&1; then exit 1; fi
if detect "$initial" "$rc" >/dev/null 2>&1; then exit 1; fi
echo editing >>releases/v1.0.0-rc.1.md
git commit -qam edit
assert_detect "$tip" "$(git rev-parse HEAD)" ""
# Net tree diff: a note added and removed inside the push is not a request.
git rm -q releases/v1.0.0-rc.1.md
git commit -qm remove
removed=$(git rev-parse HEAD)
add_note v1.0.0-rc.2 rc
git rm -q releases/v1.0.0-rc.2.md
git commit -qm remove
assert_detect "$removed" "$(git rev-parse HEAD)" ""
# A force-push/rebase uses the previous tip, not a merge base.
git checkout -q --detach "$initial"
add_note v1.0.0-rc.1 rc-with-rewritten-history
git commit -qm 'ordinary change after rebase' --allow-empty
rebased=$(git rev-parse HEAD)
assert_detect "$tip" "$rebased" ""
add_note v1.0.0 stable
before_stable_title=$(git rev-parse HEAD)
metadata "$rebased" "$before_stable_title" push branch main
output package=1.0.0
output build_tag=v1.0.0
if grep -Eq '^stable=' "$GITHUB_OUTPUT"; then exit 1; fi
git commit -qm 'release: v1.0.0' --allow-empty
stable=$(git rev-parse HEAD)
assert_detect "$rebased" "$stable" v1.0.0
metadata "$rebased" "$stable" push branch main
output stable=v1.0.0
output build_tag=v1.0.0
output package=1.0.0
if detect "$initial" "$stable" >/dev/null 2>&1; then exit 1; fi
add_note vbad malformed
if detect "$stable" "$(git rev-parse HEAD)" >/dev/null 2>&1; then exit 1; fi
# A Git filename containing a newline must not masquerade as a valid note.
previous=$(git rev-parse HEAD)
add_note $'v1.2.3\nv1.2.4' malformed
if detect "$previous" "$(git rev-parse HEAD)" >/dev/null 2>&1; then exit 1; fi
# A single-branch checkout of the new tip may not contain the old tip.
# Fetch that exact object (not a moving branch name) from a local origin.
git branch old-tip "$tip"
git branch new-tip "$rebased"
git clone -q --no-local --single-branch --branch new-tip "$work" "$work/clone"
cd "$work/clone"
if git cat-file -e "$tip^{commit}" 2>/dev/null; then exit 1; fi
assert_detect "$tip" "$rebased" ""
git cat-file -e "$tip^{commit}"
echo 'Release push-range simulation passed'
