#!/usr/bin/env bash
# Run only after testing all four installers.
set -euo pipefail
tag=$1
[[ $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Expected vMAJOR.MINOR.PATCH' >&2; exit 1; }
[[ $GITHUB_EVENT_NAME == push ]]
source "$(dirname "$0")/installer-assets.sh"

# Never publish somebody else's draft or replace an existing release.
if gh release view "$tag" >/dev/null 2>&1; then
    echo "Release $tag already exists. Check the existing assets and draft." >&2
    exit 1
fi
notes_file="$(dirname "$0")/../releases/$tag.md"
if [[ -f $notes_file ]]; then
    grep -q '未署名' "$notes_file"
    grep -q 'Code signing policy' "$notes_file"
    notes=(--notes-file "$notes_file")
else
    notes=(--generate-notes --notes "Windows x64, Ubuntu amd64/arm64 and macOS arm64 installers include the editor and CLI. These installers are unsigned (未署名). Verify the matching SHA-256 checksum before installation.

[Code signing policy](https://github.com/Saku0512/Charless-cli/blob/$tag/docs/code-signing.md)")
fi

if [[ $GITHUB_REF == refs/heads/main ]]; then
    [[ -s $notes_file && $GITHUB_SHA =~ ^[a-f0-9]{40}$ ]]
    [[ $(git log -1 --format=%s) == "release: $tag" ]]
    refs=$(gh api "repos/$GH_REPO/git/matching-refs/tags/$tag" --jq '.[].ref')
    if grep -Fxq "refs/tags/$tag" <<<"$refs"; then
        echo "Tag $tag already exists." >&2
        exit 1
    fi
    create=(--target "$GITHUB_SHA")
    publish=(--target "$GITHUB_SHA" --latest)
else
    [[ $GITHUB_REF == "refs/tags/$tag" ]]
    create=(--verify-tag)
    publish=(--tag "$tag" --verify-tag)
fi
gh release create "$tag" --draft "${create[@]}" --title "Charless $tag" "${notes[@]}" "${assets[@]}"
verify_assets draft
gh release edit "$tag" --draft=false "${publish[@]}"
verify_assets published
sha256sum "${installers[@]}"
