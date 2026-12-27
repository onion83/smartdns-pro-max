#!/usr/bin/env python3
"""Real UDP DNS + local HTTP regression, offline; no external test dependencies."""
import concurrent.futures
import contextlib
import http.server
import os
import pathlib
import random
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
BIN = ROOT / 'src/smartdns'
checks = 0

def varint(n):
    out = bytearray()
    while n > 127:
        out.append((n & 127) | 128)
        n >>= 7
    return bytes(out + bytes([n]))
def blob(field, value):
    return varint(field * 8 + 2) + varint(len(value)) + value
def rule(kind, text, attrs=()):
    return b'\x08' + varint(kind) + blob(2, text.encode()) + b''.join(blob(3, blob(1, a.encode()) + b'\x10\x01') for a in attrs)
def group(tag, rules):
    return blob(1, blob(1, tag.encode()) + b''.join(blob(2, r) for r in rules))
def dataset(suffix='example.com', attr='cn'):
    return (group('google', [rule(2, suffix), rule(3, 'exact.test'), rule(0, 'apple'), rule(1, '^facebook[0-9]+\\.com$')])
            + group('steam', [rule(2, 'steam.test', [attr])])
            + group('microsoft', [rule(2, 'microsoft.test')])
            + group('baidu', [rule(2, 'baidu.test')]))
def expect(condition, detail):
    global checks
    assert condition, detail
    checks += 1

def skip_name(data, pos):
    while data[pos]:
        if data[pos] & 0xc0 == 0xc0:
            return pos + 2
        pos += 1 + data[pos]
    return pos + 1

def query(port, name, kind=1):
    ident = random.randrange(65536)
    wire = struct.pack('!6H', ident, 0x100, 1, 0, 0, 0) + b''.join(bytes([len(p)]) + p.encode() for p in name.split('.')) + b'\0' + struct.pack('!HH', kind, 1)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.settimeout(2)
        sock.sendto(wire, ('127.0.0.1', port))
        data, _ = sock.recvfrom(65535)
    head = struct.unpack('!6H', data[:12])
    assert head[0] == ident
    pos = skip_name(data, 12) + 4
    records = []
    for _ in range(head[3] + head[4] + head[5]):
        pos = skip_name(data, pos)
        typ, cls, ttl, length = struct.unpack('!HHIH', data[pos:pos + 10])
        pos += 10
        value = data[pos:pos + length]
        if typ == 1 and length == 4:
            value = socket.inet_ntoa(value)
        elif typ == 28 and length == 16:
            value = socket.inet_ntop(socket.AF_INET6, value)
        records.append((typ, ttl, value))
        pos += length
    return head[1] & 15, records

def addresses(response):
    return [r[2] for r in response[1] if r[0] in (1, 28)]

class Service:
    def __init__(self, folder, rules, binary=BIN, env=None):
        self.folder = pathlib.Path(folder)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.upstream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.upstream.bind(('127.0.0.1', 0))
        self.upstream.settimeout(.2)
        self.stop = threading.Event()
        def reply():
            while not self.stop.is_set():
                try:
                    packet, addr = self.upstream.recvfrom(65535)
                    response = packet[:2] + struct.pack('!5H', 0x8183, 1, 0, 0, 0) + packet[12:]
                    self.upstream.sendto(response, addr)
                except socket.timeout:
                    pass
        self.upstream_thread = threading.Thread(target=reply, daemon=True)
        self.upstream_thread.start()
        conf = self.folder / 'smartdns.conf'
        conf.write_text(f'''bind 127.0.0.1:{self.port}
cache-size 0
cache-persist no
speed-check-mode none
dualstack-ip-selection no
log-level debug
log-file {self.folder / 'smartdns.log'}
address /ready.test/192.0.2.254
server 127.0.0.1:{self.upstream.getsockname()[1]}
{rules}
''')
        self.output = open(self.folder / 'output.log', 'w+')
        self.process = subprocess.Popen([str(binary), '-f', '-S', '-c', str(conf), '-p', '-'],
                                        stdout=self.output, stderr=subprocess.STDOUT, env=env)
        for _ in range(100):
            if self.process.poll() is not None:
                self.output.seek(0)
                raise AssertionError(self.output.read())
            try:
                query(self.port, 'ready.test')
                break
            except (TimeoutError, ConnectionRefusedError):
                time.sleep(.05)
        else:
            raise AssertionError('DNS startup timeout')
    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
        try:
            self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise AssertionError('shutdown did not join workers')
        self.output.close()
        self.stop.set()
        self.upstream_thread.join()
        self.upstream.close()
        expect(self.process.returncode == 0, f'DNS exit {self.process.returncode}')
    def __enter__(self):
        return self
    def __exit__(self, *args):
        self.close()

