#!/usr/bin/env python3
import json, pathlib, socket, subprocess, sys, tempfile, time, urllib.request

def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1',0));return s.getsockname()[1]

def wait_for(f):
    for _ in range(150):
        try:
            if f():return
        except OSError:pass
        time.sleep(.02)
    raise AssertionError('condition did not become true')

def test(binary):
    with tempfile.TemporaryDirectory() as d:
        p,m,b=port(),port(),port()
        while len({p,m,b})!=3:m,b=port(),port()
        config={'listen':{'ip':'127.0.0.1','port':p},'limits':{'max_clients':2},'metrics':{'enabled':True,'port':m},'routes':[{'prefix':'/','cluster':'a'}],'clusters':[{'name':'a','servers':[{'ip':'127.0.0.1','port':b}]}]}
        f=pathlib.Path(d)/'config.json';f.write_text(json.dumps(config))
        proc=subprocess.Popen([binary,'--config',str(f)],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        peers=[]
        def metrics():
            with urllib.request.urlopen(f'http://127.0.0.1:{m}/metrics',timeout=1) as r:return r.read().decode()
        def open_peer():
            s=socket.create_connection(('127.0.0.1',p),timeout=1);peers.append(s);return s
        try:
            wait_for(lambda:'gateway_active_connections 0\n' in metrics())
            a=open_peer();bb=open_peer();wait_for(lambda:'gateway_active_connections 2\n' in metrics())
            excess=open_peer();wait_for(lambda:'gateway_connections_rejected_total 1\n' in metrics())
            assert excess.recv(1)==b'', 'excess connection must close'
            a.close();wait_for(lambda:'gateway_active_connections 1\n' in metrics())
            open_peer();wait_for(lambda:'gateway_active_connections 2\n' in metrics())
            print('PASS configured connection capacity, rejection counter, released slot')
        finally:
            for s in peers:s.close()
            proc.terminate();out=proc.communicate(timeout=5)[0]
            assert proc.returncode==0 and 'AddressSanitizer' not in out and 'runtime error:' not in out,out
        for invalid in (0,4097,1.5):
            config['limits']['max_clients']=invalid;f.write_text(json.dumps(config))
            r=subprocess.run([binary,'--config',str(f)],capture_output=True,text=True,timeout=3)
            assert r.returncode!=0 and 'limits.max_clients' in r.stderr,r.stderr
        print('PASS invalid capacity config rejected')

if __name__=='__main__':test(sys.argv[1])
