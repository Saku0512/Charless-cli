#!/usr/bin/env bash
# Only publish a new, explicitly requested RC from a tested main commit.
set -euo pipefail
tag=$1
[[ $GITHUB_EVENT_NAME == push && $GITHUB_REF == refs/heads/main ]]
[[ $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+-rc\.[1-9][0-9]*$ ]] || exit 1
notes="$(dirname "$0")/../releases/$tag.md"
test -s "$notes"
grep -q '未署名' "$notes"
grep -q 'Code signing policy' "$notes"
source "$(dirname "$0")/release-tag-binding.sh"
source "$(dirname "$0")/installer-assets.sh"

# Refuse to adopt a pre-existing tag, release or draft.
ensure_no_release
reserve_tag
verify_tag_commit
opts=(--verify-tag --target "$tested_commit" --prerelease --latest=false)
gh release create "$tag" --draft "${opts[@]}" --title "Charless $tag (unsigned RC)" \
    --notes-file "$notes" "${assets[@]}"
verify_assets draft
verify_tag_commit
gh release edit "$tag" --draft=false --tag "$tag" "${opts[@]}"
verify_tag_commit
verify_assets published
test "$(gh release view "$tag" --json isDraft,isPrerelease --jq '.isPrerelease and (.isDraft | not)')" = true
sha256sum "${installers[@]}"
