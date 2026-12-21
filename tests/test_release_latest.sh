#!/usr/bin/env bash
# Model the repository-wide Releases API and Latest pointer across independent
# tested checkouts; run the real stable and RC publishers without credentials.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset GH_TOKEN GITHUB_TOKEN CHARLESS_VERSION CHARLESS_STABLE CHARLESS_RC
export GITHUB_EVENT_NAME=push GH_REPO=fixture/Charless
export remote="$work/remote" fault=
mkdir -p "$remote/tags" "$remote/assets"
echo '[]' >"$remote/releases"

# Store a mutable release record and a separate Latest pointer. In this
# model, omitting --latest on a newly published stable release defaults to
# true, per the REST API. Each list query traverses every page (one record
# per fixture page), including drafts.
record() {
    local name=$1 draft=$2 pre=$3
    jq --arg name "$name" --argjson draft "$draft" --argjson pre "$pre" \
        'map(select(.tag_name != $name)) + [{id: (length + 1), tag_name: $name, draft: $draft, prerelease: $pre}]' \
        "$remote/releases" >"$remote/next"
    mv "$remote/next" "$remote/releases"
}
gh() {
    local name commit draft pre latest count page i
    if [[ $1 == api ]]; then
        case $2 in
            "repos/$GH_REPO/git/refs")
                [[ $3 == --method && $4 == POST && $5 == -f && $6 == ref=refs/tags/* && $7 == -f && $8 == sha=* && $9 == --silent ]] || return 2
                name=${6#ref=refs/tags/}
                (set -o noclobber; printf '%s\n' "${8#sha=}" >"$remote/tags/$name")
                ;;
            "repos/$GH_REPO/git/ref/tags/"*)
                name=${2##*/}
                commit=$(cat "$remote/tags/$name") || return 1
                printf 'commit\t%s\n' "$commit"
                ;;
            "repos/$GH_REPO/releases?per_page=100")
                [[ $# == 5 && $3 == --paginate && $4 == --jq ]] || return 2
                count=$(jq length "$remote/releases")
                for ((page=0; page<count; page++)); do
                    jq ".[$page:$((page+1))]" "$remote/releases" | jq -r "$5" || return 1
                    # A partial paginated response is not trustworthy.
                    if [[ $fault == list-error && -d draft ]]; then return 1; fi
                done
                ;;
            *) return 2 ;;
        esac
        return
    fi
    [[ $1 == release ]] || return 2
    name=$3
    pre=false latest=true
    case " $* " in *' --prerelease '*) pre=true;; esac
    case " $* " in *' --latest=false '*) latest=false;; esac
    case $2 in
        create)
            [[ " $* " == *' --draft '* ]] || return 2
            record "$name" true "$pre"
            mkdir "$remote/assets/$name"
            cp "${@: -8}" "$remote/assets/$name/"
            ;;
        download)
            [[ $4 == --dir ]] || return 2
            mkdir "$5"
            for i in {7..21..2}; do cp "$remote/assets/$name/${!i}" "$5/"; done
            if [[ $fault == corrupt && $5 == draft ]]; then echo bad >>"$5/$7"; fi
            ;;
        edit)
            [[ " $* " == *' --draft=false '* && -d draft ]] || return 2
            record "$name" false "$pre"
            if [[ $pre == false && $latest == true ]]; then echo "$name" >"$remote/latest"; fi
            ;;
        view)
            jq -r --arg tag "$name" '.[] | select(.tag_name == $tag) | .prerelease and (.draft | not)' "$remote/releases"
            ;;
        *) return 2 ;;
    esac
}
export -f gh record

