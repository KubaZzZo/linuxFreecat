#!/bin/bash
# Inspect a freshly built local package and its corresponding-source assets.
set -euo pipefail
export LC_ALL=C
version=2.8.0
cd "${1:-dist/$version}"
arch=$(dpkg --print-architecture)
deb=freecat_${version}_$arch.deb
native=FreeCat-native-source-$version.tar.gz
test "$(dpkg-deb -f "$deb" Version)" = "$version"
name=Mihomo-v1.19.35-linux-$arch-source
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
for file in "$deb" "$native" "$name.tar.gz"; do
  test "$(sha256sum "$file")" = "$(cat "$file.sha256")"
done
dpkg-deb -x "$deb" "$work"
tar -xzf "$name.tar.gz" -C "$work"
tar -xzf "$native" -C "$work"
for file in usage.md reference.md; do
  cmp "$work/docs/$file" "$work/usr/share/doc/freecat/docs/$file"
done
if find "$work" \( -iname 'geoip.dat' -o -iname 'geoip.metadb' -o -iname 'geosite.dat' \
    -o -iname 'GeoLite2-ASN.mmdb' -o -iname 'ASN.mmdb' \) -print -quit | grep -q .; then
  echo 'Unexpected Geo database in release artifacts' >&2
  exit 1
fi
docs=$work/usr/share/doc/freecat/mihomo
for file in README COPYING NOTICES buildinfo binary.sha256; do
  cmp "$work/$name/$file" "$docs/$file"
done
grep -Fq "https://github.com/KubaZzZo/linuxFreecat/releases/download/v$version/$name.tar.gz" "$docs/README"
grep -Fq 'Version 3, 29 June 2007' "$docs/COPYING"
grep -Fq 'Copyright (c) 2016 xtaci' "$docs/NOTICES"
grep -Fq 'Iglou.eu' "$docs/NOTICES"
grep -Fq 'The Go Authors' "$docs/NOTICES"
(cd "$work/usr/lib/freecat" && sha256sum -c "$docs/binary.sha256")
cmp "$work/scripts/rebuild-mihomo.sh" "$work/$name/rebuild.sh"
for file in mihomo-source.sh mihomo-credits.txt mihomo-notices.py; do
  test -s "$work/scripts/$file"
done
cd "$work/$name"
sha256sum --quiet -c SHA256SUMS
# The offline rebuild must reject changed inputs before running the compiler.
printf 'changed' >> ca-certificates.crt
if bash rebuild.sh > "$work/tamper.log" 2>&1; then exit 1; fi
grep -q 'ca-certificates.crt: FAILED' "$work/tamper.log"
echo 'Package, source, notices and corruption checks passed'
