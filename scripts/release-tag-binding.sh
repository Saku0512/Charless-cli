# Shared by the publishers. Both artifacts and this checkout must originate
# from the workflow's tested commit, never from a later main/tag ref.
[[ $GITHUB_SHA =~ ^[a-f0-9]{40}$ ]]
tested_commit=$(git rev-parse --verify "$GITHUB_SHA^{commit}")
[[ $tested_commit == "$(git rev-parse --verify 'HEAD^{commit}')" ]] || {
    echo 'Release checkout does not match the tested workflow commit' >&2; exit 1;
}

# Resolve the exact remote tag (including chains of annotated tags) to a
# commit. Do not trust a local ref from the earlier checkout, --target (ignored
# for existing tags), or --verify-tag (checks existence only).
verify_tag_commit() {
    local object type sha depth
    object=$(gh api "repos/$GH_REPO/git/ref/tags/$tag" --jq '.object | [.type,.sha] | @tsv') || return 1
    for ((depth=0; depth<32; depth++)); do
        if [[ ! $object =~ ^(tag|commit)$'\t'([a-f0-9]{40})$ ]]; then
            echo "Tag $tag does not resolve to a valid Git commit" >&2
            return 1
        fi
        type=${BASH_REMATCH[1]} sha=${BASH_REMATCH[2]}
        if [[ $type == commit ]]; then
            [[ $sha == "$tested_commit" ]] || {
                echo "Tag $tag resolves to $sha, not tested commit $tested_commit" >&2
                return 1
            }
            return 0
        fi
        object=$(gh api "repos/$GH_REPO/git/tags/$sha" --jq '.object | [.type,.sha] | @tsv') || return 1
    done
    echo "Tag $tag has too many annotation layers" >&2
    return 1
}

# The list API includes drafts for this workflow's write token. An empty
# successful query means absent; unlike "gh release view" exit status, a
# failed request cannot be mistaken for not-found. Check every page.
ensure_no_release() {
    local existing
    existing=$(gh api "repos/$GH_REPO/releases?per_page=100" --paginate \
        --jq ".[] | select(.tag_name == \"$tag\") | .id") || return 1
    [[ -z $existing ]] || {
        echo "Release $tag already exists. Check the existing assets and draft." >&2
        return 1
    }
}

# Create (never update) the ref atomically. If it appeared while this run was
# testing, the API rejects the create, even if it points at the same commit.
# Reserve it before making a draft; a failed run may leave a new tag/draft for
# manual inspection. Subsequent runs must not adopt either on the main path.
reserve_tag() {
    gh api "repos/$GH_REPO/git/refs" --method POST \
        -f "ref=refs/tags/$tag" -f "sha=$tested_commit" --silent
}
