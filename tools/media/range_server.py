#!/usr/bin/env python3
"""Small Range-capable static server for real-Browser QEMU validation."""
import http.server
import os
import re
import socketserver
import sys
import time
from pathlib import Path

ROOT = Path(sys.argv[1] if len(sys.argv) > 1 else "tests/media").resolve()
PORT = int(os.environ.get("PORT", "8000"))
LOG = os.environ.get("RANGE_LOG")


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        line = "%s %s" % (self.address_string(), fmt % args)
        print(line, flush=True)
        if LOG:
            with open(LOG, "a") as f:
                f.write("%.3f %s Range=%r\n" % (time.time(), line,
                                                self.headers.get("Range")))

    def do_GET(self):
        name = self.path.split("?", 1)[0].lstrip("/")
        if not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
            self.send_error(404)
            return
        path = ROOT / name
        if not path.is_file():
            self.send_error(404)
            return
        data = path.read_bytes()
        first, last = 0, len(data) - 1
        partial = False
        spec = self.headers.get("Range")
        if spec:
            match = re.fullmatch(r"bytes=(\d+)-(\d+)", spec)
            if not match:
                self.send_error(400)
                return
            first, last = map(int, match.groups())
            if first >= len(data) or last < first:
                self.send_response(416)
                self.send_header("Content-Range", "bytes */%d" % len(data))
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            last = min(last, len(data) - 1)
            partial = True
        body = data[first:last + 1]
        self.send_response(206 if partial else 200)
        self.send_header("Accept-Ranges", "bytes")
        if partial:
            self.send_header("Content-Range", "bytes %d-%d/%d" %
                             (first, last, len(data)))
        self.send_header("Content-Type", "video/mp4")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            self.wfile.write(body)
            if LOG:
                with open(LOG, "a") as f:
                    f.write("%.3f COMPLETE %s bytes=%d\n" % (time.time(), self.path, len(body)))
        except (BrokenPipeError, ConnectionResetError):
            if LOG:
                with open(LOG, "a") as f:
                    f.write("%.3f ABORT %s bytes=%d\n" % (time.time(), self.path, len(body)))


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


if __name__ == "__main__":
    with Server(("0.0.0.0", PORT), Handler) as server:
        print("serving %s on port %d" % (ROOT, PORT), flush=True)
        server.serve_forever()
