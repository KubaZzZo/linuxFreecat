#!/bin/sh
set -eu
umask 022
cd "$(dirname "$0")/.."
arch=$(dpkg --print-architecture)
version=2.8.0
dir="dist/$version"
mkdir -p "$dir"
out="$dir/freecat_${version}_${arch}.deb"
stage=$(mktemp -d)
chmod 755 "$stage"
trap 'rm -rf -- "$stage"' EXIT
component_cache=${FREECAT_COMPONENTS_DIR:-build/package-components}
mkdir -p "$component_cache"
command -v sha256sum >/dev/null 2>&1 || { echo 'sha256sum is required to verify runtime components' >&2; exit 1; }
download() {
  url=$1
  dest=$2
  if command -v aria2c >/dev/null 2>&1; then
    aria2c --allow-overwrite=true --auto-file-renaming=false --continue=true --max-tries=3 \
      --retry-wait=2 --connect-timeout=15 --timeout=180 --file-allocation=none \
      --split=8 --max-connection-per-server=8 --min-split-size=1M \
      --summary-interval=0 --console-log-level=warn \
      --dir="$(dirname "$dest")" --out="$(basename "$dest")" "$url"
  elif command -v curl >/dev/null 2>&1; then
    curl --fail --location --retry 2 --connect-timeout 15 --max-time 180 --continue-at - "$url" --output "$dest"
  else
    echo 'aria2c or curl is required to bundle verified runtime components' >&2
    return 1
  fi
}

case "$arch" in
  amd64) mihomo_arch=amd64-v1
        mihomo_hash=9380a643f794c115f4ac25ee6a78267e88992290222dea2b3e3523ae5e622ccb ;;
  arm64) mihomo_arch=arm64
        mihomo_hash=c905e5b269be631c0b0335ea23e26693d168f01ffc6bedcd818f6e7fa86fcf94 ;;
  *) echo "unsupported Debian architecture for bundled Mihomo: $arch" >&2; exit 1 ;;
esac
mkdir -p "$stage/usr/lib/freecat"
kernel_gz="$component_cache/mihomo-linux-${mihomo_arch}-v1.19.35.gz"
kernel_url="https://github.com/MetaCubeX/mihomo/releases/download/v1.19.35/mihomo-linux-${mihomo_arch}-v1.19.35.gz"
if ! [ -f "$kernel_gz" ] || ! printf '%s  %s\n' "$mihomo_hash" "$kernel_gz" | sha256sum --check --status; then
  download "$kernel_url" "$kernel_gz"
fi
if ! printf '%s  %s\n' "$mihomo_hash" "$kernel_gz" | sha256sum --check --status; then
  rm -f "$kernel_gz" "$kernel_gz.aria2"
  download "$kernel_url" "$kernel_gz"
  printf '%s  %s\n' "$mihomo_hash" "$kernel_gz" | sha256sum --check --status || { echo 'bundled Mihomo archive checksum failed' >&2; exit 1; }
fi
gzip --decompress --stdout "$kernel_gz" > "$stage/usr/lib/freecat/mihomo"
chmod 755 "$stage/usr/lib/freecat/mihomo"

bash scripts/mihomo-source.sh "$arch" "$stage/usr/lib/freecat/mihomo" \
  "$component_cache" "$dir" "$stage/usr/share/doc/freecat/mihomo" "$version"

install -Dm755 build/freecat "$stage/usr/bin/freecat"
strip "$stage/usr/bin/freecat"
install -Dm644 assets/freecat.desktop "$stage/usr/share/applications/freecat.desktop"
install -Dm644 assets/freecat.svg "$stage/usr/share/icons/hicolor/scalable/apps/freecat.svg"
install -Dm644 README.md "$stage/usr/share/doc/freecat/README.md"
install -d "$stage/usr/share/doc/freecat/docs"
install -m644 docs/usage.md docs/reference.md docs/overview.png docs/dark.png "$stage/usr/share/doc/freecat/docs/"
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
tar --owner=0 --group=0 --numeric-owner -czf "$dir/$source" Makefile README.md .gitignore src/*.hpp src/freecat.cpp tests/*.cpp tests/local-route.py tests/local-tun.py tests/inspect-profile.py tests/route-speed.py tests/geo-bootstrap.py tests/package.sh assets/freecat.desktop assets/freecat.svg scripts/package.sh scripts/test-wsl.sh scripts/mihomo-source.sh scripts/rebuild-mihomo.sh scripts/mihomo-notices.py scripts/mihomo-credits.txt docs/usage.md docs/reference.md docs/overview.png docs/dark.png
(cd "$dir" && sha256sum "$source" > "$source.sha256")
