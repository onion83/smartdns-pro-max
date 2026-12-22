import argparse,pathlib,subprocess,tempfile,socket,struct,time,threading,json,http.cookiejar,urllib.request,statistics,os,random
parser=argparse.ArgumentParser(description='Local allocator matrix; binary names: system-c, jemalloc-c, system-rust.so, jemalloc-rust.so')
parser.add_argument('--artifacts-dir',type=pathlib.Path,required=True)
parser.add_argument('--rounds',type=int,default=3)
parser.add_argument('--examples',type=pathlib.Path,default=pathlib.Path(__file__).resolve().parents[1]/'examples/conf/smartdns.conf')
args=parser.parse_args()
R=args.artifacts_dir.resolve()
EX=args.examples.resolve()
def port():
 s=socket.socket();s.bind(('127.0.0.1',0));p=s.getsockname()[1];s.close();return p
def stats(x):
 x=sorted(x);return {'mean_ms':sum(x)/len(x),'median_ms':statistics.median(x),'p95_ms':x[int(.95*(len(x)-1))],'p99_ms':x[int(.99*(len(x)-1))]}
def mem(pid):
 d=pathlib.Path(f'/proc/{pid}/status').read_text().splitlines();return {k:int(next(x.split()[1] for x in d if x.startswith(k+':'))) for k in ['VmRSS','VmHWM']}
upstream_count=[0]
stop=threading.Event();up=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);up.bind(('127.0.0.1',0));up.settimeout(.2)
def upstream():
 while not stop.is_set():
  try:
   b,a=up.recvfrom(4096);upstream_count[0]+=1;end=12
   while b[end]:end+=1+b[end]
   q=b[12:end+5];answer=b[:2]+b'\x81\x80'+struct.pack('!HHHH',1,1,0,0)+q+b'\xc0\x0c'+struct.pack('!HHIH',1,1,300,4)+socket.inet_aton('192.0.2.123');up.sendto(answer,a)
  except socket.timeout:pass
thread=threading.Thread(target=upstream);thread.start();results=[]
try:
 combos=[('system','system'),('jemalloc','system'),('system','jemalloc'),('jemalloc','jemalloc')]
 for repeat in range(args.rounds):
  random.Random(repeat).shuffle(combos)
  for c,r in combos:
   with tempfile.TemporaryDirectory(dir=R) as t:
    root=pathlib.Path(t);dns,http_port=port(),port();binary=R/(c+'-c');plugin=R/(r+'-rust.so')
    # Preserve example policies, replace deployment paths/listeners and external sources.
    prefixes=('bind ','conf-file ','plugin ','data-dir ','log-file ','log-level ','cache-file ','cache-persist ','smartdns-ui.ip ','smartdns-ui.www-root ')
    conf='\n'.join(x for x in EX.read_text().splitlines() if not x.strip().startswith(prefixes))
    conf+=f'\nbind 127.0.0.1:{dns}\nserver 127.0.0.1:{up.getsockname()[1]}\nspeed-check-mode none\nmdns-lookup no\nlog-level error\nlog-file {root}/daemon.log\ndata-dir {root}/data\nplugin {plugin}\nsmartdns-ui.ip http://127.0.0.1:{http_port}\nsmartdns-ui.user bench\nsmartdns-ui.password isolated-benchmark\ncache-persist no\n'
    (root/'smartdns.conf').write_text(conf)
    p=subprocess.Popen([str(binary),'-f','-S','-p','-','-c',str(root/'smartdns.conf')],stdout=open(root/'stdout','w'),stderr=subprocess.STDOUT)
    opener=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
    def api(path,data=None):
     req=urllib.request.Request(f'http://127.0.0.1:{http_port}'+path,data=json.dumps(data).encode() if data is not None else None,headers={'Content-Type':'application/json'})
     with opener.open(req,timeout=30) as f:return f.read()
    try:
     deadline=time.monotonic()+30
     while True:
      try:api('/api/auth/login',{'username':'bench','password':'isolated-benchmark'});break
      except Exception:
       if p.poll() is not None or time.monotonic()>deadline:raise RuntimeError((root/'stdout').read_text())
       time.sleep(.1)
     initial=mem(p.pid)
     sock=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);sock.settimeout(3)
     def query(name):
      q=b''.join(bytes([len(x)])+x.encode() for x in name.split('.'))+b'\0';packet=struct.pack('!HHHHHH',42,256,1,0,0,0)+q+struct.pack('!HH',1,1);start=time.perf_counter();sock.sendto(packet,('127.0.0.1',dns));response=sock.recv(4096);assert socket.inet_aton('192.0.2.123') in response;return (time.perf_counter()-start)*1000
     cold=[query(f'cold-{i}.example') for i in range(6000)]
     hot_before=upstream_count[0]
     hot=[query(f'hot-{i%100}.example') for i in range(6000)]
     hot_upstream=upstream_count[0]-hot_before
     assert hot_upstream<=150,hot_upstream
     cache_entries=len(json.loads(api('/api/cache/domains'))['domains']);assert 100<=cache_entries<=512,cache_entries
     calls=[]
     for i in range(100):
      start=time.perf_counter();api('/api/cache/domains');calls.append((time.perf_counter()-start)*1000)
     loaded=mem(p.pid)
     req=urllib.request.Request(f'http://127.0.0.1:{http_port}/api/cache/flush',method='PUT')
     with opener.open(req,timeout=30) as f: assert f.status==200
     assert len(json.loads(api('/api/cache/domains'))['domains'])==0
     after_flush=mem(p.pid);time.sleep(12);idle=mem(p.pid)
     maps=pathlib.Path(f'/proc/{p.pid}/maps').read_text();assert ('libjemalloc.so.2' in maps)==(c=='jemalloc')
     row={'c':c,'rust':r,'repeat':repeat,'initial_kib':initial,'loaded_kib':loaded,'after_flush_kib':after_flush,'idle_12s_kib':idle,'cold':stats(cold),'hot':stats(hot),'api':stats(calls),'cache_entries':cache_entries,'hot_upstream':hot_upstream,'cold_queries':6000,'hot_queries':6000}
     results.append(row);(R/'results.json').write_text(json.dumps(results,indent=2));print(json.dumps(row),flush=True);sock.close()
    finally:
     p.terminate()
     try:p.wait(timeout=10)
     except subprocess.TimeoutExpired:p.kill();p.wait()
finally:stop.set();thread.join();up.close()
