#!/usr/bin/env bash
# Exercise the production script offline. The exported function handles every
# gh invocation, and the child runs with no GitHub credentials.
set -euo pipefail
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset CHARLESS_VERSION GH_TOKEN GITHUB_TOKEN CHARLESS_RC CHARLESS_STABLE
export GITHUB_EVENT_NAME=push GH_REPO=fixture/Charless
export GITHUB_SHA=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
assets=$root/dist
if [[ ! -e $assets/Charless-Setup.exe && -z ${GITHUB_ACTIONS:-} ]]; then
    assets=$work
    printf 'installer fixture' >"$assets/Charless-Setup.exe"
    (cd "$assets" && sha256sum Charless-Setup.exe >Charless-Setup.exe.sha256)
fi
version() {
    GITHUB_REF_TYPE=tag GITHUB_REF_NAME="$1" bash "$root/windows/version.sh"
}
[[ $(version v1.0.0) == 1.0.0.0 ]]
[[ $(version v2.12.65535) == 2.12.65535.0 ]]
[[ $(GITHUB_REF_TYPE=branch GITHUB_REF_NAME=main bash windows/version.sh) == 0.0.0.0 ]]
for invalid in v1.0 v1.0.0-rc1 v1.01.0 v1.0.65536 v65536.1.0; do
    if version "$invalid" 2>/dev/null; then exit 1; fi
done
[[ $(GITHUB_REF_TYPE=branch CHARLESS_STABLE=v1.0.0 bash windows/version.sh) == 1.0.0.0 ]]
cd "$work"
git init -q
git config user.name test
git config user.email test@example.com
git commit -qm initial --allow-empty
mkdir releases
touch releases/v1.0.0.md
git add releases
git commit -qm 'release: v1.0.0'
[[ $(bash "$root/scripts/release-tag.sh") == v1.0.0 ]]
gh() {
    if [[ $1 == api ]]; then
        [[ $2 == "repos/$GH_REPO/git/matching-refs/tags/v1.0.0" ]] || return 2
        if [[ $scenario == existing-tag ]]; then echo refs/tags/v1.0.0; fi
        return 0
    fi
    [[ $1 == release && $3 == v1.0.0 ]] || return 2
    echo "$2" >>calls
    case "$2" in
        view) [[ $scenario == existing ]] ;;
        create)
            if [[ $GITHUB_REF == refs/heads/main ]]; then
                [[ "${*:4:3}" == "--draft --target $GITHUB_SHA" ]] || return 2
            else
                [[ "${*:4:2}" == '--draft --verify-tag' ]] || return 2
            fi
            [[ "${*: -8:2}" == 'Charless-Setup.exe Charless-Setup.exe.sha256' ]] || return 2
            [[ "$*" == *'--notes-file '*'/releases/v1.0.0.md '* ]] || return 2
            [[ $scenario != upload-error ]] || return 1
            mkdir remote
            cp "${@: -8}" remote/
            ;;
        download)
            [[ $4 == --dir && $6 == --pattern && $8 == --pattern ]] || return 2
            mkdir "$5"
            [[ $# == 21 ]] || return 2
            for i in {7..21..2}; do cp "remote/${!i}" "$5/"; done
            if [[ $scenario == corrupt && $5 == draft ]]; then echo bad >> "$5/$7"; fi
            if [[ $scenario == missing && $5 == draft ]]; then rm "$5/Charless-linux-amd64.deb.sha256"; fi
            if [[ $scenario == changed && $5 == published ]]; then echo bad >> "$5/$9"; fi
            ;;
        edit)
            if [[ $GITHUB_REF == refs/heads/main ]]; then
                [[ "${*:4}" == "--draft=false --target $GITHUB_SHA --latest" ]] || return 2
            else
                [[ "${*:4}" == '--draft=false --tag v1.0.0 --verify-tag' ]] || return 2
            fi
            test -d draft
            ;;
        *) return 2 ;;
    esac
}
export -f gh
export scenario
for scenario in ok incomplete tag existing-tag pr mismatch bad-hash existing upload-error corrupt missing changed; do
    mkdir "$work/$scenario"
    cd "$work/$scenario"
    cp "$assets"/Charless-Setup.exe{,.sha256} .
    if [[ $scenario == bad-hash ]]; then echo bad >>Charless-Setup.exe; fi
    for f in Charless-linux-amd64.deb Charless-linux-arm64.deb Charless-macos-arm64.pkg; do
        printf 'fixture %s' "$f" >"$f"
        sha256sum "$f" >"$f.sha256"
    done
    if [[ $scenario == incomplete ]]; then rm Charless-linux-arm64.deb; fi
    touch calls
    status=0
    export GITHUB_REF=refs/heads/main GITHUB_EVENT_NAME=push
    if [[ $scenario == tag ]]; then GITHUB_REF=refs/tags/v1.0.0; fi
    if [[ $scenario == mismatch ]]; then GITHUB_REF=refs/tags/v1.0.1; fi
    if [[ $scenario == pr ]]; then GITHUB_EVENT_NAME=pull_request; fi
    bash "$root/scripts/publish.sh" v1.0.0 >log 2>&1 || status=$?
    if [[ $scenario == ok || $scenario == tag ]]; then
        [[ $status == 0 ]] || { cat log; exit 1; }
        test "$(paste -sd ' ' calls)" = 'view create download edit download'
    else
        [[ $status != 0 ]]
        if [[ $scenario == changed ]]; then
            test -d published
        elif grep -qx edit calls; then
            echo "Premature publish in $scenario" >&2
            exit 1
        fi
    fi
    echo "Release simulation $scenario passed"
done
