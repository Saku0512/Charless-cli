#!/usr/bin/env bash
set -euo pipefail
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset CHARLESS_VERSION GH_TOKEN GITHUB_TOKEN CHARLESS_STABLE
export GITHUB_REF=refs/heads/main GITHUB_EVENT_NAME=push GH_REPO=fixture/Charless
export tag=v1.0.0-rc.1
export GITHUB_REF_TYPE=branch CHARLESS_RC=$tag
[[ $(bash windows/version.sh) == 1.0.0.0 ]]
for invalid in v1.0.0 v1.0.0-rc.0 v1.0.0-rc.01 v1.0.0-rc1 v1.0.65536-rc.1; do
    if CHARLESS_RC=$invalid bash windows/version.sh 2>/dev/null; then exit 1; fi
done
cd "$work"
git init -q
git config user.name test
git config user.email test@example.com
git commit -qm initial --allow-empty
export other_commit=$(git rev-parse HEAD)
mkdir releases
touch "releases/$tag.md"
git add releases
git commit -qm rc
[[ $(bash "$root/scripts/release-tag.sh" "$(git rev-parse HEAD^)" "$(git rev-parse HEAD)") == "$tag" ]]
echo edit >> "releases/$tag.md"
git commit -qam edit
export GITHUB_SHA=$(git rev-parse HEAD)
detected=$(bash "$root/scripts/release-tag.sh" "$(git rev-parse HEAD^)" "$(git rev-parse HEAD)")
[[ -z $detected ]]

gh() {
    if [[ $1 == api ]]; then
        case $2 in
            "repos/$GH_REPO/releases?per_page=100")
                [[ "${*:3}" == "--paginate --jq .[] | select(.tag_name == \"$tag\") | .id" ]] || return 2
                echo check-release >>calls
                [[ $scenario != release-check-error ]] || return 1
                if [[ $scenario == existing-release ]]; then echo 123; fi ;;
            "repos/$GH_REPO/git/refs")
                [[ "${*:3}" == "--method POST -f ref=refs/tags/$tag -f sha=$GITHUB_SHA --silent" ]] || return 2
                echo reserve >>calls
                [[ $scenario != existing && $scenario != reserve-race ]] || return 1
                touch reserved ;;
            "repos/$GH_REPO/git/ref/tags/$tag")
                [[ "${*:3}" == "--jq .object | [.type,.sha] | @tsv" && -f reserved ]] || return 2
                echo ref >>calls
                if [[ $scenario == moved && -d draft ]] || { [[ $scenario == moved-after-publish ]] && grep -qx edit calls; }; then
                    printf 'commit\t%s\n' "$other_commit"
                else
                    printf 'commit\t%s\n' "$GITHUB_SHA"
                fi ;;
            *) return 2 ;;
        esac
        return
    fi
    [[ $1 == release && $3 == "$tag" ]] || return 2
    echo "$2" >> calls
    case "$2" in
        view)
            [[ ${4:-} == --json ]] || return 1
            echo true ;;
        create)
            [[ "${*:4:6}" == "--draft --verify-tag --target $GITHUB_SHA --prerelease --latest=false" ]] || return 2
            [[ ${12} == --notes-file && -s ${13} ]] || return 2
            mkdir remote
            [[ $# == 21 ]] || return 2
            cp "${@:14}" remote/ ;;
        download)
            mkdir "$5"
            [[ $# == 21 ]] || return 2
            for i in {7..21..2}; do cp "remote/${!i}" "$5/"; done
            if [[ $scenario == corrupt ]]; then echo bad >>"$5/Charless-macos-arm64.pkg"; fi ;;
        edit)
            [[ "${*:4}" == "--draft=false --tag $tag --verify-tag --target $GITHUB_SHA --prerelease --latest=false" ]] || return 2
            test -d draft ;;
        *) return 2 ;;
    esac
}
export -f gh
export scenario
for scenario in ok incomplete existing reserve-race existing-release release-check-error moved moved-after-publish corrupt stable pr; do
    mkdir "$work/$scenario"
    cd "$work/$scenario"
    printf fixture >Charless-Setup.exe
    sha256sum Charless-Setup.exe >Charless-Setup.exe.sha256
    for f in Charless-linux-amd64.deb Charless-linux-arm64.deb Charless-macos-arm64.pkg; do
        printf 'fixture %s' "$f" >"$f"
        sha256sum "$f" >"$f.sha256"
    done
    if [[ $scenario == incomplete ]]; then rm Charless-linux-arm64.deb; fi
    touch calls
    candidate=$tag
    event=push
    if [[ $scenario == stable ]]; then candidate=v1.0.0; fi
    if [[ $scenario == pr ]]; then event=pull_request; fi
    status=0
    GITHUB_EVENT_NAME=$event bash "$root/scripts/publish-rc.sh" "$candidate" >log 2>&1 || status=$?
    if [[ $scenario == ok ]]; then
        [[ $status == 0 ]] || { cat log; exit 1; }
        test "$(paste -sd ' ' calls)" = 'check-release reserve ref create download ref edit ref download view'
    elif [[ $scenario == moved-after-publish ]]; then
        [[ $status != 0 ]] && grep -qx edit calls && [[ ! -d published ]] || exit 1
    else
        [[ $status != 0 ]] && ! grep -qx edit calls || exit 1
    fi
    echo "RC simulation $scenario passed"
done
