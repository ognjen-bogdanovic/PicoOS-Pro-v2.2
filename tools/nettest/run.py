#!/usr/bin/env python3
"""Runs net/net.c against the real Linux TCP/IP stack.

Creates a TAP device inside a private network namespace, puts Linux on one
end (10.0.2.2, with DHCP, DNS and HTTP servers) and PicoOS's stack on the
other. Needs root. Run it as:  unshare -n python3 tools/nettest/run.py
"""
import os, sys, fcntl, struct, socket, threading, subprocess, http.server, socketserver

extra_servers = []
dhcpd_log = None

TUNSETIFF = 0x400454ca
fd = os.open('/dev/net/tun', os.O_RDWR)
fcntl.ioctl(fd, TUNSETIFF, struct.pack('16sH', b'pico0', 0x0002 | 0x1000) + b'\0' * 22)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
def sa(ip): return struct.pack('H2s4s8s', socket.AF_INET, b'\0\0', socket.inet_aton(ip), b'\0' * 8)
fcntl.ioctl(s, 0x8916, struct.pack('16s16s', b'pico0', sa('10.0.2.2')))
fcntl.ioctl(s, 0x891c, struct.pack('16s16s', b'pico0', sa('255.255.255.0')))
fl = struct.unpack('16sH14x', fcntl.ioctl(s, 0x8913, struct.pack('16sH14x', b'pico0', 0)))[1]
fcntl.ioctl(s, 0x8914, struct.pack('16sH14x', b'pico0', fl | 1 | 0x40))
# loopback up so local services behave
fl = struct.unpack('16sH14x', fcntl.ioctl(s, 0x8913, struct.pack('16sH14x', b'lo', 0)))[1]
fcntl.ioctl(s, 0x8914, struct.pack('16sH14x', b'lo', fl | 1))

# Secondary local addresses let the DNS fallback test use the same public
# resolver addresses as production without sending anything outside the
# private namespace.
def dns_alias(alias, ip):
    fcntl.ioctl(s, 0x8916, struct.pack('16s16s', alias, sa(ip)))
    fcntl.ioctl(s, 0x891c, struct.pack('16s16s', alias, sa('255.255.255.255')))

if os.environ.get('DNS_FALLBACK'):
    dns_alias(b'pico0:1', '1.1.1.1')
    dns_alias(b'pico0:2', '8.8.8.8')

def udp_server(port, handler, bind_ip='0.0.0.0'):
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    u.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    u.setsockopt(socket.SOL_SOCKET, 25, b'pico0')           # SO_BINDTODEVICE
    u.bind((bind_ip, port))
    def loop():
        while True:
            data, addr = u.recvfrom(2048)
            handler(u, data, addr)
    threading.Thread(target=loop, daemon=True).start()

lease_mode = os.environ.get('LEASE_TEST', '')
drop_renews = 3 if os.environ.get('FORCE_REBIND') else 0
nak_pending = lease_mode == 'nak'

