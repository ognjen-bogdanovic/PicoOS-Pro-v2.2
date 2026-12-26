import http.server, sys, os, re, threading
ROOT='/var/tmp/srv'
class H(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.0'
    ranges=True
    def do_GET(self):
        p=os.path.join(ROOT,os.path.basename(self.path.split('?')[0]))
        if not os.path.isfile(p): self.send_error(404); return
        data=open(p,'rb').read(); n=len(data)
        m=re.match(r'bytes=(\d+)-(\d*)',self.headers.get('Range','')) if self.ranges else None
        if m:
            a=int(m.group(1)); b=int(m.group(2)) if m.group(2) else n-1; b=min(b,n-1)
            self.send_response(206); self.send_header('Content-Range',f'bytes {a}-{b}/{n}')
            body=data[a:b+1]
        else:
            self.send_response(200); body=data
        self.send_header('Content-Length',str(len(body))); self.send_header('Content-Type','application/octet-stream'); self.end_headers()
        self.wfile.write(body)
    def log_message(self,f,*a): sys.stderr.write((f%a)+' '+self.headers.get('Range','-')+'\n'); sys.stderr.flush()
class P(H): ranges=False
s1=http.server.ThreadingHTTPServer(('0.0.0.0',8000),H)
s2=http.server.ThreadingHTTPServer(('0.0.0.0',8001),P)
threading.Thread(target=s2.serve_forever,daemon=True).start()
s1.serve_forever()
