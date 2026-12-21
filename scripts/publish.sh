#!/usr/bin/env bash
# Run only after testing all four installers.
set -euo pipefail
tag=$1
# The same canonical 16-bit components as the installer version. An integer
# in [0, 2^48) preserves semantic ordering without lexicographic sorting.
stable_version_number() {
    local part='(0|[1-9][0-9]{0,4})'
    [[ $1 =~ ^v$part\.$part\.$part$ ]] &&
        (( BASH_REMATCH[1] <= 65535 && BASH_REMATCH[2] <= 65535 && BASH_REMATCH[3] <= 65535 )) || {
        echo "Cannot rank stable release tag $1; expected vMAJOR.MINOR.PATCH" >&2
        return 1
    }
    printf '%d\n' "$(( (BASH_REMATCH[1] << 32) + (BASH_REMATCH[2] << 16) + BASH_REMATCH[3] ))"
}
candidate_version=$(stable_version_number "$tag")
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
fi
# Check again immediately before publication and after it. GitHub exposes no
# atomic publish-if-ref-equals operation; tag update/deletion rules are needed
# to prevent a privileged concurrent ref change during the API request.
verify_tag_commit
gh release create "$tag" --draft --verify-tag --target "$tested_commit" --title "Charless $tag" "${notes[@]}" "${assets[@]}"
verify_assets draft
# Release publishers share a repository-wide concurrency group. Determine
# eligibility for Latest using *all* published stable versions, irrespective
# of build completion order, release creation date, or main/tag origin.
# A failed list request (including a later page) is not an empty history.
published=$(gh api "repos/$GH_REPO/releases?per_page=100" --paginate \
    --jq '.[] | select(.draft == false and .prerelease == false) | .tag_name')
latest=--latest
if [[ -n $published ]]; then
    while IFS= read -r published_tag; do
        published_version=$(stable_version_number "$published_tag")
        if (( published_version >= candidate_version )); then latest=--latest=false; fi
    done <<<"$published"
fi
verify_tag_commit
gh release edit "$tag" --draft=false --tag "$tag" --verify-tag --target "$tested_commit" "$latest"
verify_tag_commit
verify_assets published
sha256sum "${installers[@]}"
