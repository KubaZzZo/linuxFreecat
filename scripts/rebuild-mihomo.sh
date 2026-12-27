#!/bin/bash
# Runs inside an extracted corresponding-source archive on Linux.
set -euo pipefail
cd "$(dirname "$0")"
root=$PWD
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
sha256sum -c --quiet SHA256SUMS
tar -xzf toolchain.tar.gz --no-same-owner -C "$work"
cp -a source "$work/source"
cd "$work/source"
# Restore upstream VCS metadata without distributing any local .git files.
export GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null
git init -q --object-format=sha1
commit=$(git hash-object -t commit -w "$root/commit")
test "$commit" = af0c8cd6fe314e01cad8bb6bfbe3df717262a1a0
git add -f .
test "$(git write-tree)" = "$(sed -n '1s/^tree //p' "$root/commit")"
echo "$commit" > .git/shallow
git update-ref HEAD "$commit"
cp "$root/ca-certificates.crt" component/ca/
export PATH="$work/go/bin:$PATH" GOENV=off GOTOOLCHAIN=local GOWORK=off
export GOPATH="$work/modules" GOMODCACHE="$work/modules/pkg/mod" GOPROXY="file://$root/proxy"
export GOCACHE="$work/cache" CGO_ENABLED=0 GOOS=linux GOAMD64=v1 GOFLAGS=-modcacherw
unset GOROOT GOPRIVATE GONOPROXY GONOSUMDB GOEXPERIMENT GOARM64
export GOARCH=$(cat "$root/arch")
case "$GOARCH" in
  amd64) time='Sat Dec 12 09:31:07 UTC 2026' ;;
  arm64) time='Sat Dec 12 09:31:11 UTC 2026' ;;
  *) exit 1 ;;
esac
go build -mod=readonly -tags with_gvisor -trimpath \
  -ldflags "-extldflags --static -X 'github.com/metacubex/mihomo/constant.Version=v1.19.35' -X 'github.com/metacubex/mihomo/constant.BuildTime=$time' -w -s -buildid=" \
  -o "$root/mihomo" .
git diff --exit-code -- go.mod go.sum
cd "$root"
sha256sum -c binary.sha256
