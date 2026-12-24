#!/bin/sh
set -eu
arch=$(dpkg --print-architecture)
out="freecat_1.3.0_${arch}.deb"
stage=$(mktemp -d)
chmod 755 "$stage"
trap 'rm -rf -- "$stage"' EXIT
install -Dm755 freecat "$stage/usr/bin/freecat"
strip "$stage/usr/bin/freecat"
install -Dm644 freecat.desktop "$stage/usr/share/applications/freecat.desktop"
install -Dm644 freecat.svg "$stage/usr/share/icons/hicolor/scalable/apps/freecat.svg"
install -Dm644 README.md "$stage/usr/share/doc/freecat/README.md"
mkdir "$stage/DEBIAN"
cat > "$stage/DEBIAN/control" <<EOF
Package: freecat
Version: 1.3.0
Architecture: $arch
Maintainer: FreeCat Linux <local@localhost>
Section: net
Priority: optional
Depends: fonts-noto-cjk, libayatana-appindicator3-1, libcairo2, libc6 (>= 2.34), libstdc++6 (>= 13.1), libgcc-s1, libgtk-3-0t64 | libgtk-3-0, libglib2.0-0t64 | libglib2.0-0 (>= 2.66), libcurl4t64 | libcurl4 (>= 7.85), libyaml-0-2, libjson-c5, gzip, ca-certificates
Recommends: libcap2-bin
Description: Native GTK desktop client for FreeCat and Mihomo
EOF
dpkg-deb --root-owner-group -Zgzip --build "$stage" "$out"
dpkg-deb --contents "$out"
tar czf FreeCat-native-source.tar.gz Makefile *.hpp *.cpp freecat.desktop freecat.svg package.sh README.md
