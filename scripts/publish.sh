#!/usr/bin/env bash
# Run only after testing all four installers.
set -euo pipefail
tag=$1
[[ $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Expected vMAJOR.MINOR.PATCH' >&2; exit 1; }
[[ $GITHUB_EVENT_NAME == push ]]
[[ $GITHUB_REF == refs/heads/main || $GITHUB_REF == "refs/tags/$tag" ]]
source "$(dirname "$0")/release-tag-binding.sh"
source "$(dirname "$0")/installer-assets.sh"

# Never publish somebody else's draft or replace an existing release.
ensure_no_release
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
    [[ -s $notes_file ]]
    [[ $(git log -1 --format=%s) == "release: $tag" ]]
    reserve_tag
    latest=(--latest)
else
    latest=()
fi
# Check again immediately before publication and after it. GitHub exposes no
# atomic publish-if-ref-equals operation; tag update/deletion rules are needed
# to prevent a privileged concurrent ref change during the API request.
verify_tag_commit
gh release create "$tag" --draft --verify-tag --target "$tested_commit" --title "Charless $tag" "${notes[@]}" "${assets[@]}"
verify_assets draft
verify_tag_commit
gh release edit "$tag" --draft=false --tag "$tag" --verify-tag --target "$tested_commit" "${latest[@]}"
verify_tag_commit
verify_assets published
sha256sum "${installers[@]}"
