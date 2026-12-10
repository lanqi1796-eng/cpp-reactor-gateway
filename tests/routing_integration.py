#!/usr/bin/env python3
"""Loopback integration tests for Stage 3."""
import collections, concurrent.futures, copy, http.client, json, os, socket, subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def do_GET(self): self.reply()
    def do_HEAD(self): self.reply()
    def do_POST(self): self.reply()
    def reply(self):
        body = self.rfile.read(int(self.headers.get('Content-Length', '0')))
        if self.path.endswith('/slow'): time.sleep(1.8)
        result = json.dumps({'backend': self.server.identity, 'target': self.path, 'host': self.headers.get('Host'), 'body': body.decode()}).encode()
        try:
            self.send_response(200); self.send_header('Content-Length', str(len(result))); self.send_header('Connection', 'close'); self.end_headers()
            if self.command != 'HEAD': self.wfile.write(result)
        except (BrokenPipeError, ConnectionResetError): pass
    def log_message(self,*args): pass

def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1',0)); return s.getsockname()[1]

def request(port,path,method='GET',body=None):
    conn=http.client.HTTPConnection('127.0.0.1',port,timeout=5)
    try:
        conn.request(method,path,body=body); r=conn.getresponse(); return r.status,r.read()
    finally: conn.close()

def main():
    exe=os.path.abspath(sys.argv[1]); servers=[]; checks=0
    def check(v,msg):
        nonlocal checks
        if not v: raise AssertionError(msg)
        checks+=1
    try:
        for identity in ('A','B','admin','X','Y','Z'):
            s=ThreadingHTTPServer(('127.0.0.1',0),Handler);s.identity=identity;servers.append(s);threading.Thread(target=s.serve_forever,daemon=True).start()
        a,b,admin,x,y,z=[s.server_port for s in servers]; port=free_port(); dead=free_port()
        def ep(p,w=1,en=True): return {'ip':'127.0.0.1','port':p,'weight':w,'enabled':en}
        def cluster(name,es,strategy='round_robin'):return {'name':name,'strategy':strategy,'servers':es}
        config={'listen':{'ip':'127.0.0.1','port':port},'timeout_seconds':1,'routes':[{'prefix':p,'cluster':c} for p,c in [('/api/user','user'),('/api/user/admin','admin'),('/api/order','order'),('/off','off'),('/dead','dead')]],'clusters':[cluster('user',[ep(a),ep(b),ep(x,en=False)]),cluster('admin',[ep(admin)]),cluster('order',[ep(x,5),ep(y,3),ep(z,2)],'smooth_weighted_round_robin'),cluster('off',[ep(a,en=False)]),cluster('dead',[ep(dead)])]}
        with tempfile.TemporaryDirectory() as tmp:
            path=os.path.join(tmp,'config.json')
            def write(cfg):
                with open(path,'w') as f: json.dump(cfg,f)
            write(config)
            proc=subprocess.Popen([exe,'--config',path],stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
            try:
                deadline=time.monotonic()+5
                while True:
                    if proc.poll() is not None: raise RuntimeError('gateway exited early: '+proc.stderr.read())
                    try:
                        with socket.create_connection(('127.0.0.1',port),timeout=.1): break
                    except OSError:
                        if time.monotonic()>deadline: raise RuntimeError('gateway startup timed out')
                        time.sleep(.02)
                def get(p,method='GET',body=None):
                    status,data=request(port,p,method,body)
                    if status!=200:raise AssertionError((p,status,data))
                    return json.loads(data)
                seq=[get('/api/user')['backend'] for _ in range(6)];check(seq==['A','B']*3,'round robin sequence')
                check(get('/api/user/admin/list')['backend']=='admin','longest prefix')
                check(get('/api/user/admin?x=1')['target']=='/api/user/admin?x=1','query')
                r=get('/api/user/echo?q=a%2Fb','POST','payload');check(r['body']=='payload' and r['target']=='/api/user/echo?q=a%2Fb' and r['host']==f'127.0.0.1:{a}','POST target and host')
                seq2=[get('/api/order')['backend'] for _ in range(100)];check(seq2[0]=='X','independent state');counts=collections.Counter(seq2)
                check(counts=={'X':50,'Y':30,'Z':20},f'weighted 100: {counts}')
                check(get('/api/user')['backend']=='B','cluster independent')
                for p,expected in [('/api/user123',404),('/unknown',404),('/off',503),('/dead',502),('/api/user/../order',400),('/api/user/%2fadmin',400),('/api//user',400),('/api/user/%252e',400),('/api/user/slow',504)]:
                    check(request(port,p)[0]==expected,f'{p} -> {expected}')
                status,body=request(port,'/unknown','HEAD');check(status==404 and body==b'','HEAD error body empty')
                jobs=['/api/user','/api/order','/api/user/admin']*15
                with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool: results=list(pool.map(get,jobs))
                allowed={'/api/user':{'A','B'},'/api/order':{'X','Y','Z'},'/api/user/admin':{'admin'}}
                check(all(r['backend'] in allowed[p] for p,r in zip(jobs,results)),'45 concurrent transactions')
            finally:
                if proc.poll() is None: proc.terminate()
                out,err=proc.communicate(timeout=8)
                print(out,end='');print(err,end='',file=sys.stderr)
                if proc.returncode!=0 or any(s in err for s in ('AddressSanitizer','LeakSanitizer','runtime error:')):raise RuntimeError('gateway exit or sanitizer failure')
            check(True,'clean shutdown')
            def reject(change,label):
                c=copy.deepcopy(config);change(c);write(c)
                p=subprocess.run([exe,'--config',path],capture_output=True,text=True,timeout=5)
                check(p.returncode==1 and 'gateway:' in p.stderr and 'Sanitizer' not in p.stderr,label+': '+p.stderr)
            reject(lambda c:c['listen'].update(port=65536),'bad port')
            reject(lambda c:c['listen'].update(ip='bad'),'bad IP')
            reject(lambda c:c['routes'][0].update(cluster='missing'),'unknown cluster')
            reject(lambda c:c['routes'].append(dict(c['routes'][0])),'duplicate route')
            reject(lambda c:c['clusters'].append(copy.deepcopy(c['clusters'][0])),'duplicate cluster')
            reject(lambda c:c['clusters'][0].update(servers=[]),'empty servers')
            reject(lambda c:c['clusters'][0].update(strategy='random'),'unknown strategy')
            reject(lambda c:c['clusters'][0]['servers'][0].update(weight=0),'invalid weight')
            reject(lambda c:c['clusters'][0]['servers'][0].update(port=port),'self-loop')
            reject(lambda c:c['clusters'][0]['servers'][0].update(enabled='false'),'bad bool')
            reject(lambda c:c['clusters'][0]['servers'].append(dict(c['clusters'][0]['servers'][0])),'duplicate endpoint')
            reject(lambda c:c.update(timeout_seconds=0),'bad timeout')
            reject(lambda c:c.update(unexpected=1),'unknown field')
            with open(path,'w') as f:f.write('{"listen":')
            p=subprocess.run([exe,'--config',path],capture_output=True,text=True,timeout=5);check(p.returncode==1 and 'JSON parse failed' in p.stderr,'malformed JSON')
            write(config)
            with open(path,'a') as f:f.write(' garbage')
            p=subprocess.run([exe,'--config',path],capture_output=True,text=True,timeout=5);check(p.returncode==1,'trailing junk')
        print(f'{checks} routing integration checks passed; RR=3:3, SWRR={dict(counts)}')
    finally:
        for s in servers:s.shutdown();s.server_close()
if __name__=='__main__':main()
