"""Run after make freecat. No account, display or network required."""
import json
import subprocess
import tempfile
from pathlib import Path


def inspect(*args, data=b"", status=0):
    process = subprocess.run(
        ["./build/freecat", "--inspect-profile", *args],
        input=data, capture_output=True, timeout=10,
    )
    assert b"private" not in process.stdout + process.stderr
    assert process.returncode == status, process.stderr
    if status:
        assert not process.stdout and process.stderr
        return
    return json.loads(process.stdout)


sample = b"""\xef\xbb\xbfproxies:
  - {type: trojan, name: private, server: private, password: private, udp: true,
     skip-cert-verify: true, sni: &host private.example}
  - {type: private, udp: 'true', skip-cert-verify: false, sni: *host}
rules: ["PROCESS-NAME,private,DIRECT", "MATCH,DIRECT"]
mixed-port: 7892
port: 0
allow-lan: true
tun: {enable: true}
secret: private
"""
summary = inspect("-", data=sample)
assert summary == {
    "proxy_count": 2, "proxy_types": {"trojan": 1, "other": 1},
    "udp_proxy_count": 1, "skip_verify_count": 1, "sni_variant_count": 1,
    "rule_count": 2, "process_rule_count": 1,
    "listen": {"mixed-port": 7892, "port": 0, "socks-port": None, "allow-lan": True},
    "tun_enabled": True,
}
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "private.yaml"
    inspect(path, status=1)
    path.write_bytes(sample)
    assert inspect(path) == summary
    assert path.read_bytes() == sample

inspect(status=2)
for invalid in (b"", b"<html>private", b"proxies: [", b"proxies: private",
                b"port: private", b"port: 65536", sample + b"---\n{}",
                sample + b"secret: private", b" " * ((8 << 20) + 1)):
    inspect("-", data=invalid, status=1)
print("Offline profile checks passed")
