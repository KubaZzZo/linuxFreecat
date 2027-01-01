#!/bin/bash
# Assemble the exact sources for the pinned binary. Refuse publication on mismatch.
set -euo pipefail
arch=$1
binary=$(realpath "$2")
cache=$(realpath "$3")/corresponding
dist=$(realpath "$4")
docs=$5
version=$6
mkdir -p "$cache" "$docs"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
name="Mihomo-v1.19.35-linux-$arch-source"
bundle=$work/$name
mkdir "$bundle"
commit=af0c8cd6fe314e01cad8bb6bfbe3df717262a1a0
repo=https://github.com/MetaCubeX/mihomo
release=https://github.com/KubaZzZo/linuxFreecat/releases/download/v$version
case "$arch" in
  amd64) offset=55196960; asset=amd64-v1; id=869492416 ;;
  arm64) offset=50533376; asset=arm64; id=869492377 ;;
  *) exit 1 ;;
esac
case "$(uname -m)" in
  x86_64) host=amd64; toolhash=5f6de16dc47cd95898e6430f3128502d04328c84e07501369c0fc2f23b84bf16 ;;
  aarch64) host=arm64; toolhash=8160def77872378c0fe377d16e847c781d4e6d65397eff6b779c5c0e102a86ef ;;
  *) exit 1 ;;
esac
tool=go1.26.linux-$host.tar.gz
url=https://github.com/MetaCubeX/go/releases/download/build/$tool
if ! test -f "$cache/$tool"; then
  curl -fsSL --retry 2 --connect-timeout 15 --max-time 300 "$url" -o "$work/tool"
  echo "$toolhash  $work/tool" | sha256sum -c
  cp "$work/tool" "$cache/$tool"
fi
cp "$cache/$tool" "$bundle/toolchain.tar.gz"
echo "$toolhash  $bundle/toolchain.tar.gz" | sha256sum -c
tar xzf "$bundle/toolchain.tar.gz" --no-same-owner -C "$work"
if ! test -d "$cache/mihomo/.git"; then
  git clone --depth 1 --branch v1.19.35 "$repo.git" "$cache/mihomo"
fi
upstream() { git -C "$cache/mihomo" "$@"; }
test "$(upstream rev-parse 'refs/tags/v1.19.35^{commit}')" = "$commit"
upstream cat-file commit "$commit" > "$bundle/commit"
upstream archive --prefix=source/ "$commit" | tar xf - --no-same-owner -C "$bundle"
# CI replaces the tracked empty file immediately before go build.
dd if="$binary" of="$bundle/ca-certificates.crt" bs=1M iflag=skip_bytes,count_bytes \
  skip="$offset" count=167431 status=none
echo "27d413297de224e5934b43bc8232649295c8987ba71679f0259de8c665790698  $bundle/ca-certificates.crt" | sha256sum -c
echo "$arch" > "$bundle/arch"
sha256sum "$binary" | awk '{print $1 "  mihomo"}' > "$bundle/binary.sha256"
cp scripts/rebuild-mihomo.sh "$bundle/rebuild.sh"
"$work/go/bin/go" version -m "$binary" | sed '1s/^[^:]*:/mihomo:/' > "$bundle/buildinfo"
# Populate a private, empty module cache. Only source archives and module
# metadata are exported, never credentials or machine-specific Git state.
(
  cd "$bundle/source"
  unset GOROOT GOPRIVATE GONOPROXY GONOSUMDB GOEXPERIMENT GOARM64
  export GOENV=off GOWORK=off GOTOOLCHAIN=local GOARCH=$arch CGO_ENABLED=0 GOAMD64=v1
  export GOPATH="$work/modules" GOCACHE="$work/cache" GOMODCACHE="$work/modules/pkg/mod"
  "$work/go/bin/go" list -modcacherw -mod=readonly -deps -tags with_gvisor . > "$bundle/packages"
)
mkdir "$bundle/proxy"
(
  cd "$work/modules/pkg/mod/cache/download"
  find . -type f \( -name '*.mod' -o -name '*.info' -o -name '*.zip' \) \
    -exec cp --parents -t "$bundle/proxy" {} +
)
cp "$bundle/source/LICENSE" "$bundle/COPYING"
python3 scripts/mihomo-notices.py "$bundle" "$work/go" > "$bundle/NOTICES"
cat > "$bundle/README" <<EOF
FreeCat Linux $version bundles the unmodified MetaCubeX Mihomo v1.19.35 executable.
License: GNU GPL version 3 (COPYING). No warranty. See NOTICES for credits.
Binary: $repo/releases/download/v1.19.35/mihomo-linux-$asset-v1.19.35.gz
GitHub release 479349345, asset $id. See binary.sha256 for the decompressed hash.
Source: $repo/tree/$commit
Workflow: source/.github/workflows/build.yml (Update CA and Build core).
The original empty CA file is replaced for compilation by ca-certificates.crt,
the exact embedded public certificate bundle recovered from this release.
Go toolchain including source: $url (go1.26.12, Linux $host)
The proxy/ tree contains Go module sources verified against source/go.sum.
buildinfo records the linked modules and VCS metadata. See SHA256SUMS for inputs.

Complete corresponding source, free of charge on the same GitHub Release:
$release/$name.tar.gz
$release/$name.tar.gz.sha256
The same Mihomo v1.19.35 binary can also be rebuilt from the published source at
https://github.com/KubaZzZo/linuxFreecat/releases/tag/v2.5.0
Verify with sha256sum -c $name.tar.gz.sha256 and extract the archive.
On Linux $host with Git, Bash, GNU coreutils, sed, gzip and tar, enter the
extracted directory and run bash rebuild.sh. No network access is needed.
The script writes mihomo, targeting Linux $arch, and verifies its SHA-256.
To build a modified version, edit the temporary sources after the CA copy
in rebuild.sh and adjust the checksum checks for your changes.
EOF
(
  cd "$bundle"
  find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum > "$work/sums"
  cp "$work/sums" SHA256SUMS
)
tar --owner=0 --group=0 --numeric-owner -C "$work" -czf "$work/$name.tar.gz" "$name"
mkdir "$work/check"
tar xzf "$work/$name.tar.gz" -C "$work/check"
bash "$work/check/$name/rebuild.sh"
cmp "$binary" "$work/check/$name/mihomo"
install -m644 "$bundle"/{COPYING,NOTICES,README,buildinfo,binary.sha256} "$docs/"
install -m644 "$work/$name.tar.gz" "$dist/"
(cd "$dist" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
