#!/usr/bin/env bash
# Exercise the production script offline. The exported function handles every
# gh invocation, and the child runs with no GitHub credentials.
set -euo pipefail
root=$PWD
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
unset CHARLESS_VERSION GH_TOKEN GITHUB_TOKEN CHARLESS_RC CHARLESS_STABLE
export GITHUB_EVENT_NAME=push GH_REPO=fixture/Charless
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
export other_commit=$(git rev-parse HEAD)
mkdir releases
touch releases/v1.0.0.md
git add releases
git commit -qm 'release: v1.0.0'
export tested_commit=$(git rev-parse HEAD)
# Actual tag objects, including a tag pointing to another annotated tag.
git tag -a -m annotation v1.0.0 HEAD
export annotation=$(git rev-parse v1.0.0)
git -c advice.nestedTag=false tag -a -m nested v1.0.1 v1.0.0
export nested=$(git rev-parse v1.0.1)
[[ $(bash "$root/scripts/release-tag.sh" "$(git rev-parse HEAD^)" "$(git rev-parse HEAD)") == v1.0.0 ]]
gh() {
    if [[ $1 == api ]]; then
        case $2 in
            "repos/$GH_REPO/releases?per_page=100")
                case "${*:3}" in
                    '--paginate --jq .[] | select(.tag_name == "v1.0.0") | .id')
                        echo check-release >>calls
                        [[ $scenario != release-check-error ]] || return 1
                        if [[ $scenario == existing-release ]]; then echo 123; fi ;;
                    '--paginate --jq .[] | select(.draft == false and .prerelease == false) | .tag_name')
                        echo list-published >>calls
                        test -d draft ;;
                    *) return 2 ;;
                esac ;;
            "repos/$GH_REPO/git/refs")
                [[ "${*:3}" == "--method POST -f ref=refs/tags/v1.0.0 -f sha=$tested_commit --silent" ]] || return 2
                [[ $GITHUB_REF == refs/heads/main ]] || return 2
                echo reserve >>calls
                # Atomic create fails on a concurrent or pre-existing ref.
                [[ $scenario != existing-tag && $scenario != reserve-race ]] || return 1
                touch reserved
                ;;
            "repos/$GH_REPO/git/ref/tags/v1.0.0")
                [[ "${*:3}" == "--jq .object | [.type,.sha] | @tsv" ]] || return 2
                echo ref >>calls
                [[ $GITHUB_REF == refs/tags/v1.0.0 || -f reserved ]] || return 2
                case $scenario in
                    tag-bad-commit) printf 'commit\t%s\n' "$other_commit" ;;
                    tag-annotated|tag-annotation-bad) printf 'tag\t%s\n' "$annotation" ;;
                    tag-nested) printf 'tag\t%s\n' "$nested" ;;
                    tag-not-commit) printf 'blob\t%s\n' "$other_commit" ;;
                    tag-malformed) echo malformed ;;
                    tag-missing) return 1 ;;
                    moved-before-publish|tag-moved-before-publish)
                        if [[ -d draft ]]; then printf 'commit\t%s\n' "$other_commit"
                        else printf 'commit\t%s\n' "$tested_commit"; fi ;;
                    disappeared-before-publish)
                        [[ ! -d draft ]] || return 1
                        printf 'commit\t%s\n' "$tested_commit" ;;
                    moved-after-publish)
                        if grep -qx edit calls; then printf 'commit\t%s\n' "$other_commit"
                        else printf 'commit\t%s\n' "$tested_commit"; fi ;;
                    *) printf 'commit\t%s\n' "$tested_commit" ;;
                esac
                ;;
            "repos/$GH_REPO/git/tags/$annotation")
                echo annotation >>calls
                if [[ $scenario == tag-annotation-bad ]]; then printf 'commit\t%s\n' "$other_commit"
                else printf 'commit\t%s\n' "$tested_commit"; fi
                ;;
            "repos/$GH_REPO/git/tags/$nested")
                echo annotation >>calls
                printf 'tag\t%s\n' "$annotation"
                ;;
            *) return 2 ;;
        esac
        return
    fi
    [[ $1 == release && $3 == v1.0.0 ]] || return 2
    echo "$2" >>calls
    case "$2" in
        view) return 2 ;;
        create)
            [[ "${*:4:4}" == "--draft --verify-tag --target $tested_commit" ]] || return 2
            [[ $(tail -2 calls | head -1) == ref || $(tail -2 calls | head -1) == annotation ]] || return 2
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
            expected="--draft=false --tag v1.0.0 --verify-tag --target $tested_commit --latest"
            [[ "${*:4}" == "$expected" ]] || return 2
            [[ $(tail -2 calls | head -1) == ref || $(tail -2 calls | head -1) == annotation ]] || return 2
            test -d draft
            ;;
        *) return 2 ;;
    esac
}
export -f gh
export scenario
for scenario in ok incomplete tag tag-annotated tag-nested tag-bad-commit tag-annotation-bad tag-not-commit tag-malformed tag-missing tag-moved-before-publish existing-tag reserve-race moved-before-publish disappeared-before-publish moved-after-publish pr mismatch wrong-sha bad-title bad-hash existing-release release-check-error upload-error corrupt missing changed; do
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
    export GITHUB_REF=refs/heads/main GITHUB_EVENT_NAME=push GITHUB_SHA=$tested_commit
    if [[ $scenario == tag || $scenario == tag-* ]]; then GITHUB_REF=refs/tags/v1.0.0; fi
    if [[ $scenario == tag-annotated ]]; then GITHUB_SHA=$annotation; fi
    if [[ $scenario == tag-nested ]]; then GITHUB_SHA=$nested; fi
    if [[ $scenario == wrong-sha ]]; then GITHUB_SHA=$other_commit; fi
    if [[ $scenario == bad-title ]]; then git checkout -q --detach "$other_commit"; GITHUB_SHA=$other_commit; fi
    if [[ $scenario == mismatch ]]; then GITHUB_REF=refs/tags/v1.0.1; fi
    if [[ $scenario == pr ]]; then GITHUB_EVENT_NAME=pull_request; fi
    bash "$root/scripts/publish.sh" v1.0.0 >log 2>&1 || status=$?
    if [[ $scenario == ok || $scenario == tag || $scenario == tag-annotated || $scenario == tag-nested ]]; then
        [[ $status == 0 ]] || { cat log; exit 1; }
        expected='check-release ref create download list-published ref edit ref download'
        case $scenario in
            ok) expected='check-release reserve ref create download list-published ref edit ref download' ;;
            tag-annotated) expected='check-release ref annotation create download list-published ref annotation edit ref annotation download' ;;
            tag-nested) expected='check-release ref annotation annotation create download list-published ref annotation annotation edit ref annotation annotation download' ;;
        esac
        test "$(paste -sd ' ' calls)" = "$expected"
    else
        [[ $status != 0 ]]
        if [[ $scenario == changed ]]; then
            test -d published
        elif [[ $scenario == moved-after-publish ]]; then
            grep -qx edit calls && test ! -d published
        elif grep -qx edit calls; then
            echo "Premature publish in $scenario" >&2
            exit 1
        fi
    fi
    if [[ $scenario == bad-title ]]; then git checkout -q --detach "$tested_commit"; fi
    echo "Release simulation $scenario passed"
done
