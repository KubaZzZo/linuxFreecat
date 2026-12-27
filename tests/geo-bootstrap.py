"""Offline integration test. Run with a local Mihomo binary and a Geo mirror."""
import asyncio
import collections
import hashlib
import os
from pathlib import Path
import shutil
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading

if __name__ == "__main__":
    os.execvp("unshare", ["unshare", "-Urnm", "--propagation", "private",
                          sys.executable, "-c",
                          "import runpy, sys; sys.argv.pop(0); runpy.run_path(sys.argv[0], run_name='isolated')",
                          *sys.argv])
if __name__ != "isolated":
    raise SystemExit("Run this script directly")
binary, mirror = map(Path, sys.argv[1:])
subprocess.run(["ip", "link", "set", "lo", "up"], check=True)
seen = collections.Counter()
files = {}
for name in ("geoip.dat", "geoip.metadb", "GeoLite2-ASN.mmdb", "geosite.dat"):
    files[name] = (mirror / name).read_bytes()
    files[name + ".sha256sum"] = hashlib.sha256(files[name]).hexdigest().encode()


class Mirror(socketserver.StreamRequestHandler):
    def handle(self):
        assert self.rfile.readline().startswith(b"CONNECT github.com:443 ")
        while self.rfile.readline().strip():
            pass
        self.connection.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
        with ctx.wrap_socket(self.connection, server_side=True) as tls:
            with tls.makefile("rb") as stream:
                path = stream.readline().split()[1].decode()
                assert path.startswith("/MetaCubeX/meta-rules-dat/releases/download/latest/")
                while stream.readline().strip():
                    pass
                name = path.split("/")[-1]
                data = files[name]
                seen[name] += 1
                tls.sendall(f"HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: {len(data)}\r\n\r\n".encode())
                tls.sendall(data)


async def trojan(reader, writer):
    expected = hashlib.sha224(b"fixture").hexdigest().encode() + b"\r\n\x01\x03\x0agithub.com\x01\xbb\r\n"
    assert await reader.readexactly(len(expected)) == expected
    # Relay the nested TLS stream to the same loopback HTTPS mirror.
    upstream, target = await asyncio.open_connection("127.0.0.1", 18082)
    target.write(b"CONNECT github.com:443 HTTP/1.1\r\n\r\n")
    await upstream.readuntil(b"\r\n\r\n")

    async def relay(src, dest):
        try:
            while chunk := await src.read(65536):
                dest.write(chunk)
                await dest.drain()
        finally:
            dest.close()

    await asyncio.gather(relay(reader, target), relay(upstream, writer), return_exceptions=True)


class BackupDNS(socketserver.DatagramRequestHandler):
    def handle(self):
        packet = self.rfile.read()
        end = packet.index(b"\x00", 12) + 5
        question = packet[12:end]
        answer = b""
        if question == b"\x06backup\x04test\0\0\1\0\1":
            answer = bytes.fromhex("c00c 0001 0001 0000001e 0004 7f000001")
        self.wfile.write(packet[:2] + b"\x81\x80\0\1\0" + bytes([bool(answer)]) +
                         bytes(4) + question + answer)


async def test_backup():
    async with await asyncio.start_server(trojan, "127.0.0.1", 18083, ssl=ctx):
        client = await asyncio.create_subprocess_exec("./build/tests", "--geo-backup")
        assert await asyncio.wait_for(client.wait(), 90) == 0


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "FREECAT_TEST_HOME", "HOME"):
        os.environ[key] = tmp
    os.environ["NO_PROXY"] = "*"
    os.environ.pop("FREECAT_ENDPOINT_SNAPSHOT", None)
    os.environ["PATH"] = str(root) + os.pathsep + os.environ["PATH"]
    (root / "mihomo").symlink_to(root / "freecat-linux/mihomo")
    data = root / "freecat-linux"
    data.mkdir()
    shutil.copy(binary, data / "mihomo")
    key, cert = root / "key", root / "cert"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                    "-subj", "/CN=github.com", "-addext", "subjectAltName=DNS:github.com",
                    "-keyout", key, "-out", cert, "-days", "1"], check=True, stderr=subprocess.DEVNULL)
    # Only the isolated test namespace sees this trust store.
    subprocess.run(["mount", "--bind", cert, "/etc/ssl/certs/ca-certificates.crt"], check=True)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    with socketserver.ThreadingTCPServer(("127.0.0.1", 18082), Mirror) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        subprocess.run(["./build/tests", "--geo-bootstrap"], check=True, timeout=60)
        assert seen == collections.Counter(files.keys()), seen
        seen.clear()
        resolver = root / "resolver"
        resolver.write_text("nameserver 127.0.0.1\n")
        subprocess.run(["mount", "--bind", resolver, "/etc/resolv.conf"], check=True)
        backup = root / "backup"
        backup.mkdir()
        for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "FREECAT_TEST_HOME", "HOME"):
            os.environ[key] = str(backup)
        with socketserver.UDPServer(("127.0.0.1", 53), BackupDNS) as dns:
            threading.Thread(target=dns.serve_forever, daemon=True).start()
            asyncio.run(test_backup())
            dns.shutdown()
        server.shutdown()
    assert seen == collections.Counter(files.keys()), seen
    print("Offline proxy fallback, TLS downloads and cache checks passed")
