"""Offline Linux client -> Mihomo -> loopback Trojan fixture. Run from project root."""
import hashlib
import os
from pathlib import Path
import secrets
import shutil
import socket
import ssl
import subprocess
import tempfile


def serve(listener, context, password, marker, chained=False):
    conn, _ = listener.accept()
    conn.settimeout(6)
    with context.wrap_socket(conn, server_side=True) as tls, tls.makefile("rb") as stream:
        host = b"route.invalid"
        target = (b"\x01" + socket.inet_aton("192.0.2.51") + (1080).to_bytes(2, "big")
                  if chained else b"\x03" + bytes([len(host)]) + host + b"\x00\x50")
        expected = (hashlib.sha224(password.encode()).hexdigest().encode()
                    + b"\r\n\x01" + target + b"\r\n")
        if stream.read(len(expected)) != expected:
            raise RuntimeError("Trojan authentication or target mismatch")
        if chained:
            # Emulate the exit inside the authenticated subscription tunnel.
            assert stream.read(1) == b"\x05"
            assert 2 in stream.read(stream.read(1)[0])
            tls.sendall(b"\x05\x02")
            assert stream.read(1) == b"\x01"
            assert stream.read(stream.read(1)[0]) == b"0012"
            assert stream.read(stream.read(1)[0]) == b"a'bc: #42"
            tls.sendall(b"\x01\x00")
            assert stream.read(4) == b"\x05\x01\x00\x03"
            assert stream.read(stream.read(1)[0]) == b"www.example.com"
            assert stream.read(2) == b"\x00\x50"
            tls.sendall(b"\x05\x00\x00\x01" + bytes(6))
        if stream.readline(4096) != b"GET /probe HTTP/1.1\r\n":
            raise RuntimeError("Unexpected HTTP request")
        while stream.readline(4096) not in (b"", b"\r\n"):
            pass
        tls.sendall(b"HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                    + str(len(marker)).encode() + b"\r\n\r\n" + marker)


def check(root, listener, direct, bypass):
    core = shutil.which("mihomo") or Path.home() / ".local/share/freecat-linux/mihomo"
    data = root / "freecat-linux"
    data.mkdir()
    (data / "mihomo").symlink_to(Path(core).resolve(strict=True))
    cert, key = root / "cert.pem", root / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                    "-keyout", key, "-out", cert, "-days", "1", "-subj", "/CN=upstream.invalid",
                    "-addext", "subjectAltName=DNS:upstream.invalid"],
                   check=True, stderr=subprocess.DEVNULL)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(cert, key)
    password = secrets.token_hex(16)
    marker = secrets.token_hex(16).encode()
    listener.bind(("127.0.0.1", 0))
    listener.listen()
    listener.settimeout(8)
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = str(probe.getsockname()[1])
    for server in (direct, bypass):
        server.bind(("127.0.0.1", 0))
        server.listen()
        server.settimeout(6)
    (root / "fixture.yaml").write_text(f"""profile: {{store-selected: false}}
proxies:
  - {{name: first, type: reject}}
  - {{name: second, type: reject}}
  - name: '本地 🐈 #1'
    type: trojan
    server: 127.0.0.1
    port: {listener.getsockname()[1]}
    sni: upstream.invalid
    password: '{password}'
proxy-groups:
  - name: Route
    type: select
    proxies: [REJECT, DIRECT, first, second, '本地 🐈 #1']
rules: ['DST-PORT,{bypass.getsockname()[1]},DIRECT', 'MATCH,Route']
""", encoding="utf-8")
    env = {k: v for k, v in os.environ.items() if not k.lower().endswith("_proxy")}
    env.update(XDG_CONFIG_HOME=str(root), XDG_DATA_HOME=str(root),
               FREECAT_TEST_HOME=str(root), SSL_CERT_FILE=str(cert))
    with subprocess.Popen(["build/tests", "--local-route", port], env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as client:
        for line in client.stdout:
            if line.strip() == b"INSPECT":
                from contextlib import ExitStack
                with ExitStack() as stack:
                    streams = []
                    for server in (direct, bypass):
                        sock = stack.enter_context(socket.create_connection(("127.0.0.1", int(port)), 5))
                        target = "127.0.0.1:" + str(server.getsockname()[1])
                        sock.sendall(f"CONNECT {target} HTTP/1.1\r\nHost: {target}\r\n\r\n".encode())
                        assert b"200" in sock.recv(4096)
                        sock.sendall(b"data")
                        peer = stack.enter_context(server.accept()[0])
                        peer.settimeout(5)
                        assert peer.recv(4, socket.MSG_WAITALL) == b"data"
                        streams.append(peer)
                    client.stdin.write(b"inspect\n")
                    client.stdin.flush()
                    assert client.stdout.readline().strip() == b"CLOSED"
                    assert streams[0].recv(1) == b""
                    streams[1].sendall(b"x")
                    assert sock.recv(1) == b"x"
                    client.stdin.write(b"continue\n")
                    client.stdin.flush()
            if line.strip() == b"READY":
                break
        else:
            raise RuntimeError("Local client startup failed")
        for host in ("www.example.com", "route.invalid"):
            with subprocess.Popen(["curl", "-q", "-fsS", "--max-time", "10", "--noproxy", "",
                                   "-x", "http://127.0.0.1:" + port, f"http://{host}/probe"],
                                  env=env, stdout=subprocess.PIPE) as request:
                serve(listener, tls, password, marker, chained=host == "www.example.com")
                body, _ = request.communicate(timeout=12)
                if request.returncode or body != marker:
                    raise RuntimeError("Missing upstream response")
        client.communicate(b"done\n", timeout=10)
        if client.returncode:
            raise RuntimeError("Client failed to stop")
    print("Loopback Trojan route passed (TLS, target, HTTP 200, response marker)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp, socket.socket() as listener, socket.socket() as direct, socket.socket() as bypass:
        check(Path(tmp), listener, direct, bypass)
