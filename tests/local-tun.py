"""Exercise the real kernel in a new, disconnected Linux network namespace."""
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile


def query(kind):
    packet = bytes.fromhex("beef01000001000000000000") + b"\x05check\x07invalid\0\0\1\0\1"
    with socket.socket(socket.AF_INET, kind) as client:
        client.settimeout(5)
        client.connect(("198.51.100.53", 53))
        if kind == socket.SOCK_STREAM:
            client.sendall(struct.pack("!H", len(packet)) + packet)
            size, = struct.unpack("!H", client.recv(2, socket.MSG_WAITALL))
            reply = client.recv(size, socket.MSG_WAITALL)
        else:
            client.sendall(packet)
            reply = client.recv(4096)
        assert reply[:2] == packet[:2] and reply[3] & 15 == 0
        assert socket.inet_aton("192.0.2.55") in reply


def run(root):
    core = shutil.which("mihomo") or Path.home() / ".local/share/freecat-linux/mihomo"
    data = root / "freecat-linux"
    data.mkdir()
    (data / "mihomo").symlink_to(Path(core).resolve(strict=True))
    env = dict(os.environ, XDG_CONFIG_HOME=str(root), XDG_DATA_HOME=str(root),
               FREECAT_TEST_HOME=str(root))
    # unshare has already isolated the test before any ip command runs.
    for args in ("link set lo up", "link add testnet type dummy",
                 "addr add 192.0.2.1/24 dev testnet", "link set testnet up",
                 "route add default via 192.0.2.2"):
        subprocess.run(["ip", *args.split()], check=True)
    with subprocess.Popen(["build/tests", "--test-tun"], env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as client:
        try:
            if not any(line.strip() == b"TUN READY" for line in client.stdout):
                raise RuntimeError("TUN startup failed")
            assert len(socket.if_nameindex()) > 2
            query(socket.SOCK_DGRAM)
            query(socket.SOCK_STREAM)
        finally:
            client.communicate(b"done\n", timeout=15)
        assert client.returncode == 0
    assert len(socket.if_nameindex()) == 2
    print("TUN start, UDP/TCP DNS and teardown passed")


if __name__ == "__main__":
    import sys
    if len(sys.argv) == 1:
        subprocess.run(["unshare", "-Urn", sys.executable, __file__, "--isolated"],
                       env=dict(os.environ, FREECAT_PARENT_NET=os.readlink("/proc/self/ns/net")),
                       check=True, timeout=45)
    elif (sys.argv[1:] == ["--isolated"] and
          os.environ["FREECAT_PARENT_NET"] != os.readlink("/proc/self/ns/net") and
          socket.if_nameindex() == [(1, "lo")]):
        with tempfile.TemporaryDirectory() as tmp:
            run(Path(tmp))
    else:
        raise RuntimeError("Requires a fresh network namespace")
