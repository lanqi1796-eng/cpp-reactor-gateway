#!/usr/bin/env python3
"""Isolated loopback benchmark. Raw output is authoritative; no fake metrics."""
import argparse, csv, datetime, hashlib, json, os, platform, re, resource, shutil, socket, statistics, subprocess, sys, time, urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent

def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]

def get(url):
    with urllib.request.urlopen(url, timeout=2) as r:
        return r.read()

def await_url(url, proc):
    for _ in range(100):
        if proc.poll() is not None:
            raise RuntimeError(f'process exited: {proc.returncode}')
        try:
            return get(url)
        except OSError:
            time.sleep(.05)
    raise RuntimeError(f'not ready: {url}')

def stop(proc):
    if proc and proc.poll() is None:
        proc.terminate()
        try: proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill(); proc.wait()

def proc_sample(pid):
    root = Path('/proc') / str(pid)
    try:
        stat = (root/'stat').read_text().rsplit(')',1)[1].split()
        rss = int(re.search(r'^VmRSS:\s+(\d+)', (root/'status').read_text(), re.M).group(1))
        return (int(stat[11])+int(stat[12]), rss, len(list((root/'fd').iterdir())))
    except (OSError, AttributeError, ValueError, IndexError):
        return None

def metric(text, name):
    m = re.search(r'^'+re.escape(name)+r'\s+(\d+)\s*$', text, re.M)
    return int(m.group(1)) if m else None

def parse_output(raw, tool):
    def val(pattern, cast=float):
        m = re.search(pattern, raw, re.M)
        return cast(m.group(1)) if m else None
    def latency(p):
        m = re.search(r'^\s*'+str(p)+r'%\s+([\d.]+)(us|ms|s|m)\s*$',raw,re.M)
        return float(m[1])*{'us':.001,'ms':1,'s':1000,'m':60000}[m[2]] if m else None
    if tool == 'wrk':
        m = re.search(r'Transfer/sec:\s*([\d.]+)\s*([KMGTP]?B)',raw)
        transfer = float(m[1])*1024**('B KB MB GB TB PB'.split().index(m[2])) if m else None
        errors = re.search(r'Socket errors: connect (\d+), read (\d+), write (\d+), timeout (\d+)',raw)
        # wrk's non-2xx/3xx count is NOT a count of all non-200 responses.
        return dict(qps=val(r'Requests/sec:\s*([\d.]+)'), transfer_bytes_s=transfer,
                    p50_ms=latency(50), p95_ms=latency(95), p99_ms=latency(99),
                    requests=val(r'^\s*(\d+) requests in',int), non_success=val(r'Non-2xx or 3xx responses:\s*(\d+)',int) or 0,
                    transport_errors=sum(map(int,errors.groups())) if errors else 0)
    return dict(qps=val(r'Requests per second:\s*([\d.]+)'), transfer_bytes_s=(lambda v: v*1024 if v is not None else None)(val(r'Transfer rate:\s*([\d.]+)')),
                p50_ms=val(r'^\s*50%\s+(\d+)'),p95_ms=val(r'^\s*95%\s+(\d+)'),p99_ms=val(r'^\s*99%\s+(\d+)'),
                requests=val(r'Complete requests:\s*(\d+)',int),non_success=val(r'Non-2xx responses:\s*(\d+)',int) or 0,
                transport_errors=val(r'Failed requests:\s*(\d+)',int))

def command(args, c, url, seconds):
    if args.tool=='wrk':
        return ['wrk','-t',str(min(args.threads,c)),'-c',str(c),'-d',f'{seconds}s','--timeout','3s','--latency','-H','Connection: close',url]
    return ['ab','-r','-s','3','-t',str(seconds),'-n','1000000','-c',str(c),url]

