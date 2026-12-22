#!/usr/bin/env python3
"""Allocator comparison with all eleven examples/conf/geosite.conf sources.
Supply immutable local snapshots in --list-dir, --list <gfw.list>, four built
artifacts in --artifacts-dir and --output. The runtime barrier validates every
source and forces all rule sets to replay before sampling. --load-only measures
C configuration loading separately, without starting the Rust plugin.
"""
import argparse
import hashlib
import http.cookiejar
import json
import os
import pathlib
import socket
import statistics
import struct
import subprocess
import tempfile
import threading
import time
import urllib.error
import urllib.request

parser = argparse.ArgumentParser(description=__doc__)
for option in ['list','output','artifacts-dir','list-dir']:
    parser.add_argument('--'+option, required=True, type=pathlib.Path)
parser.add_argument('--rounds', type=int, default=5)
parser.add_argument('--repeats', type=int, default=3)
parser.add_argument('--load-only',action='store_true')
parser.add_argument('--config-template',type=pathlib.Path,default=pathlib.Path(__file__).resolve().parents[1]/'examples/benchmarks/allocator-geosite.conf.in')
args = parser.parse_args()
base = args.list.read_text().splitlines()
assert len(base) > 100
variants = {
    'unchanged': base,
    'add_100': base + [f'bench-add-{i}.example' for i in range(100)],
    'delete_100': base[100:],
    'replace_half': base[len(base)//2:] + [f'bench-replace-{i}.example' for i in range(len(base)//2)],
}

def port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1',0))
        return sock.getsockname()[1]

def summary(values):
    data = sorted(values)
    return {'count':len(data), 'median':statistics.median(data),
            'p95':data[min(len(data)-1, int(len(data)*.95))],
            'p99':data[min(len(data)-1, int(len(data)*.99))], 'max':max(data)} if data else None

def memory(pid):
    status = pathlib.Path(f'/proc/{pid}/status').read_text().splitlines()
    return {key:int(next(line.split()[1] for line in status if line.startswith(key+':'))) for key in ['VmRSS','VmHWM']}

def cpu(pid):
    stat = pathlib.Path(f'/proc/{pid}/stat').read_text().split()
    return sum(map(int, stat[13:15]))/os.sysconf('SC_CLK_TCK')

def run(label, binary, plugin):
    with tempfile.TemporaryDirectory(prefix='bench-'+label+'-', dir=args.output.parent) as directory:
        root = pathlib.Path(directory)
        dns_port, http_port = port(), port()
        data = root/'gfw.list'
        data.write_text('\n'.join(base)+'\n')
        conf = root/'smartdns.conf'
        conf.write_text(args.config_template.read_text().format(dns_port=dns_port,http_port=http_port,root=root,data=data,plugin=plugin.resolve(),list_dir=args.list_dir.resolve()))
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
        def request(path, data):
            req = urllib.request.Request(f'http://127.0.0.1:{http_port}'+path, data=json.dumps(data).encode(), headers={'Content-Type':'application/json'}, method='POST' if path.endswith('login') else 'PUT')
            with opener.open(req, timeout=35) as response:
                assert response.status==200
                return response.read()
        start = time.perf_counter()
        process = subprocess.Popen([str(binary.resolve()),'-f','-S','-c',str(conf),'-p','-'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic()+30
            while True:
                try:
                    request('/api/auth/login', {'username':'benchmark','password':'isolated-benchmark-only'})
                    break
                except (ConnectionError,urllib.error.URLError):
                    if process.poll() is not None or time.monotonic()>deadline:
                        raise RuntimeError(f'{label} failed to start: '+(root/'daemon.log').read_text())
                    time.sleep(.05)
            listener_ready_ms=(time.perf_counter()-start)*1000
            initial_load_memory_kib=memory(process.pid)
            with opener.open(f'http://127.0.0.1:{http_port}/api/config/geosite/list') as response:
                entries=json.load(response)['geosite_files']
            expected={p.stem for p in args.list_dir.glob('*.list')}
            assert {x['name'] for x in entries}==expected and len(expected)==11
            for tag in sorted(expected):
                text=(args.list_dir/(tag+'.list')).read_text()
                request('/api/config/geosite/file?tag='+tag, {'content':text})
            # A real change forces candidate construction and replay of all example sets.
            request('/api/config/geosite/file?tag=gfw',{'content':'\n'.join(base+['readiness.example'])+'\n'})
            request('/api/config/geosite/file?tag=gfw',{'content':'\n'.join(base)+'\n'})
            full_ready_ms=(time.perf_counter()-start)*1000
            time.sleep(.5)
            def query(domain='health.home.arpa', address='192.0.2.98'):
                qname = b''.join(bytes([len(x)])+x.encode() for x in domain.split('.'))+b'\0'
                packet = struct.pack('!HHHHHH',1234,256,1,0,0,0)+qname+struct.pack('!HH',1,1)
                started=time.perf_counter()
                with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
                    sock.settimeout(2)
                    sock.sendto(packet,('127.0.0.1',dns_port))
                    answer=sock.recv(4096)
                    assert socket.inet_aton(address) in answer
                return (time.perf_counter()-started)*1000
            first = next(x.strip().lstrip('+.') for x in base if x.strip() and not x.startswith('#')).removeprefix('*.')
            query(first,'192.0.2.99')
            idle = [query() for _ in range(200)]
            idle_gfw = [query(first, '192.0.2.99') for _ in range(200)]
            def save(lines):
                request('/api/config/geosite/file?tag=gfw', {'content':'\n'.join(lines)+'\n'})
            for _ in range(2): save(base)
            result = {'initial_load_memory_kib':initial_load_memory_kib,'listener_ready_ms':listener_ready_ms,'full_ready_ms':full_ready_ms,'sources_verified':len(expected),'idle_dns_ms':summary(idle),'idle_gfw_hit_ms':summary(idle_gfw),'startup_memory_kib':memory(process.pid),'scenarios':{}}
            for scenario, lines in variants.items():
                samples=[]
                latencies=[]
                failures=[]
                stop=threading.Event()
                def probe():
                    while not stop.is_set():
                        try: latencies.append(query())
                        except (OSError, AssertionError) as error: failures.append(type(error).__name__)
                        stop.wait(.005)
                probe_thread=threading.Thread(target=probe)
                probe_thread.start()
                cpu_before=cpu(process.pid)
                try:
                    for _ in range(args.rounds):
                        save(base)
                        started=time.perf_counter()
                        save(lines)
                        samples.append((time.perf_counter()-started)*1000)
                        # Always verify the update really took effect, not just HTTP status.
                        if scenario=='add_100': query('bench-add-99.example','192.0.2.99')
                        if scenario=='replace_half': query('bench-replace-0.example','192.0.2.99')
                finally:
                    stop.set();probe_thread.join(timeout=5)
                result['scenarios'][scenario]={'update_ms':summary(samples),'dns_during_updates_ms':summary(latencies),
                    'dns_failures':failures,'cpu_seconds_including_resets':cpu(process.pid)-cpu_before,'memory_kib':memory(process.pid)}
            save(base)
            result['final_memory_kib']=memory(process.pid)
            return result
        finally:
            process.terminate()
            try: process.wait(timeout=10)
            except subprocess.TimeoutExpired: process.kill();process.wait()

args.output.parent.mkdir(parents=True,exist_ok=True)
import random
if args.load_only:
    monitor=args.output.parent/'geosite-load-monitor'
    subprocess.run(['cc','-O2',str(pathlib.Path(__file__).with_name('benchmark-load-monitor.c')),'-o',str(monitor)],check=True)
    samples=[]
    for repeat in range(args.repeats):
        choices=['system','jemalloc']
        random.Random(repeat).shuffle(choices)
        for allocator in choices:
            with tempfile.TemporaryDirectory(prefix='load-only-',dir=args.output.parent) as directory:
                root=pathlib.Path(directory)
                conf=root/'smartdns.conf'
                conf.write_text(args.config_template.read_text().format(dns_port=port(),http_port=port(),root=root,data=args.list.resolve(),plugin=(args.artifacts_dir/'system-rust.so').resolve(),list_dir=args.list_dir.resolve()))
                with (root/'output').open('w') as log:
                    start=time.perf_counter()
                    process=subprocess.Popen([str(monitor),str(root/'peak-rss'),str((args.artifacts_dir/(allocator+'-c')).resolve()),'-t','-c',str(conf)],stdout=log,stderr=log)
                    _,status,usage=os.wait4(process.pid,0)
                    process.returncode=os.waitstatus_to_exitcode(status)
                    duration=(time.perf_counter()-start)*1000
                output=(root/'output').read_text()
                assert process.returncode==0 and 'configuration test is successful' in output and 'invalid geosite' not in output,output
                samples.append({'allocator':allocator,'repeat':repeat,'load_ms':duration,'peak_rss_kib':int((root/'peak-rss').read_text().strip()),'cpu_ms':(usage.ru_utime+usage.ru_stime)*1000})
    args.output.write_text(json.dumps(samples,indent=2)+'\n')
    print(json.dumps(samples,indent=2))
    raise SystemExit(0)
results=[]
combos=[('system','system'),('jemalloc','system'),('system','jemalloc'),('jemalloc','jemalloc')]
for repeat in range(args.repeats):
    random.Random(repeat).shuffle(combos)
    for c,r in combos:
        measured=run(c+'-'+r,args.artifacts_dir/(c+'-c'),args.artifacts_dir/(r+'-rust.so'))
        results.append({'c':c,'rust':r,'repeat':repeat,**measured})
        args.output.write_text(json.dumps(results,indent=2)+'\n')
        print(c,r,repeat,'sources',measured['sources_verified'],'ready_ms',round(measured['listener_ready_ms'],2),'peak_kib',measured['final_memory_kib']['VmHWM'],flush=True)
