#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ $(uname -m) == arm64 && $(uname -s) == Darwin ]]
[[ $# -le 1 ]]
if [[ $# == 1 ]]; then export CHARLESS_VERSION=$1; fi
version=$(bash scripts/version.sh)
# Pin the resolved version even under an outer make's variable overrides.
version_args=(CHARLESS_VERSION="$version" CHARLESS_STABLE= CHARLESS_RC= GITHUB_REF_TYPE= GITHUB_REF_NAME=)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
make -s "${version_args[@]}" CC=cc vm
app="$stage/root/Applications/Charless.app"
mkdir -p "$app/Contents/"{MacOS,Resources} "$stage/root/usr/local/bin" dist
cp playground/src-tauri/target/release/charless-desktop "$app/Contents/MacOS/Charless"
cp playground/src-tauri/icons/icon.icns playground/build/THIRD-PARTY-NOTICES.txt "$app/Contents/Resources/"
cp build/vm/63 "$stage/root/usr/local/bin/63"
cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>Charless</string>
  <key>CFBundleIdentifier</key><string>com.saku0512.charless</string>
  <key>CFBundleExecutable</key><string>Charless</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleIconFile</key><string>icon.icns</string>
  <key>CFBundleVersion</key><string>${version%%-*}</string>
  <key>CFBundleShortVersionString</key><string>${version%%-*}</string>
  <key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
plutil -lint "$app/Contents/Info.plist"
# Ad hoc signatures for arm64 code integrity. No Developer ID or notarization.
codesign --force --sign - "$app"
codesign --force --sign - "$stage/root/usr/local/bin/63"
name=Charless-macos-arm64.pkg
pkgbuild --analyze --root "$stage/root" "$stage/components.plist"
/usr/libexec/PlistBuddy -c 'Set :0:BundleIsRelocatable false' "$stage/components.plist"
pkgbuild --root "$stage/root" --install-location / --scripts desktop/macos-scripts --component-plist "$stage/components.plist" \
    --identifier com.saku0512.charless.installer --version "$version" "dist/$name"
(cd dist && shasum -a 256 "$name" > "$name.sha256")