# Each publish runs from a unique commit/checkout, as separate workflow runs
# do. An explicit tag run has a pre-existing exact ref and no required notes.
publish() {
    local name=$1 source=$2 status=0 checkout="$work/checkout-$1" f
    mkdir -p "$checkout/releases" "$checkout/assets"
    cp -r "$root/scripts" "$checkout/"
    if [[ $source != tag ]]; then printf '未署名\nCode signing policy\n' >"$checkout/releases/$name.md"; fi
    (
        cd "$checkout"
        git init -q
        git config user.name test
        git config user.email test@example.com
        git add releases
        git commit -qm "release: $name" --allow-empty
        export GITHUB_SHA=$(git rev-parse HEAD)
        export GITHUB_REF=refs/heads/main
        if [[ $source == tag ]]; then
            GITHUB_REF="refs/tags/$name"
            echo "$GITHUB_SHA" >"$remote/tags/$name"
        fi
        cd assets
        for f in Charless-Setup.exe Charless-linux-amd64.deb Charless-linux-arm64.deb Charless-macos-arm64.pkg; do
            printf '%s %s\n' "$name" "$f" >"$f"
            sha256sum "$f" >"$f.sha256"
        done
        if [[ $source == rc ]]; then
            bash ../scripts/publish-rc.sh "$name"
        else
            bash ../scripts/publish.sh "$name"
        fi
    ) >"$checkout/log" 2>&1 || status=$?
    if [[ $status != 0 && $fault == '' ]]; then cat "$checkout/log"; fi
    return "$status"
}
assert_latest() {
    local actual
    actual=$(cat "$remote/latest")
    [[ $actual == "$1" ]] || { echo "Expected Latest $1, got $actual" >&2; exit 1; }
}
assert_release() {
    local name=$1 draft=$2 pre=$3
    jq -e --arg name "$name" --argjson draft "$draft" --argjson pre "$pre" \
        'any(.[]; .tag_name == $name and .draft == $draft and .prerelease == $pre)' \
        "$remote/releases" >/dev/null
}
# The newer build finishes first. The older one must still publish, but
# stable install links must never roll back to the old build.
publish v1.2.0 main
assert_latest v1.2.0
publish v1.1.0 main
assert_release v1.1.0 false false
assert_latest v1.2.0
# Numeric comparison, not lexical ordering or queue arrival order.
publish v1.9.9 main
assert_latest v1.9.9
publish v1.10.0 main
assert_latest v1.10.0
publish v1.9.10 tag
assert_release v1.9.10 false false
assert_latest v1.10.0
# A newer explicit tag can be Latest, and a higher RC/draft cannot stop it.
publish v4.0.0-rc.1 rc
assert_release v4.0.0-rc.1 false true
assert_latest v1.10.0
record v5.0.0 true false
publish v2.0.0 tag
assert_latest v2.0.0
# Transport failure while querying release history must never become a
# successful publish, even if the API already streamed an earlier page.
fault=list-error
if publish v2.1.0 main; then echo 'Published despite incomplete list response' >&2; exit 1; fi
assert_release v2.1.0 true false
assert_latest v2.0.0
fault=corrupt
if publish v2.2.0 main; then echo 'Published unverified assets' >&2; exit 1; fi
assert_release v2.2.0 true false
assert_latest v2.0.0
# All three components participate, including the upper Windows version
# boundary; major/minor/patch are not independent lexical strings.
fault=
publish v65535.65535.65535 tag
assert_latest v65535.65535.65535
publish v65535.65535.65534 main
assert_release v65535.65535.65534 false false
assert_latest v65535.65535.65535
# A published non-versioned tag cannot safely be ranked; fail closed.
record custom-release false false
fault=unknown-version
if publish v2.3.0 tag; then echo 'Published despite ambiguous version history' >&2; exit 1; fi
assert_release v2.3.0 true false
assert_latest v65535.65535.65535

# A repository-wide lock plus a non-replacing queue is required: reading
# history without a common publication lock is a check-then-act race.
for lane in "$(sed -n '/^  release:$/,/^  prerelease:$/p' "$root/.github/workflows/native.yml")" \
            "$(sed -n '/^  prerelease:$/,$p' "$root/.github/workflows/native.yml")"; do
    grep -Fxq '      group: release-publication' <<<"$lane"
    grep -Fxq '      queue: max' <<<"$lane"
    grep -Fxq '      cancel-in-progress: false' <<<"$lane"
done

echo 'Cross-tag Latest simulation passed'
