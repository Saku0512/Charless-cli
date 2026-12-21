#!/usr/bin/env bash
set -euo pipefail
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset CHARLESS_VERSION GH_TOKEN GITHUB_TOKEN CHARLESS_STABLE
export GITHUB_SHA=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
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
mkdir releases
touch "releases/$tag.md"
git add releases
git commit -qm rc
[[ $(bash "$root/scripts/release-tag.sh") == "$tag" ]]
echo edit >> "releases/$tag.md"
git commit -qam edit
[[ -z $(bash "$root/scripts/release-tag.sh") ]]

gh() {
    if [[ $1 == api ]]; then
        [[ $2 == "repos/$GH_REPO/git/matching-refs/tags/$tag" ]] || return 2
        if [[ $scenario == existing ]]; then echo "refs/tags/$tag"; fi
        return 0
    fi
    [[ $1 == release && $3 == "$tag" ]] || return 2
    echo "$2" >> calls
    case "$2" in
        view)
            [[ ${4:-} == --json ]] || return 1
            echo true ;;
        create)
            [[ "${*:4:5}" == "--draft --target $GITHUB_SHA --prerelease --latest=false" ]] || return 2
            [[ ${11} == --notes-file && -s ${12} ]] || return 2
            mkdir remote
            [[ $# == 20 ]] || return 2
            cp "${@:13}" remote/ ;;
        download)
            mkdir "$5"
            [[ $# == 21 ]] || return 2
            for i in {7..21..2}; do cp "remote/${!i}" "$5/"; done
            if [[ $scenario == corrupt ]]; then echo bad >>"$5/Charless-macos-arm64.pkg"; fi ;;
        edit)
            [[ "${*:4}" == "--draft=false --target $GITHUB_SHA --prerelease --latest=false" ]] || return 2
            test -d draft ;;
        *) return 2 ;;
    esac
}
export -f gh
export scenario
for scenario in ok incomplete existing corrupt stable pr; do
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
        test "$(paste -sd ' ' calls)" = 'view create download edit download view'
    else
        [[ $status != 0 ]] && ! grep -qx edit calls || exit 1
    fi
    echo "RC simulation $scenario passed"
done
