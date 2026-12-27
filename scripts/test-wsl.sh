#!/usr/bin/env bash
set +x
set -euo pipefail
umask 077
ulimit -c 0
cd "$(dirname "$0")/.."
unset FREECAT_ENDPOINT_SNAPSHOT http_proxy https_proxy all_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY
export no_proxy='*' NO_PROXY='*'
case "$*" in
  ''|--self-test|--cached|--trust-bundled|'--cached --trust-bundled'|'--cached --trust-bundled --strict'|'--session --trust-bundled --strict') ;;
  *) echo "用法：bash scripts/test-wsl.sh [--cached] [--trust-bundled] 或 (--session|--cached) --trust-bundled --strict 或 --self-test" >&2; exit 2 ;;
esac
if (( EUID == 0 )); then echo "请以普通 WSL 用户运行"; exit 2; fi
work=$(mktemp -d /tmp/freecat-test.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
trap 'exit 130' INT TERM HUP
echo "编译无界面测试程序…"
if ! pkg-config --exists gtk+-3.0 ayatana-appindicator3-0.1 cairo libcurl yaml-0.1 json-c libmaxminddb; then
  export SYS=${SYS:-$HOME/.cache/fc-dev/root/usr}
  if [[ ! -f $SYS/include/gtk-3.0/gtk/gtk.h ]]; then
    echo "缺少编译依赖，请按 README 的源码构建说明安装。" >&2
    exit 2
  fi
fi
make -s -f Makefile -f - OUT="$work/check" wsl-check <<'MAKE'
.PHONY: wsl-check
wsl-check:
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/wsl-check.cpp $(LDLIBS) -o $(OUT)
MAKE
cache=${XDG_DATA_HOME:-$HOME/.local/share}/freecat-linux
auth=${XDG_CONFIG_HOME:-$HOME/.config}/freecat-linux/auth.json
export HOME="$work" XDG_CONFIG_HOME="$work/config" XDG_DATA_HOME="$work/data"
data="$XDG_DATA_HOME/freecat-linux"
mkdir -p "$data"
for file in mihomo GeoIP.dat GeoSite.dat geoip.metadb ASN.mmdb; do
  if [[ -f "$cache/$file" ]]; then cp -- "$cache/$file" "$data/"; fi
done
cd "$work"
if [[ ${1:-} == --self-test ]]; then
  [[ -x $data/mihomo ]] || command -v mihomo >/dev/null || { echo "离线自检需要本地 Mihomo"; exit 2; }
  ./check --self-test
elif [[ ${1:-} == --cached || ${1:-} == --session ]]; then
  input="$cache/raw_sub.yaml"
  if [[ $1 == --session ]]; then input="$auth"; fi
  [[ -s "$input" ]] || { echo "缺少缓存订阅或登录会话"; exit 2; }
  ./check "$@" < "$input"
  if [[ ${3:-} == --strict ]]; then ./check --resume-verified; fi
else
  IFS= read -r -p '自由猫邮箱：' account </dev/tty
  IFS= read -rs -p '自由猫密码（不显示）：' password </dev/tty
  echo
  printf '%s\n' "$account" "$password" | ./check "$@"
fi
