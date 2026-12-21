#!/usr/bin/env python3
"""Exercise candidate validation and atomic updates through a real plugin.
Usage: python3 config_api.py /path/to/smartdns /path/to/libsmartdns_ui.so
All service state lives in a temporary workspace directory; no external services.
"""
import http.cookiejar
import json
import os
import pathlib
import socket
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
    geosite.write_text('full:example.org\n')
    outside = root / 'outside'
    outside.write_text('must remain untouched')
    (conf / 'escape.conf').symlink_to(outside)
    main = conf / 'smartdns.conf'
    port = free_port()
    original = (f'bind 127.0.0.1:{free_port()}\nserver 127.0.0.1:9\n'
                f'data-dir {root}/data\nlog-file {root}/smartdns.log\n'
                f'plugin {plugin}\nsmartdns-ui.ip http://127.0.0.1:{port}\n'
                'smartdns-ui.user reviewer\nsmartdns-ui.password local-test-password\n'
                f'smartdns-ui.log-dir {root}/query-log\n'
                f'conf-file rules.conf\ngeosite-dat local {geosite}\n')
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
        process = subprocess.Popen([binary, '-f', '-S', '-p', '-', '-c', str(main)], stdout=log, stderr=log)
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
            assert request('/api/config/geosite/file?tag=local', 'PUT', {'content':'full:example.net\n'})[0] == 200
            assert geosite.read_text() == 'full:example.net\n'
            assert process.poll() is None
            print('PASS: authenticated config API, path/symlink boundaries, rejected/valid/empty main and subconfig saves, validation, Geosite save')
        finally:
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
