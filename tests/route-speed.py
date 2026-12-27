"""Loopback Mihomo delay API fixture. No subscriptions or external requests."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import subprocess
import threading
import time


class Controller(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        name = self.path.split("/")[2]
        wait, delay = {"a-slow": (4.5, 0), "b-first": (.08, 90),
                       "c-fast": (.14, 40)}[name]
        time.sleep(wait)
        try:
            self.send_response(200 if delay else 504)
            self.end_headers()
            self.wfile.write(json.dumps({"delay": delay}).encode())
        except (BrokenPipeError, ConnectionResetError):
            pass


if __name__ == "__main__":
    with ThreadingHTTPServer(("127.0.0.1", 9090), Controller) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            for _ in range(3):
                ms = int(subprocess.check_output(["build/tests", "--route-speed"], timeout=8))
                print(f"Selected c-fast in {ms} ms", flush=True)
                assert ms < 1500, "waited too long for the unresponsive candidate"
        finally:
            server.shutdown()
