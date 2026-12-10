import http.client, json, os, socket, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1',0));return s.getsockname()[1]
class Handler(BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(self,*a): pass
    def do_GET(self):
        try:
            if self.path=='/slow': time.sleep(.65)
            b=b'x'*(32*1024*1024) if self.path=='/stream' else (b'x'*(6*1024*1024) if self.path=='/big' else str(self.server.server_port).encode())
            if self.path=='/stream-truncated':
                self.send_response(200);self.send_header('Content-Length',str(32*1024*1024));self.send_header('Connection','close');self.end_headers();self.wfile.write(b'x'*100);self.close_connection=True;return
            self.send_response(200);self.send_header('Content-Length',str(len(b)));self.send_header('Connection','close');self.end_headers()
            if self.path=='/idle':
                self.wfile.write(b[:1]);self.wfile.flush();time.sleep(.65);self.wfile.write(b[1:])
            else:self.wfile.write(b)
        except (BrokenPipeError,ConnectionResetError):pass
class Backend(ThreadingHTTPServer):
    daemon_threads=True
    allow_reuse_address=True

def start_backend(port):
    s=Backend(('127.0.0.1',port),Handler);threading.Thread(target=s.serve_forever,kwargs={'poll_interval':.03},daemon=True).start();return s

def stop_backend(s):s.shutdown();s.server_close()
def req(port,path='/'):
    c=http.client.HTTPConnection('127.0.0.1',port,timeout=4)
    try:c.request('GET',path);r=c.getresponse();return r.status,r.read()
    finally:c.close()
def wait_for(f,timeout=5):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        try:
            if f():return
        except (OSError,http.client.HTTPException):pass
        time.sleep(.03)
    raise AssertionError('wait timeout')
def check(b,label):
    if not b:raise AssertionError(label)
    print('PASS',label,flush=True)
def main():
    exe=os.path.abspath(sys.argv[1]);a,b,gw,mp=[free_port() for _ in range(4)]
    assert len({a,b,gw,mp})==4
    sa,sb=start_backend(a),start_backend(b)
    with tempfile.TemporaryDirectory() as tmp:
        path=Path(tmp)/'config.json';log=Path(tmp)/'access.log'
        cfg={'listen':{'ip':'127.0.0.1','port':gw},'routes':[{'prefix':'/','cluster':'main'}],'clusters':[{'name':'main','servers':[{'ip':'127.0.0.1','port':a},{'ip':'127.0.0.1','port':b}]}],'health_check':{'enabled':True,'interval_seconds':.12,'timeout_seconds':.08,'unhealthy_threshold':2,'healthy_threshold':2},'timeouts':{'first_byte_seconds':.25,'read_idle_seconds':.25,'total_seconds':10,'downstream_write_seconds':5},'access_log':{'enabled':True,'path':str(log)},'metrics':{'enabled':True,'port':mp},'backpressure':{'stream_fixed_length':True,'max_stream_body_bytes':67108864}}
        path.write_text(json.dumps(cfg))
        def start():
            p=subprocess.Popen([exe,'--config',str(path)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=1:halt_on_error=1','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'})
            try:wait_for(lambda:req(mp,'/metrics')[0]==200)
            except Exception:stop(p);raise
            return p
        def stop(p):
            if p.poll() is None:p.terminate()
            try:output=p.communicate(timeout=6)[0].decode(errors='replace')
            except subprocess.TimeoutExpired:p.kill();output=p.communicate()[0].decode(errors='replace');raise AssertionError(output)
            check(p.returncode==0 and 'runtime error:' not in output and 'Sanitizer' not in output,'clean shutdown and sanitizer output')
        def metrics():return req(mp,'/metrics')[1].decode()
        def health(port,v):return f'gateway_upstream_healthy{{cluster="main",endpoint="127.0.0.1:{port}"}} {v}\n' in metrics()
        p=start()
        try:
            check({req(gw)[1] for _ in range(4)}=={str(a).encode(),str(b).encode()},'both healthy nodes selected')
            stop_backend(sa);sa=None;wait_for(lambda:health(a,0))
            check(all(req(gw)==(200,str(b).encode()) for _ in range(5)),'automatic ejection')
            sa=start_backend(a);wait_for(lambda:health(a,1))
            check({req(gw)[1] for _ in range(4)}=={str(a).encode(),str(b).encode()},'automatic recovery')
            check(req(gw,'/slow')[0]==504,'first-byte timeout')
            check(req(gw,'/idle')[0]==504,'read-idle timeout')
            # Read in small chunks after a brief pause, then verify all data.
            c=http.client.HTTPConnection('127.0.0.1',gw,timeout=5);c.request('GET','/big');time.sleep(.12);r=c.getresponse();n=0
            while True:
                block=r.read(8192)
                if not block:break
                assert block==b'x'*len(block);n+=len(block)
            c.close();check(r.status==200 and n==6*1024*1024,'6 MiB buffered response / slow initial reader')
            c=http.client.HTTPConnection('127.0.0.1',gw,timeout=8);c.request('GET','/stream');time.sleep(.45);r=c.getresponse();n=0
            while True:
                block=r.read(32768)
                if not block:break
                assert block==b'x'*len(block);n+=len(block)
            c.close();check(r.status==200 and n==32*1024*1024,'32 MiB streaming byte integrity')
            wait_for(lambda:any(line.startswith('gateway_backpressure_pauses_total ') and int(line.split()[-1])>0 for line in metrics().splitlines()))
            peak=int(next(line.split()[-1] for line in metrics().splitlines() if line.startswith('gateway_peak_pending_output_bytes ')))
            check(peak<=1048576,'stream paused and resumed / output queue <= 1 MiB')
            try:
                req(gw,'/stream-truncated');raise AssertionError('truncated stream unexpectedly complete')
            except (http.client.IncompleteRead,http.client.RemoteDisconnected,ConnectionResetError):check(True,'truncated stream closes, no second response')
            stop_backend(sa);sa=None;stop_backend(sb);sb=None;wait_for(lambda:health(a,0) and health(b,0));check(req(gw)[0]==503,'all unavailable -> 503')
            wait_for(lambda:'gateway_responses_total{status="503"} 1\n' in metrics());m=metrics();check('gateway_upstream_timeouts_total 2\n' in m and 'gateway_request_duration_seconds_bucket{le="+Inf"}' in m,'timeout counters and histogram')
            wait_for(lambda:log.exists() and 'first_byte_timeout' in log.read_text() and 'read_idle_timeout' in log.read_text());entries=[json.loads(x) for x in log.read_text().splitlines()];check(any(e['status']==504 and e['error_reason']=='read_idle_timeout' for e in entries) and any(e['upstream'] and e['status']==200 for e in entries),'structured access log')
        finally:stop(p)
        sa=start_backend(a);sb=start_backend(b)
        cfg['health_check']['enabled']=False;cfg['rate_limit']={'enabled':True,'rate':.01,'burst':2};path.write_text(json.dumps(cfg));p=start()
        try:
            check([req(gw)[0] for _ in range(4)]==[200,200,429,429],'global token bucket burst and 429')
            wait_for(lambda:'gateway_rate_limited_total 2\n' in metrics());check(True,'rate-limit counter')
        finally:stop(p);stop_backend(sa);stop_backend(sb)
if __name__=='__main__':main()
