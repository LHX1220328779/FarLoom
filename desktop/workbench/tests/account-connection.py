"""Exercise assistance quality and cancellation with a private X11 display and loopback TLS."""

import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
from queue import Empty, Queue
from secrets import token_urlsafe
from select import select
import ssl
import subprocess
from tempfile import TemporaryDirectory
from threading import Thread
from time import monotonic


AUTO_QUALITY = dict(width=3840, height=2160, fps=120, bitrateKbps=80000, hostAudio=False,
                    autoBitrate=True, autoBitrateFloorKbps=30000)


def run(binary, work):
    certificate = work / 'certificate.pem'
    key = work / 'key.pem'
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
                    '-subj', '/CN=127.0.0.1', '-addext', 'subjectAltName=IP:127.0.0.1',
                    '-out', certificate, '-keyout', key], check=True, capture_output=True)
    requests, replies = Queue(), Queue()

    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            data = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
            requests.put((self.path, data, self.headers.get('Authorization')))
            status, result = replies.get(timeout=7)
            payload = json.dumps(result).encode()
            self.send_response(status)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)

        def log_message(self, *args):
            pass

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(certificate, key)
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        thread = Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            config = work / 'provider.json'
            config.write_text(json.dumps({'origin': f'https://127.0.0.1:{server.server_port}',
                                          'caCertificate': certificate.read_text()}))
            runtime = work / 'runtime'
            runtime.mkdir(mode=0o700)
            env = dict(os.environ, HOME=str(work), XDG_CONFIG_HOME=str(work / 'config'),
                       XDG_RUNTIME_DIR=str(runtime), FARLOOM_ACCOUNT_CONFIG=str(config),
                       FARLOOM_RUNTIME=str(work / 'no-native-runtime'))
            for test in (lambda command, until: verify(command, until, requests, replies), verify_reopened):
                with subprocess.Popen([binary], env=env, stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, bufsize=0) as service:
                    try:
                        test(*account_service(service))
                    finally:
                        service.stdin.close()
                        try:
                            service.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            service.kill()
                            service.wait()
        finally:
            server.shutdown()
            thread.join()


def account_service(service):
    def account_until(predicate):
        deadline = monotonic() + 6
        while monotonic() < deadline:
            ready, _, _ = select([service.stdout], [], [], max(0, deadline - monotonic()))
            line = service.stdout.readline() if ready else b''
            if not line:
                break
            response = json.loads(line)
            if predicate(response):
                return response['state']['account']
        raise AssertionError('expected account state did not arrive')

    def command(command_id, action, expected=True, **arguments):
        command = json.dumps(dict(id=command_id, action=action, **arguments)).encode()
        service.stdin.write(command + b'\n')
        return account_until(lambda response: response.get('id') == command_id and response.get('ok') is expected)

    return command, account_until


def verify_reopened(command, _):
    state = command(1, 'ready')
    assert state['assistanceQuality'] == AUTO_QUALITY and not state['signed'] and not state['profiles']


def verify(command, account_until, requests, replies):
    def received(route):
        path, data, authorization = requests.get(timeout=6)
        assert path == f'/v1/{route}', (route, path)
        return data, authorization

    password = token_urlsafe(12)
    device_id, initial, retry = '100000001', '100000002', '100000003'
    identity = token_urlsafe(32)
    account = command(1, 'ready')
    assert account['configured'] and not account['id'] and not account['signed']
    quality = dict(width=2560, height=1440, fps=60, bitrateKbps=20000, hostAudio=False)
    account = command(7, 'account.assistQuality', draft=quality)
    assert account['assistanceQuality'] == quality and not account['id'] and not account['profiles']
    invalid = command(8, 'account.assistQuality', expected=False, draft=dict(quality, height=1080))
    assert invalid['assistanceQuality'] == quality
    assert command(10, 'account.assistQuality', draft=AUTO_QUALITY)['assistanceQuality'] == AUTO_QUALITY
    invalid = command(11, 'account.assistQuality', expected=False, draft=dict(AUTO_QUALITY, autoBitrate=1))
    assert invalid['assistanceQuality'] == AUTO_QUALITY
    for invalid_floor in (0, 80001, 10000.5, None, '30000'):
        invalid = command(12, 'account.assistQuality', expected=False,
                          draft=dict(AUTO_QUALITY, autoBitrateFloorKbps=invalid_floor))
        assert invalid['assistanceQuality'] == AUTO_QUALITY
    command(9, 'account.quality', expected=False, target=initial, draft=quality)
    account = command(2, 'account.connect', target=initial, password=password)
    assert account['connecting'] and account['target'] == initial, 'registration is part of the cancellable connection'
    received('register')
    assert not command(3, 'account.disconnect')['connecting']
    replies.put((200, {'id': device_id, 'credential': identity}))
    account = account_until(lambda response: response.get('state', {}).get('account', {}).get('id') == device_id)
    assert not account['connecting'] and not account['target'] and not account['error']
    assert account['assistanceQuality'] == AUTO_QUALITY and not account['profiles']
    try:
        requests.get(timeout=.5)
    except Empty:
        pass
    else:
        raise AssertionError('cancelled registration advanced to an authorization request')

    assert command(4, 'account.connect', target=retry, password=password)['connecting']
    data, authorization = received('connect')
    assert set(data) == {'target', 'password', 'pem'}
    assert data['target'] == retry and data['password'] == password and data['pem'].startswith('-----BEGIN CERTIFICATE-----')
    assert authorization == f'Bearer {identity}'
    assert not command(5, 'account.disconnect')['connecting']
    grant = token_urlsafe(32)
    replies.put((200, {'grant': grant}))
    data, authorization = received('disconnect')
    assert data['grant'] == grant and authorization == f'Bearer {identity}'
    replies.put((200, {}))
    assert not command(6, 'ready')['connecting']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('service', type=Path)
    with TemporaryDirectory(prefix='farloom-account-connection-') as directory:
        run(parser.parse_args().service.resolve(strict=True), Path(directory))
    print('Unsigned assistance preserves local quality across service restarts, cancels registration, and discards a late grant.')
