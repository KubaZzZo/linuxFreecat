#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
arch=$(dpkg --print-architecture)
version=2.3.0
dir="dist/$version"
mkdir -p "$dir"
out="$dir/freecat_${version}_${arch}.deb"
stage=$(mktemp -d)
chmod 755 "$stage"
trap 'rm -rf -- "$stage"' EXIT
install -Dm755 build/freecat "$stage/usr/bin/freecat"
strip "$stage/usr/bin/freecat"
install -Dm644 assets/freecat.desktop "$stage/usr/share/applications/freecat.desktop"
install -Dm644 assets/freecat.svg "$stage/usr/share/icons/hicolor/scalable/apps/freecat.svg"
install -Dm644 README.md "$stage/usr/share/doc/freecat/README.md"
mkdir "$stage/DEBIAN"
cat > "$stage/DEBIAN/control" <<EOF
Package: freecat
Version: $version
Architecture: $arch
Maintainer: FreeCat Linux <local@localhost>
Section: net
Priority: optional
Depends: libssl3t64 | libssl3, fonts-noto-cjk, libayatana-appindicator3-1, libcairo2, libc6 (>= 2.38), libstdc++6 (>= 13.2), libgcc-s1, libgtk-3-0t64 | libgtk-3-0, libglib2.0-0t64 | libglib2.0-0 (>= 2.66), libcurl4t64 | libcurl4 (>= 7.85), libyaml-0-2, libjson-c5, libmaxminddb0, gzip, ca-certificates
Recommends: libcap2-bin
Description: Native GTK desktop client for FreeCat and Mihomo
EOF
dpkg-deb --root-owner-group -Zgzip --build "$stage" "$out"
dpkg-deb --contents "$out"
(cd "$dir" && sha256sum "${out##*/}" > "${out##*/}.sha256")
source="FreeCat-native-source-${version}.tar.gz"
tar czf "$dir/$source" Makefile README.md .gitignore src/*.hpp src/freecat.cpp tests/*.cpp tests/local-route.py tests/local-tun.py tests/inspect-profile.py tests/route-speed.py assets/freecat.desktop assets/freecat.svg scripts/package.sh scripts/test-wsl.sh docs/overview.png docs/dark.png
(cd "$dir" && sha256sum "$source" > "$source.sha256")
