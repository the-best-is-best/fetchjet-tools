import http.server
import os
import signal
import socket
import threading
import time
from pathlib import Path

root = Path(__file__).resolve().parent / "build"
payload = bytes(range(256)) * 128
requests = []


class Site(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        requests.append(self.path)
        if self.path == "/start":
            self.send_response(302)
            self.send_header("Location", "/file.bin")
            self.end_headers()
            return
        if self.path != "/file.bin":
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Disposition", "attachment; filename=file.bin")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


def run(target, request, expected, code):
    parent, child = socket.socketpair()
    path = str(root / target)
    pid = os.posix_spawn(path, [path], os.environ,
                         file_actions=[(os.POSIX_SPAWN_DUP2, child.fileno(), 3)])
    child.close()
    try:
        with parent:
            parent.settimeout(20)
            parent.sendall(request)
            reply = b""
            while len(reply) < len(expected):
                packet = parent.recv(2100)
                if not packet:
                    break
                reply += packet
            assert reply == expected, reply
        for _ in range(100):
            done, status = os.waitpid(pid, os.WNOHANG)
            if done:
                pid = None
                assert os.waitstatus_to_exitcode(status) == code, status
                return
            time.sleep(.05)
        raise TimeoutError(target)
    finally:
        if pid:
            os.kill(pid, signal.SIGKILL)
            os.waitpid(pid, 0)


ready = b"FJ1 READY tabs review\n"
with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_port}".encode()
    start = b"FJ1 " + base + b"/start\n"
    run("FetchJetBrowser", start, b"", 1)
    run("FetchJetBrowser", b"FJ2 https://fixture.example/\n", b"", 1)
    run("FetchJetBrowser", b"FJ1 https://fixture.example/\nFJ1 https://fixture.example/\n", b"", 1)
    run("FetchJetBrowser", b"FJ1 https://fixture.example/" + b"x"*2049 + b"\n", b"", 1)
    assert not requests
    run("fixture", start, ready + b"FJ1 OFFER " + base + b"/file.bin\n", 3)
    assert "/file.bin" in requests
    run("fixture", start, ready, 1)
    server.shutdown()
print("PASS production rejects loopback and oversize, tabs, switch, close, native redirect, attachment review, parent disconnect")
