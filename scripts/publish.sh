#!/usr/bin/env bash
# Run only with Windows-verified, signed files in the current directory.
set -euo pipefail
tag=$1
[[ $tag =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Expected vMAJOR.MINOR.PATCH' >&2; exit 1; }
exe=Charless-Setup.exe
sum=$exe.sha256
test -s "$exe"
sha256sum "$exe" | cmp - "$sum"

# Never publish somebody else's draft or replace an existing release.
if gh release view "$tag" >/dev/null 2>&1; then
    echo "Release $tag already exists. Check the existing assets and draft." >&2
    exit 1
fi
notes="Charless compiles numeric .63 programs. Charless-Setup.exe installs the Windows x64 compiler and adds it to your user PATH.

[Code signing policy](https://github.com/Saku0512/Charless-cli/blob/$tag/docs/code-signing.md)"
gh release create "$tag" --verify-tag --draft --generate-notes "$exe" "$sum" --notes "$notes"
verify_assets() {
    gh release download "$tag" --dir "$1" --pattern "$exe" --pattern "$sum"
    cmp "$exe" "$1/$exe"
    cmp "$sum" "$1/$sum"
}
verify_assets draft
gh release edit "$tag" --draft=false --tag "$tag" --verify-tag
verify_assets published