def wait_for(predicate, label, timeout=18):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if predicate():
            return
        time.sleep(.15)
    raise AssertionError(label)

def syntax(folder, rules, good=False):
    path = folder / 'syntax.conf'
    path.write_text('server 127.0.0.1:9\n' + rules + '\n')
    rc = subprocess.run([str(BIN), '-t', '-c', str(path), '-p', '-'], capture_output=True, text=True, timeout=15)
    expect((rc.returncode == 0) == good, (rules, rc.returncode, rc.stdout, rc.stderr))

@contextlib.contextmanager
def http_source():
    class Handler(http.server.BaseHTTPRequestHandler):
        content = dataset()
        etag = '"v1"'
        requests = []
        def do_GET(self):
            type(self).requests.append(self.headers.get('If-None-Match'))
            if self.headers.get('If-None-Match') == self.etag:
                self.send_response(304)
                self.send_header('ETag', self.etag)
                self.end_headers()
                return
            self.send_response(200)
            self.send_header('Content-Length', str(len(self.content)))
            self.send_header('ETag', self.etag)
            self.end_headers()
            self.wfile.write(self.content)
        def log_message(self, *_):
            pass
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield f'http://127.0.0.1:{server.server_port}/geosite.dat', Handler
    finally:
        server.shutdown()
        server.server_close()
        thread.join()

def action_checks(root):
    folder = root / 'actions'; folder.mkdir()
    with Service(folder, """domain-rules /keyword:alias/ -cname target.test
domain-rules /keyword:skipalias/ -cname -
domain-rules /regexp:^skipalias/ -no-cache
address /target.test/192.0.2.40
domain-rules /keyword:six/ -a 2001:db8::40
domain-rules /keyword:inherit/ -a 192.0.2.41
group-begin child -inherit default
domain-rules /keyword:inherit/ -a 192.0.2.42
group-match -domain go.inherit.test
group-match -domain group.test
group-end
domain-rules /keyword:group/ -a 192.0.2.43 -g child
domain-rules /keyword:bothblock/ -a #
domain-rules /+.allow.bothblock.test/ -a 192.0.2.44
""") as service:
        for name, kind, ip in [('alias.test', 1, '192.0.2.40'), ('six.test', 28, '2001:db8::40'),
                               ('inherit.test', 1, '192.0.2.41'), ('go.inherit.test', 1, '192.0.2.42'),
                               ('group.test', 1, '192.0.2.43'), ('allow.bothblock.test', 1, '192.0.2.44')]:
            expect(addresses(query(service.port, name, kind)) == [ip], ('action/ownership', name))
        expect(not addresses(query(service.port, 'skipalias.test')), 'merged CNAME ignore survives higher unrelated flags')
        expect(any(r[0] == 6 for r in query(service.port, 'allow.bothblock.test', 28)[1]), 'IPv4 exception preserves IPv6 block')
        expect(not addresses(query(service.port, 'groupother.test')), '-g does not leak into default')

