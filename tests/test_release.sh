#!/usr/bin/env bash
# Exercise the production script offline. The exported function handles every
# gh invocation, and the child runs with no GitHub credentials.
set -euo pipefail
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset GH_TOKEN GITHUB_TOKEN CHARLESS_RC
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
gh() {
    [[ $1 == release && $3 == v1.0.0 ]] || return 2
    echo "$2" >>calls
    case "$2" in
        view) [[ $scenario == existing ]] ;;
        create)
            [[ "${*:1:8}" == 'release create v1.0.0 --verify-tag --draft --generate-notes Charless-Setup.exe Charless-Setup.exe.sha256' ]] || return 2
            [[ $9 == --notes && ${10} == *'[Code signing policy](https://github.com/Saku0512/Charless-cli/blob/v1.0.0/docs/code-signing.md)'* ]] || return 2
            [[ $scenario != upload-error ]] || return 1
            mkdir remote
            cp "$7" "$8" remote/
            ;;
        download)
            [[ $4 == --dir && $6 == --pattern && $8 == --pattern ]] || return 2
            mkdir "$5"
            cp "remote/$7" "remote/$9" "$5/"
            if [[ $scenario == corrupt && $5 == draft ]]; then echo bad >> "$5/$7"; fi
            if [[ $scenario == missing && $5 == draft ]]; then rm "$5/$9"; fi
            if [[ $scenario == changed && $5 == published ]]; then echo bad >> "$5/$9"; fi
            ;;
        edit)
            [[ "$*" == 'release edit v1.0.0 --draft=false --tag v1.0.0 --verify-tag' ]] || return 2
            test -d draft
            ;;
        *) return 2 ;;
    esac
}
export -f gh
export scenario
for scenario in ok bad-hash existing upload-error corrupt missing changed; do
    mkdir "$work/$scenario"
    cd "$work/$scenario"
    cp "$assets"/Charless-Setup.exe{,.sha256} .
    if [[ $scenario == bad-hash ]]; then echo bad >>Charless-Setup.exe; fi
    touch calls
    status=0
    bash "$root/scripts/publish.sh" v1.0.0 >log 2>&1 || status=$?
    if [[ $scenario == ok ]]; then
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
