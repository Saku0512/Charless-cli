#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset GH_TOKEN GITHUB_TOKEN
export GH_REPO=fixture/Charless
export GITHUB_REF=refs/heads/main GITHUB_EVENT_NAME=push
export GITHUB_SHA=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
export GITHUB_OUTPUT="$work/output"
gh() {
    [[ $* == "api repos/$GH_REPO/git/ref/heads/main --jq .object.sha" ]] || return 2
    case $scenario in
        current|dispatch|rerun|pr|wrong-ref) echo "$GITHUB_SHA" ;;
        stale) echo bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb ;;
        malformed) echo bad ;;
        unavailable) return 1 ;;
        *) return 2 ;;
    esac
}
export -f gh
export scenario
for scenario in current dispatch stale malformed unavailable wrong-ref pr rerun; do
    : >"$GITHUB_OUTPUT"
    event=push ref=refs/heads/main attempt=1
    [[ $scenario != dispatch ]] || event=workflow_dispatch
    [[ $scenario != pr ]] || event=pull_request
    [[ $scenario != rerun ]] || attempt=2
    [[ $scenario != wrong-ref ]] || ref=refs/heads/other
    status=0
    GITHUB_REF=$ref GITHUB_EVENT_NAME=$event GITHUB_RUN_ATTEMPT=$attempt bash "$root/scripts/pages-current.sh" >"$work/log" 2>&1 || status=$?
    case $scenario in
        current|dispatch) [[ $status == 0 && $(cat "$GITHUB_OUTPUT") == deploy=true ]] ;;
        stale) [[ $status == 0 && $(cat "$GITHUB_OUTPUT") == deploy=false ]] ;;
        *) [[ $status != 0 && ! -s "$GITHUB_OUTPUT" ]] ;;
    esac
done
# Keep the main deployment lane serialized without replacing its pending
# run on an out-of-order arrival. GitHub permits up to 100 queued runs.
grep -q '^  queue: max$' "$root/.github/workflows/playground.yml"
grep -q '^  cancel-in-progress: false$' "$root/.github/workflows/playground.yml"
echo 'Pages current-main simulation passed'
