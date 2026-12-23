#!/usr/bin/env python3
"""Exercise candidate validation and atomic updates through a real plugin.
Usage: python3 config_api.py /path/to/smartdns /path/to/libsmartdns_ui.so
All service state lives in a temporary workspace directory; no external services.
"""
import http.cookiejar
import http.server
import json
import os
import pathlib
import socket
import sqlite3
import struct
import threading
import concurrent.futures
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

binary, plugin = map(lambda value: str(pathlib.Path(value).resolve()), sys.argv[1:])
def free_port():
    with socket.socket() as listener:
        listener.bind(('127.0.0.1', 0))
        return listener.getsockname()[1]

with tempfile.TemporaryDirectory(prefix='config-api-', dir=os.environ.get('SMARTDNS_TEST_TMPDIR', str(pathlib.Path.cwd()))) as folder:
    root = pathlib.Path(folder)
    conf = root / 'conf'
    conf.mkdir()
    sub = conf / 'rules.conf'
    sub.write_text('# original\n')
    geosite = conf / 'local.list'
    geosite.write_text('example.org\n')
    outside = root / 'outside'
    outside.write_text('must remain untouched')
    (conf / 'escape.conf').symlink_to(outside)
    main = conf / 'smartdns.conf'
    port = free_port()
    dns_port = free_port()
    download_state = {'body': b'remote.example\n', 'status': 200, 'gate': None, 'retry_once': False}
    download_started = threading.Event()
    class SourceHandler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body, status, gate = download_state['body'], download_state['status'], download_state['gate']
            if download_state['retry_once']:
                status = 503
                download_state['retry_once'] = False
            download_started.set()
            if gate is not None:
                assert gate.wait(10)
            self.send_response(status)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        def log_message(self, *_args):
            pass
    source_server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), SourceHandler)
    source_thread = threading.Thread(target=source_server.serve_forever, daemon=True)
    source_thread.start()
    source_port = source_server.server_port
    cache_dir = root / 'geo-cache'
    cache_dir.mkdir()
    remote = cache_dir / f'127.0.0.1:{source_port}-domains.list'
    remote.write_text('remote.example\n')
    original = (f'bind 127.0.0.1:{dns_port}\nserver 127.0.0.1:9\ncache-size 0\nmdns-lookup no\ndualstack-ip-selection no\n'
                f'data-dir {root}/data\nlog-file {root}/smartdns.log\n'
                f'plugin {plugin}\nsmartdns-ui.ip http://127.0.0.1:{port}\n'
                'smartdns-ui.user reviewer\nsmartdns-ui.password local-test-password\n'
                f'smartdns-ui.log-dir {root}/query-log\n'
                f'conf-file rules.conf\ngeosite-updater 0 -data-dir {cache_dir} -http-retry 1 -http-retry-intval 1 -http-timeout 5\n'
                f'geosite-dat remote http://127.0.0.1:{source_port}/domains.list 0\n'
                f'geosite-set remote-set remote\ndomain-rules /geosite-set:remote-set/ -c none -a 192.0.2.43\n'
                f'geosite-dat local {geosite} 1\n'
                'geosite-set local-set local\ndomain-rules /geosite-set:local-set/ -c none -a 192.0.2.42\n')
    main.write_text(original)
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
    def request(path, method='GET', data=None):
        payload = json.dumps(data).encode() if data is not None else None
        req = urllib.request.Request(f'http://127.0.0.1:{port}'+path, data=payload, method=method, headers={'Content-Type':'application/json'})
        try:
            with opener.open(req, timeout=35) as response:
                return response.status, json.load(response)
        except urllib.error.HTTPError as error:
            return error.code, error.read().decode()
    def file_path(path):
        return '/api/config/file?' + urllib.parse.urlencode({'path':str(path)})
    with (root / 'process.log').open('w+') as log:
        process = subprocess.Popen([binary, '-f', '-S', '-p', '-', '-c', str(main)], stdout=log, stderr=log, env={**os.environ, 'NO_PROXY':'127.0.0.1,localhost', 'no_proxy':'127.0.0.1,localhost'})
        try:
            deadline = time.monotonic()+20
            while True:
                try:
                    status, _ = request('/api/auth/login', 'POST', {'username':'reviewer', 'password':'local-test-password'})
                    assert status == 200
                    break
                except (urllib.error.URLError, ConnectionError):
                    if process.poll() is not None or time.monotonic()>deadline:
                        log.seek(0)
                        raise RuntimeError(log.read())
                    time.sleep(0.1)
            assert request(file_path(outside))[0] >= 400
            assert request(file_path(conf/'escape.conf'), 'PUT', {'content':'changed'})[0] >= 400
            assert outside.read_text() == 'must remain untouched'
            assert request(file_path(sub), 'PUT', {'content':'invalid-option yes\n'})[0] >= 400
            assert sub.read_text() == '# original\n'
            assert request(file_path(sub), 'PUT', {'content':'# accepted\n'})[0] == 200
            assert sub.read_text() == '# accepted\n'
            assert request(file_path(sub), 'PUT', {'content':''})[0] == 200
            assert sub.read_text() == ''
            assert request(file_path(main), 'PUT', {'content':'invalid-option yes\n'})[0] >= 400
            assert main.read_text() == original
            assert request(file_path(main), 'PUT', {'content':original+'# saved\n'})[0] == 200
            assert main.read_text() == original+'# saved\n'
            assert request('/api/config/validate', 'POST')[1]['valid'] is True
            def pb_varint(number):
                result = bytearray()
                while number > 127:
                    result.append((number & 127) | 128)
                    number >>= 7
                return bytes(result + bytes([number]))
            def pb_field(number, value):
                return pb_varint(number * 8 + 2) + pb_varint(len(value)) + value
            dat = root / 'geosite.dat'
            dat.write_bytes(pb_field(1, pb_field(1, b'google') + pb_field(2, b'\x08\x02' + pb_field(2, b'google.test'))))
            invalid_candidate = original + f'geosite-db {dat} 0\ndomain-rules /geosite-db:google,missing/ -a 192.0.2.45\n'
            status, error = request(file_path(main), 'PUT', {'content':invalid_candidate})
            assert status >= 400 and 'unknown category: missing' in error, (status, error)
            assert main.read_text() == original+'# saved\n'
            assert request('/api/config/geosite/file?tag=local', 'PUT', {'content':'example.net\n'})[0] == 200
            assert geosite.read_text() == 'example.net\n'
            def dns_contains(domain, address):
                qname = b''.join(bytes([len(part)])+part.encode() for part in domain.split('.'))+b'\0'
                packet = struct.pack('!HHHHHH', 1234, 256, 1, 0, 0, 0)+qname+struct.pack('!HH',1,1)
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as dns:
                    dns.settimeout(2)
                    dns.sendto(packet, ('127.0.0.1', dns_port))
                    return socket.inet_aton(address) in dns.recv(4096)
            assert dns_contains('example.net', '192.0.2.42')
            for invalid in ['@@@ bad\n', 'example.org garbage\n', 'a'*5000, '<html>error</html>\n', 'x\0.example\n']:
                assert request('/api/config/geosite/file?tag=local', 'PUT', {'content': invalid})[0] >= 400
                assert geosite.read_text() == 'example.net\n'
                assert dns_contains('example.net', '192.0.2.42')
            assert request('/api/config/geosite/file?tag=local', 'PUT', {'content':''})[0] == 200
            assert geosite.read_text() == ''
            protected = root / 'protected'
            protected.write_text('unchanged')
            geosite.unlink()
            geosite.symlink_to(protected)
            assert request('/api/config/geosite/file?tag=local', 'PUT', {'content':'example.org\n'})[0] >= 400
            assert request('/api/config/geosite/file?tag=local')[0] >= 400
            assert protected.read_text() == 'unchanged'
            geosite.unlink()
            geosite.write_text('example.net\n')
            # Publication fails without replacing the file, even after candidate parsing.
            geosite.chmod(0o640)
            assert request('/api/config/geosite/file?tag=local', 'PUT', {'content':'example.net\nexample.org\n'})[0] == 200
            assert geosite.stat().st_mode & 0o777 == 0o640
            assert dns_contains('example.org', '192.0.2.42')
            assert request('/api/config/geosite/file?tag=local', 'PUT', {'content':''})[0] == 200
            assert geosite.read_text() == ''
            # Removed rules must not survive the empty-set commit (upstream is unreachable).
            try:
                assert not dns_contains('example.org', '192.0.2.42')
            except socket.timeout:
                pass
            # A fixed .new symlink must never be opened or truncated by downloads.
            new_target = root / 'do-not-truncate'
            new_target.write_text('protected')
            remote.with_name(remote.name+'.new').symlink_to(new_target)
            assert dns_contains('remote.example', '192.0.2.43')
            for body, status in [(b'',200),(b'<html>error</html>\n',200),(b'valid.example\n@@@\n',200),(b'unavailable',503)]:
                download_state.update(body=body, status=status)
                assert request('/api/config/geosite/download?tag=remote', 'POST')[0] >= 400
                assert remote.read_text() == 'remote.example\n'
                assert dns_contains('remote.example', '192.0.2.43')
            download_state.update(body=b'updated.example\n', status=200)
            assert request('/api/config/geosite/download?tag=remote', 'POST')[0] == 200
            assert remote.read_text() == 'updated.example\n'
            assert new_target.read_text() == 'protected'
            assert dns_contains('updated.example', '192.0.2.43')
            download_state['retry_once'] = True
            assert request('/api/config/geosite/download?tag=remote', 'POST')[0] == 200
            assert remote.read_text() == 'updated.example\n'
            # A broken externally edited local source must leave active trees unchanged.
            geosite.write_text('@@@ invalid external edit\n')
            download_state['body'] = b'must-not-publish.example\n'
            assert request('/api/config/geosite/download?tag=remote', 'POST')[0] >= 400
            assert remote.read_text() == 'updated.example\n'
            assert dns_contains('updated.example', '192.0.2.43')
            geosite.write_text('')
            # Concurrent late download loses to a newer manual save.
            gate = threading.Event()
            download_started.clear()
            download_state.update(body=b'stale.example\n', gate=gate)
            with concurrent.futures.ThreadPoolExecutor() as pool:
                pending_download = pool.submit(request, '/api/config/geosite/download?tag=remote', 'POST')
                assert download_started.wait(5)
                assert request('/api/config/geosite/file?tag=remote', 'PUT', {'content':'manual.example\n'})[0] == 200
                gate.set()
                assert pending_download.result(timeout=10)[0] >= 400
            download_state['gate'] = None
            assert remote.read_text() == 'manual.example\n'
            assert dns_contains('manual.example', '192.0.2.43')
            assert new_target.read_text() == 'protected'
            print('PASS: failed/empty downloads retain cache and rules, .new symlink untouched, failed global candidate rolls back, stale download rejected')
            status, backup = request('/api/database/backup', 'POST')
            assert status == 200, backup
            for key in ['log_path','settings_path']:
                path = pathlib.Path(backup[key])
                assert path.stat().st_mode & 0o777 == 0o600
                with sqlite3.connect('file:'+str(path)+'?mode=ro', uri=True) as db:
                    assert db.execute('PRAGMA integrity_check').fetchone() == ('ok',)
            log_path = pathlib.Path(backup['log_path'])
            assert log_path.with_name('.'+log_path.name+'.complete').is_file()
            assert not log_path.with_name('.'+log_path.name+'.pending').exists()
            status, listing = request('/api/database/backups')
            assert status == 200 and any(x['file_name']==log_path.name for x in listing['backups'])
            pending = log_path.with_name('.'+log_path.name+'.pending')
            pending.write_text('interrupted backup')
            assert all(x['file_name'] not in [log_path.name, pathlib.Path(backup['settings_path']).name] for x in request('/api/database/backups')[1]['backups'])
            pending.unlink()
            with concurrent.futures.ThreadPoolExecutor() as pool:
                backups = list(pool.map(lambda _: request('/api/database/backup', 'POST'), range(2)))
            assert all(status == 200 for status, _ in backups), backups
            assert len({body['log_path'] for _, body in backups}) == 2
            database_dir = log_path.parent
            original_mode = database_dir.stat().st_mode & 0o777
            database_dir.chmod(0o500)
            try:
                assert request('/api/database/backup', 'POST')[0] >= 400
                assert log_path.exists()
            finally:
                database_dir.chmod(original_mode)
            print('PASS: strict Geosite candidates, manual empty sets, symlink refusal, real DNS rules, private paired SQLite backups')
            geosite.write_text('auto.example\n')
            os.utime(geosite, (time.time()+3, time.time()+3))
            deadline = time.monotonic()+12
            while True:
                try:
                    if dns_contains('auto.example', '192.0.2.42'):
                        break
                except socket.timeout:
                    pass
                assert time.monotonic()<deadline, 'automatic local Geosite reload did not complete'
                time.sleep(.2)
            for invalid in ['@@@ invalid external update\n', '']:
                geosite.write_text(invalid)
                os.utime(geosite, (time.time()+5, time.time()+5))
                time.sleep(6)  # the core checks local sources every five seconds
                assert dns_contains('auto.example', '192.0.2.42')
            print('PASS: automatic local reload succeeds; invalid and empty external edits retain active rules')
            assert process.poll() is None
            print('PASS: authenticated config API, path/symlink boundaries, rejected/valid/empty config saves, missing GeoSite category error, Geosite save')
        finally:
            source_server.shutdown()
            source_server.server_close()
            source_thread.join(timeout=5)
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
