#!/usr/bin/env python3
"""Compare two local builds using an identical plain-domain GFW list.
Example: benchmark-geosite.py --before-bin ... --before-plugin ... --after-bin ...
  --after-plugin ... --list gfw.list --output results.json --rounds 10
Requires only Python stdlib. No external DNS or production files are used.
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
for option in ['before-bin','before-plugin','after-bin','after-plugin','list','output']:
    parser.add_argument('--'+option, required=True, type=pathlib.Path)
parser.add_argument('--rounds', type=int, default=10)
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
        conf.write_text(f'''bind 127.0.0.1:{dns_port}
server 127.0.0.1:9
cache-size 0
mdns-lookup no
dualstack-ip-selection no
address /health.home.arpa/192.0.2.98
geosite-dat gfw {data} 0
geosite-set bench gfw
domain-rules /geosite-set:bench/ -c none -a 192.0.2.99
plugin {plugin.resolve()}
smartdns-ui.ip http://127.0.0.1:{http_port}
smartdns-ui.user benchmark
smartdns-ui.password isolated-benchmark-only
data-dir {root}/db
log-file {root}/daemon.log
log-level error
''')
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
        def request(path, data):
            req = urllib.request.Request(f'http://127.0.0.1:{http_port}'+path, data=json.dumps(data).encode(), headers={'Content-Type':'application/json'}, method='POST' if path.endswith('login') else 'PUT')
            with opener.open(req, timeout=35) as response:
                assert response.status==200
                return response.read()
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
            result = {'idle_dns_ms':summary(idle),'idle_gfw_hit_ms':summary(idle_gfw),'startup_memory_kib':memory(process.pid),'scenarios':{}}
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
result={'list':{'path':str(args.list),'sha256':hashlib.sha256(args.list.read_bytes()).hexdigest(),'lines':len(base),'bytes':args.list.stat().st_size},
        'rounds':args.rounds,'units':'milliseconds; memory KiB',
        'build':'native Linux x86_64, C -O2, Rust dev, same host toolchain and flags; not a musl release-package benchmark',
        'before':run('before',args.before_bin,args.before_plugin),'after':run('after',args.after_bin,args.after_plugin)}
args.output.write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps(result,indent=2))
