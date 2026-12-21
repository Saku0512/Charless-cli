#!/usr/bin/env bash
# Resolve build metadata for Native builds. Publication jobs additionally check
# their push/ref gates; PRs and manual dispatches never publish.
set -euo pipefail
scripts=$(cd "$(dirname "$0")" && pwd)
if [[ $GITHUB_REF_TYPE == tag ]]; then
    if [[ $GITHUB_REF_NAME == *-rc.* ]]; then
        echo "rc=$GITHUB_REF_NAME" >>"$GITHUB_OUTPUT"
    else
        echo "stable=$GITHUB_REF_NAME" >>"$GITHUB_OUTPUT"
    fi
elif [[ $GITHUB_EVENT_NAME == push || $GITHUB_EVENT_NAME == pull_request ]]; then
    if [[ $GITHUB_EVENT_NAME == pull_request ]]; then
        # A synchronize payload also has before/after, but those are the PR
        # branch tips, not the actual checked-out synthetic merge commit.
        tag=$(bash "$scripts/release-tag.sh" "$PR_BASE" "$GITHUB_SHA")
    else
        tag=$(bash "$scripts/release-tag.sh" "$BEFORE" "$AFTER")
    fi
    if [[ $tag == *-rc.* ]]; then
        export CHARLESS_RC="$tag"
        echo "rc=$tag" >>"$GITHUB_OUTPUT"
        echo "CHARLESS_RC=$tag" >>"$GITHUB_ENV"
    elif [[ -n $tag ]]; then
        export CHARLESS_STABLE="$tag"
        echo "CHARLESS_STABLE=$tag" >>"$GITHUB_ENV"
        if [[ $(git log -1 --format=%s) == "release: $tag" ]]; then
            echo "stable=$tag" >>"$GITHUB_OUTPUT"
        fi
    fi
fi
echo "build_tag=${CHARLESS_STABLE:-}" >>"$GITHUB_OUTPUT"
version=$(bash "$scripts/../windows/version.sh")
echo "version=$version" >>"$GITHUB_OUTPUT"
package=$(bash "$scripts/version.sh")
echo "package=$package" >>"$GITHUB_OUTPUT"