def geosite_order_checks(root):
    folder = root / 'rule-order'; folder.mkdir()
    dat = folder / 'geosite.dat'
    dat.write_bytes(b''.join(group(tag, [rule(2, domain)]) for tag, domain in [
        ('microsoft', 'microsoft.test'), ('apple', 'apple.com'),
        ('category-netdisk-cn', 'netdisk.test'), ('gfw', 'apple.com'),
        ('geolocation-!cn', 'apple.com')]))
    isp = 'domain-rules /geosite-db:microsoft,apple,category-netdisk-cn/ -a 192.0.2.11 -rule-name ISP\n'
    gfw = 'domain-rules /geosite-db:gfw,geolocation-!cn/ -a 192.0.2.12 -rule-name GFW\n'
    conf = folder / 'smartdns.conf'
    for ordered, name, address in [(isp + gfw, 'ISP', '192.0.2.11'),
                                   (gfw + isp, 'GFW', '192.0.2.12')]:
        conf.write_text(f'geosite-db {dat} 0\nserver 127.0.0.1:9\n' + ordered)
        result = subprocess.run([str(BIN), '-c', str(conf), '-p', '-', '--check-domain-rule', 'apple.com'],
                                capture_output=True, text=True, timeout=15)
        expect(result.returncode == 0 and f'apple.com -> [{name}]' in result.stdout and
               f'answer: {address}' in result.stdout, ('GeoSite declaration order', result.stdout, result.stderr))

def legacy_coexistence_checks(root):
    folder = root / 'legacy-coexistence'; folder.mkdir()
    cache = folder / 'cache'; cache.mkdir()
    lists = folder / 'lists'; lists.mkdir()
    example = (ROOT / 'examples/conf/geosite-list.conf').read_text().replace('/smartdns/data', str(cache))
    sources = re.findall(r'(?m)^geosite-dat (\S+) https?://\S+', example)
    expect(len(sources) == 11, 'example legacy GeoSite sources are included')
    for index, name in enumerate(sources):
        (lists / f'{name}.list').write_text('+.apple.com\n' if name == 'apple' else f'legacy-{index}.test\n')
    example = re.sub(r'(?m)^geosite-dat (\S+) https?://\S+',
                     lambda match: f'geosite-dat {match[1]} {lists / (match[1] + ".list")} 0', example)
    old = folder / 'probe.list'; old.write_text('old-one.test\n')
    dat = folder / 'geosite.dat'
    dat.write_bytes(group('apple', [rule(2, 'apple.com')]) + group('new', [rule(2, 'new-one.test')]))
    example += (f'\ngeosite-dat probe {old} 1\ngeosite-set probe-set probe\n'
                'domain-rules /geosite-set:probe-set/ -a 192.0.2.41\n'
                f'geosite-db {dat} 1\n'
                'domain-rules /geosite-db:apple/ -a 192.0.2.43 -rule-name BINARY-APPLE\n'
                'domain-rules /geosite-db:new/ -a 192.0.2.42 -rule-name NEW\n')
    adapted = folder / 'geosite.conf'; adapted.write_text(example)
    check_config = folder / 'check.conf'
    check_config.write_text(f'server 127.0.0.1:9\nconf-file {adapted}\n')
    checked = subprocess.run([str(BIN), '-c', str(check_config), '-p', '-', '--check-domain-rule', 'apple.com'],
                             capture_output=True, text=True, timeout=20)
    expect(checked.returncode == 0 and 'apple.com -> [drn-' in checked.stdout and
           'answer: 192.0.2.43' in checked.stdout,
           ('legacy ART name and binary address are merged by action', checked.stdout, checked.stderr))
    with Service(folder, f'conf-file {adapted}') as service:
        expect(addresses(query(service.port, 'old-one.test')) == ['192.0.2.41'], 'legacy rules load')
        expect(addresses(query(service.port, 'new-one.test')) == ['192.0.2.42'], 'binary rules load')
        old.write_text('old-two.test\n')
        wait_for(lambda: addresses(query(service.port, 'old-two.test')) == ['192.0.2.41'], 'legacy refresh')
        expect(addresses(query(service.port, 'new-one.test')) == ['192.0.2.42'], 'legacy refresh retains binary rules')
        dat.write_bytes(group('apple', [rule(2, 'apple.com')]) + group('new', [rule(2, 'new-two.test')]))
        wait_for(lambda: addresses(query(service.port, 'new-two.test')) == ['192.0.2.42'], 'binary refresh')
        expect(addresses(query(service.port, 'old-two.test')) == ['192.0.2.41'], 'binary refresh retains legacy rules')
        old.write_text('@@@ invalid legacy candidate\n')
        dat.write_bytes(b'invalid binary candidate')
        time.sleep(6)
        expect(addresses(query(service.port, 'old-two.test')) == ['192.0.2.41'], 'bad legacy candidate retains rules')
        expect(addresses(query(service.port, 'new-two.test')) == ['192.0.2.42'], 'bad binary candidate retains rules')