def dhcp(u, d, addr):
    global drop_renews, nak_pending
    if len(d) < 240 or d[0] != 1: return
    mt = None; i = 240
    while i < len(d) and d[i] != 255:
        if d[i] == 0: i += 1; continue
        if i + 1 >= len(d): return
        if d[i] == 53 and d[i + 1]: mt = d[i + 2]
        i += 2 + d[i + 1]
    reply = 2 if mt == 1 else 5 if mt == 3 else None
    if reply is None: return
    renewing = mt == 3 and d[12:16] != b'\0' * 4
    if renewing:
        if lease_mode == 'expiry': return
        if drop_renews:
            drop_renews -= 1
            return
        if nak_pending:
            nak_pending = False
            reply = 6
    lease = int(os.environ.get('DHCP_LEASE', '3600'))
    t1 = max(1, lease // 3)
    t2 = max(t1 + 1, lease * 3 // 4)
    if t2 >= lease: t2 = lease - 1
    r = bytearray(240)
    r[0] = 2; r[1] = 1; r[2] = 6
    r[4:8] = d[4:8]; r[10:12] = d[10:12]
    r[16:20] = socket.inet_aton('10.0.2.15') if reply != 6 else b'\0' * 4
    r[20:24] = socket.inet_aton('10.0.2.2')
    r[28:34] = d[28:34]; r[236:240] = bytes.fromhex('63825363')
    opts = bytes([53, 1, reply, 54, 4]) + socket.inet_aton('10.0.2.2')
    if reply != 6:
        opts += bytes([51, 4]) + struct.pack('!I', lease) \
              + bytes([58, 4]) + struct.pack('!I', t1) \
              + bytes([59, 4]) + struct.pack('!I', t2) \
              + bytes([1, 4]) + socket.inet_aton('255.255.255.0') \
              + bytes([3, 4]) + socket.inet_aton('10.0.2.2') \
              + bytes([6, 4]) + socket.inet_aton('10.0.2.2')
    u.sendto(bytes(r) + opts + bytes([255]), ('255.255.255.255', 68))

ttl_queries = {}

def dns(u, d, addr):
    qend = 12
    while d[qend]: qend += 1 + d[qend]
    qend += 5
    name = b''; i = 12
    while d[i]: name += d[i + 1:i + 1 + d[i]] + b'.'; i += 1 + d[i]
    host = name.decode().rstrip('.')
    local = u.getsockname()[0]
    if os.environ.get('DNS_FALLBACK'):
        if host == 'silent.test': return
        if host == 'fallback.test' and local == '10.0.2.2': return
        if host == 'fallback2.test' and local in ('10.0.2.2', '1.1.1.1'): return
    ok = host.endswith('pico.test') or host in ('cname.test', 'fallback.test', 'fallback2.test',
                                                   'ttl.test', 'ttl0.test')
    hdr = d[:2] + (b'\x81\x80' if ok else b'\x81\x83') + d[4:6] + (b'\x00\x02' if host == 'cname.test' else b'\x00\x01' if ok else b'\x00\x00') + b'\x00\x00\x00\x00'
    owner = b'\xc0\x0c'
    ttl, answer_ip = 60, '10.0.2.2'
    if host in ('ttl.test', 'ttl0.test'):
        count = ttl_queries.get(host, 0)
        ttl_queries[host] = count + 1
        answer_ip = '10.0.2.2' if count == 0 else '10.0.2.3'
        ttl = 1 if host == 'ttl.test' else 0
    arec = owner + b'\x00\x01\x00\x01' + struct.pack('!I', ttl) + b'\x00\x04' + socket.inet_aton(answer_ip)
    target = b'\x04pico\x04test\x00'
    cname = owner + b'\x00\x05\x00\x01\x00\x00\x00\x3c' + len(target).to_bytes(2, 'big') + target
    # cname.test question ends at 28; its CNAME target starts at byte 40.
    cname_a = b'\xc0\x28' + arec[2:]
    ans = (cname + cname_a if host == 'cname.test' else arec) if ok else b''
    u.sendto(hdr + d[12:qend] + ans, addr)

# AUTONET deliberately leaves UDP/67 closed: PicoOS must fall back to
# passively learned ARP evidence instead of receiving a DHCP lease.
if not any(os.environ.get(x) for x in ('AUTONET', 'AUTONET_NONE', 'AUTONET_IPV4_ONLY', 'NOLINK')):
    if os.environ.get('REAL_DHCP'):
        import tempfile
        dd = tempfile.mkdtemp()
        cfg = os.path.join(dd, 'udhcpd.conf')
        dhcpd_log = os.path.join(dd, 'udhcpd.log')
        with open(cfg, 'w') as f:
            f.write('start 10.0.2.15\nend 10.0.2.15\ninterface pico0\n'
                    'max_leases 1\noption subnet 255.255.255.0\n'
                    'option router 10.0.2.2\noption dns 10.0.2.2\n'
                    'option lease 3600\nlease_file ' + os.path.join(dd, 'leases') + '\n')
        open(os.path.join(dd, 'leases'), 'a').close()
        lf = open(dhcpd_log, 'w')
        extra_servers.append(subprocess.Popen(['busybox', 'udhcpd', '-f', cfg],
                                              stdout=lf, stderr=subprocess.STDOUT))
        lf.close()
    else:
        udp_server(67, dhcp)
udp_server(53, dns, '10.0.2.2')
if os.environ.get('DNS_FALLBACK'):
    udp_server(53, dns, '1.1.1.1')
    udp_server(53, dns, '8.8.8.8')

class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def do_GET(self):
        range_header = self.headers.get('Range')
        if self.path == '/norange':
            body = bytes((i * 5 + 1) & 255 for i in range(4096))
            self.send_response(200); self.send_header('Content-Length', str(len(body))); self.send_header('Connection', 'close'); self.end_headers()
            try: self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError): pass
            return
        if range_header:
            body = bytes((i * 7 + 3) & 255 for i in range(300000)) if self.path == '/big' else b'hello, world\n'
            try:
                spec = range_header.removeprefix('bytes=')
                first_text, last_text = spec.split('-', 1)
                first, last = int(first_text), int(last_text)
                if first < 0 or last < first or first >= len(body): raise ValueError()
                last = min(last, len(body) - 1)
                part = body[first:last + 1]
                self.send_response(206)
                self.send_header('Content-Range', f'bytes {first}-{last}/{len(body)}')
                self.send_header('Content-Length', str(len(part)))
                self.send_header('Connection', 'close'); self.end_headers(); self.wfile.write(part)
            except (ValueError, BrokenPipeError, ConnectionResetError):
                try:
                    self.send_response(416); self.send_header('Content-Range', f'bytes */{len(body)}'); self.send_header('Content-Length', '0'); self.end_headers()
                except (BrokenPipeError, ConnectionResetError): pass
            return
        if self.path == '/hello':
            body = b'hello, world\n'
            self.send_response(200); self.send_header('Content-Length', str(len(body))); self.send_header('Connection', 'close'); self.end_headers(); self.wfile.write(body)
        elif self.path == '/big':
            body = bytes((i * 7 + 3) & 255 for i in range(300000))
            self.send_response(200); self.send_header('Content-Length', str(len(body))); self.send_header('Connection', 'close'); self.end_headers(); self.wfile.write(body)
        elif self.path == '/chunked':
            self.send_response(200); self.send_header('Transfer-Encoding', 'chunked'); self.send_header('Connection', 'close'); self.end_headers()
            for part in (b'abcdefghij', b'klmnopqrst', b'uvwxyz'):
                self.wfile.write(b'%x\r\n' % len(part) + part + b'\r\n')
            self.wfile.write(b'0\r\n\r\n')
        elif self.path == '/shortlength':
            self.send_response(200); self.send_header('Content-Length', '100'); self.send_header('Connection', 'close'); self.end_headers()
            self.wfile.write(b'too-short\n'); self.wfile.flush(); self.close_connection = True
        elif self.path == '/shortchunked':
            self.send_response(200); self.send_header('Transfer-Encoding', 'chunked'); self.send_header('Connection', 'close'); self.end_headers()
            self.wfile.write(b'1a\r\nabc'); self.wfile.flush(); self.close_connection = True
        elif self.path == '/longheader':
            body = b'long-header-ok\n'
            self.send_response(200)
            self.send_header('X-Filler', 'x' * 2500)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Connection', 'close'); self.end_headers(); self.wfile.write(body)
        elif self.path == '/longchunked':
            self.send_response(200)
            self.send_header('Transfer-Encoding', 'chunked')
            self.send_header('X-Filler', 'x' * 2500)
            self.send_header('Connection', 'close'); self.end_headers()
            for part in (b'long-', b'chunked-', b'ok\n'):
                self.wfile.write(b'%x\r\n' % len(part) + part + b'\r\n')
            self.wfile.write(b'0\r\n\r\n')
        elif self.path == '/redir':
            self.send_response(302); self.send_header('Location', '/hello'); self.send_header('Content-Length', '0'); self.send_header('Connection', 'close'); self.end_headers()
        else:
            self.send_response(404); self.send_header('Content-Length', '0'); self.end_headers()

class T(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True; allow_reuse_address = True
for port in (80, 8080):
    srv = T(('10.0.2.2', port), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()

# A response without Content-Length followed by a genuine TCP RST must not
# be mistaken for a clean FIN-delimited body.
def reset_server():
    rs = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    rs.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    rs.bind(('10.0.2.2', 8081)); rs.listen(4)
    while True:
        conn, _ = rs.accept()
        try:
            conn.settimeout(2)
            data = b''
            while b'\r\n\r\n' not in data and len(data) < 16384:
                part = conn.recv(2048)
                if not part: break
                data += part
            conn.sendall(b'HTTP/1.1 200 OK\r\nConnection: close\r\n\r\npartial')
            conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
        except OSError:
            pass
        finally:
            conn.close()
threading.Thread(target=reset_server, daemon=True).start()
if os.environ.get('DNS_FALLBACK'):
    srv = T(('1.1.1.1', 80), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()

import tempfile, time
work = tempfile.mkdtemp()
open(os.path.join(work, 'hello.txt'), 'wb').write(b'hello, world\n')
open(os.path.join(work, 'big.bin'), 'wb').write(bytes((i * 7 + 3) & 255 for i in range(300000)))
def sh(*a): subprocess.check_call(a, cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
sh('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', 'rsa.key', '-out', 'rsa.pem', '-days', '2', '-subj', '/CN=pico.test')
sh('openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-keyout', 'ec.key', '-out', 'ec.pem', '-days', '2', '-subj', '/CN=pico.test')
import ssl
def https_server(port, cert, key, cipher):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx.set_ciphers(cipher)
    ctx.load_cert_chain(os.path.join(work, cert), os.path.join(work, key))
    srv = T(('10.0.2.2', port), H)
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv
https_server(4433, 'rsa.pem', 'rsa.key', 'ECDHE-RSA-AES128-GCM-SHA256')
https_server(4434, 'ec.pem', 'ec.key', 'ECDHE-ECDSA-AES128-GCM-SHA256')
servers = [subprocess.Popen(['openssl', 's_server', '-accept', '10.0.2.2:4435', '-cert', 'rsa.pem', '-key', 'rsa.key', '-tls1_3', '-www'],
                            cwd=work, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)]
time.sleep(1.0)

# Emit genuine ARP requests from the Linux router.  There is still no DHCP
# server, so a successful download proves that passive configuration and the
# subsequently chosen address really work against Linux.
if os.environ.get('AUTONET'):
    mac = fcntl.ioctl(s, 0x8927, struct.pack('16sH14s', b'pico0', 0, b'\0' * 14))[18:24]  # SIOCGIFHWADDR
    arp_sock = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x0806))
    arp_sock.bind(('pico0', 0))
    arp = struct.pack('!HHBBH', 1, 0x0800, 6, 4, 1) + mac + socket.inet_aton('10.0.2.2') \
        + b'\0' * 6 + socket.inet_aton('10.0.2.44')
    frame = b'\xff' * 6 + mac + b'\x08\x06' + arp
    def announce_router():
        for _ in range(80):
            try: arp_sock.send(frame)
            except OSError: return
            time.sleep(0.20)
    threading.Thread(target=announce_router, daemon=True).start()

# Reproduce the reported failure mode: a private IPv4 peer is visible, but
# there is no ARP evidence that it is a router.  It must not become a gateway.
if os.environ.get('AUTONET_IPV4_ONLY'):
    mac = fcntl.ioctl(s, 0x8927, struct.pack('16sH14s', b'pico0', 0, b'\0' * 14))[18:24]
    raw = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x0800))
    raw.bind(('pico0', 0))
    udp = struct.pack('!HHHH', 50000, 50000, 12, 0) + b'peer'
    ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 20 + len(udp), 1, 0, 64, 17, 0,
                     socket.inet_aton('10.0.2.62'), socket.inet_aton('255.255.255.255'))
    def checksum(data):
        total = sum(struct.unpack('!10H', data))
        total = (total & 0xffff) + (total >> 16)
        return (~total) & 0xffff
    ip = ip[:10] + struct.pack('!H', checksum(ip)) + ip[12:]
    frame = b'\xff' * 6 + mac + b'\x08\x00' + ip + udp
    def announce_peer():
        for _ in range(80):
            try: raw.send(frame)
            except OSError: return
            time.sleep(0.20)
    threading.Thread(target=announce_peer, daemon=True).start()

if dhcpd_log and any(p.poll() is not None for p in extra_servers):
    print('udhcpd exited before the test:')
    print(open(dhcpd_log).read())
    sys.exit(2)

env = dict(os.environ, TAPFD=str(fd))
here = os.path.dirname(os.path.abspath(__file__))
test_bin = os.environ.get('NETTEST_BIN', os.path.join(here, '..', '..', 'build_host', 'nettest'))
test_timeout = int(os.environ.get('NETTEST_TIMEOUT', '240'))
rc = subprocess.call([test_bin], env=env, pass_fds=(fd,), timeout=test_timeout)
for sv in servers + extra_servers: sv.kill()
sys.exit(rc)
