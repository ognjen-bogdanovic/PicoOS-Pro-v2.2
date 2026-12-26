#!/usr/bin/env python3
"""Test server for big downloads: serves generated files without storing them.
  /gen<N>.bin   N bytes (suffix M = MiB) of deterministic data, Range/206 support
Port 8000 supports ranges, port 8001 always answers 200 (no ranges).
python3 gensrv.py --sha gen500M.bin   prints the sha256 of a generated file."""
import http.server, sys, re, threading, hashlib, random

BLOCK = 1 << 20
_rnd = random.Random(1234)
BASE = bytes(_rnd.getrandbits(8) for _ in range(BLOCK))


def size_of(name):
    m = re.match(r'gen(\d+)(M?)\.bin$', name)
    if not m:
        return None
    n = int(m.group(1))
    return n * BLOCK if m.group(2) else n


def block(k):
    return k.to_bytes(8, 'little') + BASE[8:]


def chunks(a, b):
    """bytes a..b inclusive"""
    while a <= b:
        k, o = divmod(a, BLOCK)
        take = min(BLOCK - o, b - a + 1)
        yield block(k)[o:o + take]
        a += take


class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.0'
    ranges = True

    def do_GET(self):
        name = self.path.split('?')[0].rsplit('/', 1)[-1]
        n = size_of(name)
        if n is None:
            self.send_error(404)
            return
        m = re.match(r'bytes=(\d+)-(\d*)', self.headers.get('Range', '')) if self.ranges else None
        if m:
            a = int(m.group(1))
            b = min(int(m.group(2)) if m.group(2) else n - 1, n - 1)
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {a}-{b}/{n}')
        else:
            a, b = 0, n - 1
            self.send_response(200)
        self.send_header('Content-Length', str(b - a + 1))
        self.send_header('Content-Type', 'application/octet-stream')
        self.end_headers()
        try:
            for c in chunks(a, b):
                self.wfile.write(c)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def log_message(self, f, *a):
        sys.stderr.write((f % a) + ' ' + self.headers.get('Range', '-') + '\n')
        sys.stderr.flush()


class P(H):
    ranges = False


if __name__ == '__main__':
    if len(sys.argv) > 2 and sys.argv[1] == '--sha':
        n = size_of(sys.argv[2])
        h = hashlib.sha256()
        for c in chunks(0, n - 1):
            h.update(c)
        print(h.hexdigest())
        sys.exit(0)
    s1 = http.server.ThreadingHTTPServer(('0.0.0.0', 8000), H)
    s2 = http.server.ThreadingHTTPServer(('0.0.0.0', 8001), P)
    threading.Thread(target=s2.serve_forever, daemon=True).start()
    s1.serve_forever()
