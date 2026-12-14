#!/usr/bin/env bash
# Only publish a new, explicitly requested RC from a tested main commit.
set -euo pipefail
tag=$1
[[ $GITHUB_EVENT_NAME == push && $GITHUB_REF == refs/heads/main ]]
[[ $GITHUB_SHA =~ ^[a-f0-9]{40}$ ]]
[[ $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+-rc\.[1-9][0-9]*$ ]] || exit 1
notes="$(dirname "$0")/../releases/$tag.md"
test -s "$notes"
grep -q '未署名' "$notes"
grep -q 'Code signing policy' "$notes"
exe=Charless-Setup.exe
sum=$exe.sha256
test -s "$exe"
sha256sum "$exe" | cmp - "$sum"

# Refuse to adopt a pre-existing tag, release or draft.
refs=$(gh api "repos/$GH_REPO/git/matching-refs/tags/$tag" --jq '.[].ref')
if grep -Fxq "refs/tags/$tag" <<<"$refs" || gh release view "$tag" >/dev/null 2>&1; then
    echo "$tag already exists" >&2
    exit 1
fi
opts=(--target "$GITHUB_SHA" --prerelease --latest=false)
gh release create "$tag" --draft "${opts[@]}" --title "Charless $tag (unsigned Windows RC)" \
    --notes-file "$notes" "$exe" "$sum"
verify_assets() {
    gh release download "$tag" --dir "$1" --pattern "$exe" --pattern "$sum"
    cmp "$exe" "$1/$exe"
    cmp "$sum" "$1/$sum"
}
verify_assets draft
# Publishing the verified draft creates the new tag at the tested SHA.
gh release edit "$tag" --draft=false "${opts[@]}"
verify_assets published
test "$(gh release view "$tag" --json isDraft,isPrerelease --jq '.isPrerelease and (.isDraft | not)')" = true
sha256sum "$exe"
