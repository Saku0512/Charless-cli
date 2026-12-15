# Sourced by the stable and RC publishers in the downloaded artifact directory.
installers=(Charless-Setup.exe Charless-linux-amd64.deb Charless-linux-arm64.deb Charless-macos-arm64.pkg)
assets=()
patterns=()
for installer in "${installers[@]}"; do
    test -s "$installer"
    sha256sum "$installer" | cmp - "$installer.sha256"
    assets+=("$installer" "$installer.sha256")
    patterns+=(--pattern "$installer" --pattern "$installer.sha256")
done

verify_assets() {
    local asset
    gh release download "$tag" --dir "$1" "${patterns[@]}"
    for asset in "${assets[@]}"; do
        cmp "$asset" "$1/$asset"
    done
}
