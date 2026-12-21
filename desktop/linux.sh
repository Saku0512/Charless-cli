#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
arch=$(dpkg --print-architecture)
[[ $# -le 1 ]]
if [[ $# == 1 ]]; then export CHARLESS_VERSION=$1; fi
version=$(bash scripts/version.sh)
# Pin the resolved version even under an outer make's variable overrides.
version_args=(CHARLESS_VERSION="$version" CHARLESS_STABLE= CHARLESS_RC= GITHUB_REF_TYPE= GITHUB_REF_NAME=)
package_version=${version/-rc./~rc.}
package_version=${package_version/-dev/~dev}
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
mkdir -p dist "$stage/DEBIAN"
case $arch in
  amd64) make -s "${version_args[@]}" all; cli=63; extra=', gcc, libc6-dev' ;;
  arm64) make -s "${version_args[@]}" vm; cli=build/vm/63; extra='' ;;
  *) exit 1 ;;
esac
gui=playground/src-tauri/target/release/charless-desktop
install -Dm755 "$cli" "$stage/usr/bin/63"
install -Dm755 "$gui" "$stage/usr/bin/charless"
install -Dm644 playground/src-tauri/icons/icon.png "$stage/usr/share/icons/hicolor/512x512/apps/charless.png"
install -Dm644 desktop/charless.desktop "$stage/usr/share/applications/charless.desktop"
install -Dm644 playground/build/THIRD-PARTY-NOTICES.txt "$stage/usr/share/doc/charless/copyright"
deps=$(dpkg-shlibdeps -O -e"$gui" -e"$cli" | sed -n 's/^shlibs:Depends=//p')
test -n "$deps"
cat > "$stage/DEBIAN/control" <<CONTROL
Package: charless
Version: $package_version
Architecture: $arch
Section: devel
Priority: optional
Maintainer: Saku0512 <saku0512sec@gmail.com>
Depends: $deps$extra
Homepage: https://github.com/Saku0512/Charless-cli
Description: Charless desktop editor and 63 command-line tools
 Edit, save and run numeric .63 programs offline.
CONTROL
chmod 755 "$stage"
name="Charless-linux-$arch.deb"
dpkg-deb --root-owner-group --build "$stage" "dist/$name"
(cd dist && sha256sum "$name" > "$name.sha256")
