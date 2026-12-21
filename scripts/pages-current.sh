#!/usr/bin/env bash
# Run inside the serialized Pages workflow immediately before deploying.
set -euo pipefail
[[ $GITHUB_REF == refs/heads/main && $GITHUB_SHA =~ ^[a-f0-9]{40}$ ]]
[[ $GITHUB_EVENT_NAME == push || $GITHUB_EVENT_NAME == workflow_dispatch ]]
[[ $GITHUB_RUN_ATTEMPT == 1 ]]
current=$(gh api "repos/$GH_REPO/git/ref/heads/main" --jq '.object.sha')
[[ $current =~ ^[a-f0-9]{40}$ ]]
if [[ $current == "$GITHUB_SHA" ]]; then
    echo 'deploy=true' >>"$GITHUB_OUTPUT"
else
    echo "Skipping stale Pages build $GITHUB_SHA (main is $current)"
    echo 'deploy=false' >>"$GITHUB_OUTPUT"
fi