def main():
    with tempfile.TemporaryDirectory(prefix='smartdns-geosite-test-') as tmp:
        root = pathlib.Path(tmp)
        geosite_order_checks(root)
        legacy_coexistence_checks(root)
        manual = root / 'manual'; manual.mkdir()
        # Prove the manual matchers don't depend on a loaded or present extension.
        isolated = manual / 'smartdns'
        shutil.copy2(BIN, isolated)
        with Service(manual, '''domain-rules /keyword:apple/ -a 192.0.2.1
domain-rules /regexp:^myapple/ -a 192.0.2.2
domain-rules /+.myapple.test/ -a 192.0.2.3
domain-rules /*.sub.test/ -a 192.0.2.4
domain-rules /-.root.test/ -a 192.0.2.5
domain-rules /*-a.tail.test/ -a 192.0.2.6
domain-rules /keyword:block/ -a #
domain-rules /+.allow.block.test/ -a 192.0.2.7
domain-rules /keyword:deny/ -a 192.0.2.8
domain-rules /+.deny.test/ -a #
domain-rules /keyword:order/ -a 192.0.2.9
domain-rules /keyword:order.test/ -a 192.0.2.10
''', binary=isolated) as s:
            for name, ip in [('apple.test', '192.0.2.1'), ('MYAPPLE.OTHER', '192.0.2.2'), ('myapple.test', '192.0.2.3'), ('www.myapple.test', '192.0.2.3'), ('x.sub.test', '192.0.2.4'), ('root.test', '192.0.2.5'), ('foo-a.tail.test', '192.0.2.6'), ('allow.block.test', '192.0.2.7'), ('order.test', '192.0.2.10')]:
                expect(addresses(query(s.port, name)) == [ip], (name, query(s.port, name)))
            for name in ['sub.test', 'x.root.test', 'deny.test', 'block.test', 'foo-b.tail.test']:
                expect(not addresses(query(s.port, name)), name)
            expect(any(r[0] == 6 for r in query(s.port, 'block.test')[1]), 'SOA block')
        for text in ['domain-rules /regexp:^https?://example/ -a #', 'domain-rules /regexp:[/ -a #', 'domain-rules /keyword:/ -a #', 'domain-rules /keyword:a:b/ -a #', 'domain-rules /geosite-db:google/ -a #']:
            syntax(root, text)
        syntax(root, 'domain-rules /regexp:^facebook[0-9]+[.]com$/ -a #', good=True)
        action_checks(root)
        local = root / 'local'; local.mkdir()
        candidate_tmp = local / 'private-temp'; candidate_tmp.mkdir()
        candidate_env = dict(os.environ, TMPDIR=str(candidate_tmp))
        data = local / 'geosite.dat'; data.write_bytes(dataset())
        for invalid in ['google,', ',google', 'google,,baidu']:
            syntax(local, f'geosite-db {data} 0\ndomain-rules /geosite-db:{invalid}/ -a 192.0.2.25')
        missing = local / 'missing.conf'
        missing.write_text(f'geosite-db {data} 0\ndomain-rules /geosite-db:google,missing,baidu/ -a 192.0.2.25\n')
        checked = subprocess.run([str(BIN), '-t', '-c', str(missing), '-p', '-'], capture_output=True, text=True, timeout=15)
        expect(checked.returncode != 0 and 'unknown category: missing' in checked.stdout + checked.stderr,
               ('missing category must name the failed tag', checked.stdout, checked.stderr))
        config = f'''geosite-db {data} 1
domain-rules /geosite-db:google/ -a 192.0.2.20 -rr-ttl 123
domain-rules /geosite-db:google,microsoft,baidu/ -a 192.0.2.25
domain-rules /geosite-db:steam@cn/ -a 192.0.2.21
domain-rules /keyword:apple/ -a 192.0.2.22
domain-rules /regexp:^facebook/ -a 192.0.2.23
domain-rules /+.native.example.com/ -a 192.0.2.24
'''
        with Service(local, config, env=candidate_env) as s:
            expect(not list(candidate_tmp.iterdir()), 'custom TMPDIR startup candidate cleaned')
            invalid_env = dict(os.environ, TMPDIR=str(local / 'missing-temp'))
            invalid = subprocess.run([str(BIN), '-t', '-c', str(local / 'smartdns.conf'), '-p', '-'],
                                     capture_output=True, env=invalid_env, timeout=15)
            expect(invalid.returncode != 0, 'TMPDIR override is used for candidate files')
            for name, ip in [('example.com','192.0.2.20'), ('www.example.com','192.0.2.20'), ('exact.test','192.0.2.20'), ('microsoft.test','192.0.2.25'), ('baidu.test','192.0.2.25'), ('myapple.test','192.0.2.22'), ('facebook42.com','192.0.2.23'), ('steam.test','192.0.2.21'), ('native.example.com','192.0.2.24')]:
                expect(addresses(query(s.port, name)) == [ip], name)
            expect(any(r[1] == 123 for r in query(s.port, 'exact.test')[1]), 'GeoSite TTL action')
            with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
                results = list(pool.map(lambda _: addresses(query(s.port, 'example.com')), range(120)))
            expect(all(v == ['192.0.2.20'] for v in results), 'concurrent generation reads')
            data.write_bytes(dataset('updated.test'))
            wait_for(lambda: addresses(query(s.port, 'updated.test')) == ['192.0.2.20'], 'local refresh')
            expect(not list(candidate_tmp.iterdir()), 'custom TMPDIR refresh candidate cleaned')
            expect(not addresses(query(s.port, 'example.com')), 'deleted suffix stops matching')
            data.write_bytes(dataset('bad.test', 'us'))
            time.sleep(6)
            expect(addresses(query(s.port, 'updated.test')) == ['192.0.2.20'], 'removed attr keeps old runtime')
            data.write_bytes(b'bad protobuf')
            time.sleep(6)
            expect(addresses(query(s.port, 'updated.test')) == ['192.0.2.20'], 'malformed local keeps old runtime')
        with http_source() as (url, handler):
            remote = root / 'remote'; remote.mkdir()
            cache = remote / 'cache'; cache.mkdir()
            config = f'''geosite-updater -data-dir {cache} -http-timeout 2 -http-retry 0 -http-use-etag yes
geosite-db {url} 1
domain-rules /geosite-db:google/ -a 192.0.2.30
domain-rules /geosite-db:steam@cn/ -a 192.0.2.31
'''
            with Service(remote, config) as s:
                expect(addresses(query(s.port, 'example.com')) == ['192.0.2.30'], 'startup download')
                saved = (cache / 'geosite-db.dat').read_bytes()
                expect(saved == dataset(), 'binary bytes preserved')
                wait_for(lambda: '"v1"' in handler.requests, 'conditional ETag')
                handler.content = dataset('next.test', 'us'); handler.etag = '"bad-attr"'
                time.sleep(6)
                expect((cache / 'geosite-db.dat').read_bytes() == saved, 'rejected candidate retains cache')
                expect(addresses(query(s.port, 'example.com')) == ['192.0.2.30'], 'rejected candidate retains rules')
                handler.content = dataset('next.test'); handler.etag = '"v2"'
                wait_for(lambda: addresses(query(s.port, 'next.test')) == ['192.0.2.30'], 'URL generation switch')
                expect((cache / 'geosite-db.dat').read_bytes() == dataset('next.test'), 'successful candidate persisted')
                handler.content = b'corrupt'; handler.etag = '"bad"'
                time.sleep(6)
                expect((cache / 'geosite-db.dat').read_bytes() == dataset('next.test'), 'malformed URL retains cache')
                expect(addresses(query(s.port, 'next.test')) == ['192.0.2.30'], 'malformed URL retains rules')
        print(f'{checks} integration checks passed (real DNS, HTTP, concurrent reads, local/remote reload, rollback)')

if __name__ == '__main__':
    main()
