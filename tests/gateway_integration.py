#!/usr/bin/env python3
"""Local-only integration tests; uses a raw HTTP backend and the actual gateway executable."""
import concurrent.futures
import http.client
import os
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time

BINARY = bytes(range(256)) * (3 * 1024 * 1024 // 256)

class Backend(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

class Handler(socketserver.BaseRequestHandler):
    def handle(self):
        s = self.request
        s.settimeout(3)
        data = b""
        try:
            while b"\r\n\r\n" not in data:
                chunk = s.recv(65536)
                if not chunk:
                    return
                data += chunk
            head, body = data.split(b"\r\n\r\n", 1)
            method, target, _ = head.split(b"\r\n", 1)[0].split(b" ")
            headers = dict((k.lower(), v.strip()) for k,v in (line.split(b":", 1) for line in head.split(b"\r\n")[1:]))
            n = int(headers.get(b"content-length", b"0"))
            while len(body) < n:
                chunk = s.recv(65536)
                if not chunk:
                    return
                body += chunk
            path = target.split(b"?", 1)[0]
            if path == b"/slow":
                time.sleep(2.5)
            if path == b"/reset":
                s.sendall(b"HTTP/1.1 200 OK\r\n\r\npartial")
                s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii',1,0))
                return
            if path == b"/truncated":
                s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nab")
                return
            if path == b"/malformed":
                s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nxx")
                return
            if path == b"/oversized":
                s.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 8388609\r\n\r\n")
                return
            if path == b"/chunked":
                for part in [b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n",b"Trailer: X-Trailer\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\nConnection: X-Hop, close\r\nX-Hop: secret\r\n\r\n",b"5\r\nHello\r\n",b"6\r\n World\r\n0\r\nX-Trailer: yes\r\n\r\n"]:
                    s.sendall(part); time.sleep(.01)
                return
            if path == b"/eof":
                s.sendall(b"HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nEOF body")
                return
            if path == b"/204":
                s.sendall(b"HTTP/1.1 204 No Content\r\n\r\n");return
            if path == b"/304":
                s.sendall(b"HTTP/1.1 304 Not Modified\r\nContent-Length: 20\r\n\r\n");return
            if path == b"/interim":
                s.sendall(b"HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n")
            status = b"404 Not Found" if path == b"/404" else b"500 Internal Server Error" if path == b"/500" else b"200 OK"
            if path == b"/echo": result = body[:n]
            elif path == b"/binary": result = BINARY
            elif path == b"/headers": result = b"|".join([target,headers.get(b"host",b""),headers.get(b"connection",b""),headers.get(b"x-hop",b""),headers.get(b"via",b""),headers.get(b"x-forwarded-for",b"")])
            else: result = b"backend OK"
            s.sendall(b"HTTP/1.1 "+status+b"\r\nContent-Length: "+str(len(result)).encode()+b"\r\nConnection: close\r\n\r\n")
            if method != b"HEAD": s.sendall(result)
        except (OSError, ValueError):
            return

def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1",0)); return s.getsockname()[1]

def wait_ready(proc, port):
    deadline = time.monotonic()+5
    while time.monotonic()<deadline:
        if proc.poll() is not None: raise RuntimeError("gateway exited before ready")
        try:
            with socket.create_connection(("127.0.0.1",port),.2): return
        except OSError: time.sleep(.05)
    raise RuntimeError("gateway readiness timeout")

def request(port, path, method="GET", body=None, headers=None):
    c = http.client.HTTPConnection("127.0.0.1",port,timeout=5)
    try:
        c.request(method,path,body=body,headers=headers or {})
        r=c.getresponse();return r.status,r.getheaders(),r.read()
    finally: c.close()

def raw_request(port, data, half_close=False):
    with socket.create_connection(("127.0.0.1",port),3) as s:
        s.settimeout(12);s.sendall(data)
        if half_close: s.shutdown(socket.SHUT_WR)
        r=b""
        while True:
            try: chunk=s.recv(65536)
            except ConnectionResetError: break
            if not chunk: break
            r+=chunk
        return r

def check(label, condition):
    if not condition: raise AssertionError(label)
    print("[PASS]",label,flush=True)

def run_gateway(exe, backend_port, test):
    port=free_port()
    with tempfile.TemporaryFile(mode="w+b") as log:
        env=os.environ.copy();env["ASAN_OPTIONS"]="detect_leaks=1:halt_on_error=1";env["UBSAN_OPTIONS"]="halt_on_error=1:print_stacktrace=1"
        p=subprocess.Popen([exe,str(port),"127.0.0.1",str(backend_port),"1.0"],stdout=log,stderr=log,env=env)
        try:
            wait_ready(p,port);test(port,p)
        finally:
            if p.poll() is None: p.terminate()
            try: rc=p.wait(timeout=5)
            except subprocess.TimeoutExpired: p.kill();p.wait();raise
            log.seek(0);output=log.read().decode(errors="replace")
            if rc!=0 or "ERROR: AddressSanitizer" in output or "runtime error:" in output or "LeakSanitizer" in output:
                raise AssertionError(f"gateway exit={rc}\n{output}")
        check("graceful SIGTERM / clean sanitizer log", True)

def main():
    exe=os.path.abspath(sys.argv[1]);backend=Backend(("127.0.0.1",0),Handler);bp=backend.server_address[1]
    threading.Thread(target=backend.serve_forever,daemon=True).start()
    def cases(port,p):
        time.sleep(.1);baseline=len(os.listdir(f"/proc/{p.pid}/fd"))
        check("GET",request(port,"/")[::2]==(200,b"backend OK"))
        payload=b"hello\x00world\xff"*2000
        check("POST binary body",request(port,"/echo","POST",payload)[::2]==(200,payload))
        check("query / Host rewrite / hop fields / Via",request(port,"/headers?id=123",headers={"Connection":"X-Hop, keep-alive","X-Hop":"secret","X-Forwarded-For":"1.2.3.4"})[2]==f"/headers?id=123|127.0.0.1:{bp}|close||1.1 reactor-gateway|".encode())
        check("backend 404",request(port,"/404")[0]==404)
        check("backend 500",request(port,"/500")[0]==500)
        st,h,b=request(port,"/chunked");h=[(k.lower(),v) for k,v in h]
        check("chunked decode / duplicate Set-Cookie / hop field filtering",st==200 and b==b"Hello World" and ("content-length","11") in h and ("set-cookie","a=1") in h and ("set-cookie","b=2") in h and not any(k in {"transfer-encoding","trailer","x-hop"} for k,v in h))
        check("close-delimited",request(port,"/eof")[::2]==(200,b"EOF body"))
        st,h,b=request(port,"/","HEAD");check("HEAD",st==200 and not b and dict((k.lower(),v) for k,v in h)["content-length"]=="10")
        st,h,b=request(port,"/204");check("204",st==204 and not b and not any(k.lower()=="content-length" for k,v in h))
        st,h,b=request(port,"/304");check("304",st==304 and not b and dict((k.lower(),v) for k,v in h)["content-length"]=="20")
        check("103 then final response",request(port,"/interim")[::2]==(200,b"backend OK"))
        check("3 MiB binary response",request(port,"/binary")[::2]==(200,BINARY))
        check("truncated response -> 502",request(port,"/truncated")[0]==502)
        check("malformed response -> 502",request(port,"/malformed")[0]==502)
        check("oversized response -> 502",request(port,"/oversized")[0]==502)
        check("reset -> 502",request(port,"/reset")[0]==502)
        check("response timeout -> 504",request(port,"/slow")[0]==504)
        check("duplicate request CL -> 400",raw_request(port,b"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nx").startswith(b"HTTP/1.1 400"))
        check("request TE+CL -> 400",raw_request(port,b"POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\nContent-Length: 1\r\n\r\n").startswith(b"HTTP/1.1 400"))
        check("chunked request unsupported -> 501",raw_request(port,b"POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n").startswith(b"HTTP/1.1 501"))
        check("Expect early rejection -> 417",raw_request(port,b"POST /echo HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 5\r\n\r\n").startswith(b"HTTP/1.1 417"))
        check("oversized request -> 413",raw_request(port,b"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 1048577\r\n\r\n").startswith(b"HTTP/1.1 413"))
        check("unsupported method -> 405",request(port,"/","PUT")[0]==405)
        check("oversized header -> 431",raw_request(port,b"GET / HTTP/1.1\r\nHost: x\r\nX: "+b"a"*17000+b"\r\n\r\n").startswith(b"HTTP/1.1 431"))
        check("downstream half-close",raw_request(port,b"GET / HTTP/1.1\r\nHost: x\r\n\r\n",True).endswith(b"backend OK"))
        check("partial downstream request EOF -> 400",raw_request(port,b"GET / HTTP/1.1\r\nHost: x",True).startswith(b"HTTP/1.1 400"))
        # Client reset mid-transaction; this must not stop gateway or leak sockets.
        with socket.create_connection(("127.0.0.1",port),2) as s:
            s.sendall(b"GET /slow HTTP/1.1\r\nHost: x\r\n\r\n");time.sleep(.05)
            s.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,struct.pack('ii',1,0))
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            result=list(pool.map(lambda i:request(port,"/echo","POST",str(i).encode())[::2],range(40)))
        check("40 transactions / 8 concurrent workers",all(r==(200,str(i).encode()) for i,r in enumerate(result)))
        time.sleep(1.2)
        check("fd count returns to baseline",len(os.listdir(f"/proc/{p.pid}/fd"))==baseline)
        check("gateway survives all failures",request(port,"/")[0]==200)
    try: run_gateway(exe,bp,cases)
    finally: backend.shutdown();backend.server_close()
    # Hold a bound but non-listening socket, so connecting to it is refused.
    with socket.socket() as unavailable:
        unavailable.bind(("127.0.0.1",0))
        run_gateway(exe,unavailable.getsockname()[1],lambda port,p:check("upstream refusal -> 502",request(port,"/")[0]==502))

if __name__=="__main__": main()