def run_case(args, name, binary, cap, c, repeat, dest):
    folder = dest/f'{name}-c{c}-r{repeat}'; folder.mkdir()
    backend = gateway = load = None
    with (folder/'backend.log').open('w+') as bl, (folder/'gateway.log').open('w') as gl:
        try:
            backend=subprocess.Popen([sys.executable,str(HERE/'backend.py'),'--body-bytes',str(args.body_bytes)],stdout=bl,stderr=subprocess.STDOUT)
            for _ in range(100):
                bl.seek(0); first=bl.readline().strip()
                if first.isdecimal(): break
                if backend.poll() is not None: raise RuntimeError('backend exited')
                time.sleep(.05)
            else: raise RuntimeError('backend not ready')
            bp=int(first); gp=free_port(); mp=free_port()
            while mp==gp: mp=free_port()
            url=f'http://127.0.0.1:{gp}/bench'; metrics=f'http://127.0.0.1:{mp}/metrics'
            cfg={'listen':{'ip':'127.0.0.1','port':gp},'routes':[{'prefix':'/bench','cluster':'bench'}],
                 'clusters':[{'name':'bench','servers':[{'ip':'127.0.0.1','port':bp}]}],
                 'rate_limit':{'enabled':False},'health_check':{'enabled':True},'access_log':{'enabled':args.access_log,'path':str(folder/'access.log')},'metrics':{'enabled':True,'port':mp}}
            if cap is not None: cfg['limits']={'max_clients':cap}
            config=folder/'gateway.json'; config.write_text(json.dumps(cfg,indent=2))
            gateway=subprocess.Popen([str(binary),'--config',str(config)],stdout=gl,stderr=subprocess.STDOUT)
            if await_url(url,gateway) != b'x'*args.body_bytes: raise RuntimeError('wrong response body')
            await_url(metrics,gateway)
            if args.warmup:
                with (folder/'warmup.txt').open('w') as f:
                    subprocess.run(command(args,min(c,16),url,args.warmup),stdout=f,stderr=subprocess.STDOUT,timeout=args.warmup+12)
            time.sleep(.15)
            before=get(metrics).decode(); (folder/'metrics-before.txt').write_text(before)
            cmd=command(args,c,url,args.duration); (folder/'command.json').write_text(json.dumps(cmd))
            samples=[]; start=time.monotonic(); base_g=proc_sample(gateway.pid); base_b=proc_sample(backend.pid)
            with (folder/'load.txt').open('w') as out:
                load=subprocess.Popen(cmd,stdout=out,stderr=subprocess.STDOUT)
                while load.poll() is None:
                    t=time.monotonic()-start; g=proc_sample(gateway.pid); b=proc_sample(backend.pid)
                    if g and b: samples.append((t,*g,*b))
                    if t>args.duration+15: raise RuntimeError('load generator exceeded timeout')
                    time.sleep(.1)
                elapsed=time.monotonic()-start
                g=proc_sample(gateway.pid); b=proc_sample(backend.pid)
                if g and b: samples.append((elapsed,*g,*b))
            time.sleep(.25)
            after=get(metrics).decode(); (folder/'metrics-after.txt').write_text(after)
            fields=['elapsed_s','gateway_ticks','gateway_rss_kib','gateway_fds','backend_ticks','backend_rss_kib','backend_fds']
            with (folder/'resources.csv').open('w',newline='') as f:
                w=csv.writer(f); w.writerow(fields); w.writerows(samples)
            raw=(folder/'load.txt').read_text(); result=parse_output(raw,args.tool)
            def delta(key):
                a,b=metric(after,key),metric(before,key)
                return a-b if a is not None and b is not None else None
            ticks=os.sysconf('SC_CLK_TCK')
            def cpu(idx,base):
                return round(100*(samples[-1][idx]-base[0])/ticks/samples[-1][0],2) if samples and base and samples[-1][0]>0 else None
            def peak(idx): return max((s[idx] for s in samples),default=None)
            result.update(variant=name,connections=c,repeat=repeat,tool=args.tool,max_clients=cap if cap is not None else 64,exit_code=load.returncode,
                          gateway_cpu_pct=cpu(1,base_g),gateway_peak_rss_kib=peak(2),gateway_peak_fds=peak(3),
                          backend_cpu_pct=cpu(4,base_b),backend_peak_rss_kib=peak(5),backend_peak_fds=peak(6),
                          gateway_200=delta('gateway_responses_total{status="200"}'),rejected_connections=delta('gateway_connections_rejected_total'),
                          gateway_aborted=delta('gateway_aborted_total'),gateway_fds_before=base_g[2] if base_g else None,
                          gateway_fds_after=(proc_sample(gateway.pid) or [None,None,None])[2])
            result['clean_run']=bool(load.returncode==0 and result['requests'] and result['qps'] is not None and result['non_success']==0 and result['transport_errors']==0 and result['rejected_connections'] in (0,None))
            return result
        finally:
            stop(load); stop(gateway); stop(backend)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--gateway',type=Path,required=True);p.add_argument('--baseline-gateway',type=Path)
    p.add_argument('--tool',choices=['wrk','ab'],default='wrk');p.add_argument('--connections',type=int,nargs='+',default=[16,64,128,256])
    p.add_argument('--duration',type=int,default=15);p.add_argument('--warmup',type=int,default=3);p.add_argument('--repeats',type=int,default=3)
    p.add_argument('--threads',type=int,default=2);p.add_argument('--max-clients',type=int,default=64);p.add_argument('--body-bytes',type=int,default=1024)
    p.add_argument('--access-log',action='store_true');p.add_argument('--output',type=Path,default=Path('benchmarks/results')/datetime.datetime.now().strftime('%Y%m%d-%H%M%S'))
    a=p.parse_args();a.output=a.output.resolve();a.gateway=a.gateway.resolve()
    if a.baseline_gateway:a.baseline_gateway=a.baseline_gateway.resolve()
    if not shutil.which(a.tool):p.error(f'{a.tool} missing; install it first')
    if min(a.connections)<1 or max(a.connections)>4096 or not 1<=a.max_clients<=4096 or min(a.duration,a.repeats,a.threads,a.body_bytes)<1 or a.warmup<0:p.error('invalid benchmark parameters')
    a.output.mkdir(parents=True,exist_ok=False)
    meta=dict(vars(a));meta={k:str(v) if isinstance(v,Path) else v for k,v in meta.items()}
    meta.update(platform=platform.platform(),cpu_count=os.cpu_count(),clock_ticks=os.sysconf('SC_CLK_TCK'),tool_path=shutil.which(a.tool),
                nofile_limit=resource.getrlimit(resource.RLIMIT_NOFILE), gateway_sha256=hashlib.sha256(a.gateway.read_bytes()).hexdigest())
    if a.baseline_gateway:meta['baseline_sha256']=hashlib.sha256(a.baseline_gateway.read_bytes()).hexdigest()
    for key,path in [('cpu_quota','/sys/fs/cgroup/cpu.max'),('local_port_range','/proc/sys/net/ipv4/ip_local_port_range'),('somaxconn','/proc/sys/net/core/somaxconn')]:
        try:meta[key]=Path(path).read_text().strip()
        except OSError:pass
    for key,cmd in [('tool_version',[a.tool,'-v' if a.tool=='wrk' else '-V']),('git_commit',['git','rev-parse','HEAD'])]:
        try:meta[key]=subprocess.run(cmd,capture_output=True,text=True,timeout=5).stdout.strip()
        except (OSError,subprocess.TimeoutExpired):pass
    (a.output/'environment.json').write_text(json.dumps(meta,indent=2))
    rows=[]
    for c in a.connections:
        for r in range(1,a.repeats+1):
            variants=[('candidate',a.gateway,a.max_clients)]
            if a.baseline_gateway:variants.insert(0,('baseline',a.baseline_gateway,None))
            if r%2==0:variants.reverse()
            for label,binary,cap in variants:
                row=run_case(a,label,binary,cap,c,r,a.output);rows.append(row)
                with (a.output/'summary.csv').open('w',newline='') as f:
                    w=csv.DictWriter(f,fieldnames=list(rows[0]));w.writeheader();w.writerows(rows)
                print(f'{label} c={c} r={r}: QPS={row["qps"]} clean={row["clean_run"]} errors={row["transport_errors"]}',flush=True)
    lines=['# Benchmark summary','',f'Tool: {a.tool}; fixed {a.body_bytes}-byte response; Connection: close; access_log={a.access_log}.','', '| Variant | Connections | Clean runs / all | Median QPS (clean only) | Median P99 ms (clean only) | Peak sampled RSS KiB | Peak sampled fd |','|---|---:|---:|---:|---:|---:|---:|']
    for label in sorted(set(r['variant'] for r in rows)):
        for c in a.connections:
            selected=[r for r in rows if r['variant']==label and r['connections']==c]; clean=[r for r in selected if r['clean_run']]
            def med(key):
                v=[r[key] for r in clean if r[key] is not None];return round(statistics.median(v),2) if v else 'N/A'
            def mx(key):return max((r[key] for r in selected if r[key] is not None),default='N/A')
            lines.append(f'| {label} | {c} | {len(clean)}/{len(selected)} | {med("qps")} | {med("p99_ms")} | {mx("gateway_peak_rss_kib")} | {mx("gateway_peak_fds")} |')
    lines+=['','CPU: 100% = one logical core; RSS/fd are sampled peaks, not exact maxima. AB uses HTTP/1.0 and integer-ms percentiles; do not compare to wrk numbers. The benchmark disables rate limiting only in temporary configs.','Raw outputs, metrics deltas and per-run resource CSVs are retained. Clean means no client-reported errors/non-success or observed admission rejects; end-of-window server aborts are reported separately. No clean runs => no publishable QPS.']
    (a.output/'REPORT.md').write_text('\n'.join(lines)+'\n')
    print(a.output/'REPORT.md')

if __name__=='__main__':main()
