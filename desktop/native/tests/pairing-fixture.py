"""Loopback GameStream pairing peer; exercises the real native cryptographic handshake."""
import hashlib
import http.server
import os
from pathlib import Path
import ssl
import threading
import urllib.parse
from xml.sax.saxutils import escape

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


class Peer:
    def __init__(self, cert, key, client, uuid, *, tls_cert=None, tls_key=None):
        self.cert = Path(cert).read_bytes()
        self.certificate = x509.load_pem_x509_certificate(self.cert)
        self.key = serialization.load_pem_private_key(Path(key).read_bytes(), password=None)
        self.uuid = uuid
        self.pin = None
        self.paired = False
        self.client_proof_verified = False
        self.calls = []
        self.cancelled = threading.Event()
        self.pin_ready = threading.Event()
        self.change_uuid = False
        self.short_challenge = False
        self.corrupt_signature = False
        self.malformed_status = False
        self.http = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.https = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(str(tls_cert or cert), str(tls_key or key))
        if client is not None:
            context.load_verify_locations(str(client))
        context.verify_mode = ssl.CERT_REQUIRED
        self.context = context
        self.https.socket = context.wrap_socket(self.https.socket, server_side=True)
        self.threads = []
        for server in (self.http, self.https):
            server.daemon_threads = True
            server.peer = self
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            self.threads.append(thread)

    def approve(self, pin):
        self.pin = pin
        self.pin_ready.set()

    def stop(self):
        self.cancelled.set()
        self.pin_ready.set()
        for server in (self.http, self.https):
            server.shutdown()
            server.server_close()
        for thread in self.threads:
            thread.join(timeout=2)

    def crypt(self, data, decrypt=False):
        cipher = Cipher(algorithms.AES(self.aes_key), modes.ECB())
        operation = cipher.decryptor() if decrypt else cipher.encryptor()
        return operation.update(data) + operation.finalize()


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        peer = self.server.peer
        parsed = urllib.parse.urlsplit(self.path)
        query = urllib.parse.parse_qs(parsed.query)
        path = parsed.path
        peer.calls.append(path)
        code = 200
        body = ''
        try:
            if path == '/serverinfo':
                identity = 'changed-pairing-host' if peer.paired and peer.change_uuid else peer.uuid
                current = 'invalid' if peer.malformed_status else '0'
                body = (f'<uniqueid>{escape(identity)}</uniqueid><PairStatus>{int(peer.paired)}</PairStatus>'
                        f'<state>SUNSHINE_SERVER_FREE</state><currentgame>{current}</currentgame>'
                        '<hostname>Pairing fixture</hostname><appversion>7.1.431.-1</appversion>'
                        '<GfeVersion>3.27.0.112</GfeVersion><ServerCodecModeSupport>1</ServerCodecModeSupport>'
                        f'<HttpsPort>{peer.https.server_port}</HttpsPort>')
            elif path == '/applist' and peer.paired:
                body = '<App><AppTitle>Desktop</AppTitle><ID>1</ID><IsHdrSupported>0</IsHdrSupported></App>'
            elif path == '/pair':
                if query.get('phrase') == ['getservercert']:
                    if not peer.pin_ready.wait(8) or peer.cancelled.is_set():
                        return
                    salt = bytes.fromhex(query['salt'][0])
                    peer.aes_key = hashlib.sha256(salt + peer.pin.encode()).digest()[:16]
                    client_pem = bytes.fromhex(query['clientcert'][0])
                    peer.client = x509.load_pem_x509_certificate(client_pem)
                    peer.context.load_verify_locations(cadata=client_pem.decode('ascii'))
                    body = '<paired>1</paired><plaincert>' + peer.cert.hex() + '</plaincert>'
                elif 'clientchallenge' in query:
                    peer.challenge = peer.crypt(bytes.fromhex(query['clientchallenge'][0]), decrypt=True)
                    peer.secret = os.urandom(16)
                    peer.server_challenge = os.urandom(16)
                    digest = hashlib.sha256(peer.challenge + peer.certificate.signature + peer.secret).digest()
                    response = digest if peer.short_challenge else digest + peer.server_challenge
                    body = '<paired>1</paired><challengeresponse>' + peer.crypt(response).hex() + '</challengeresponse>'
                elif 'serverchallengeresp' in query:
                    peer.client_hash = peer.crypt(bytes.fromhex(query['serverchallengeresp'][0]), decrypt=True)
                    signature = peer.key.sign(peer.secret, padding.PKCS1v15(), hashes.SHA256())
                    if peer.corrupt_signature:
                        signature = bytes([signature[0] ^ 1]) + signature[1:]
                    body = '<paired>1</paired><pairingsecret>' + (peer.secret + signature).hex() + '</pairingsecret>'
                elif 'clientpairingsecret' in query:
                    secret = bytes.fromhex(query['clientpairingsecret'][0])
                    peer.client.public_key().verify(secret[16:], secret[:16], padding.PKCS1v15(), hashes.SHA256())
                    expected = hashlib.sha256(peer.server_challenge + peer.client.signature + secret[:16]).digest()
                    if peer.client_hash != expected:
                        raise ValueError('client challenge does not match')
                    peer.client_proof_verified = True
                    body = '<paired>1</paired>'
                elif query.get('phrase') == ['pairchallenge'] and self.server == peer.https:
                    if not peer.client_proof_verified:
                        raise ValueError('client proof was not verified')
                    peer.paired = True
                    body = '<paired>1</paired>'
                else:
                    code = 400
            else:
                code = 404
        except Exception:
            code = 401
            body = ''
        response = f'<root status_code="{code}" status_message="pairing fixture">{body}</root>'.encode()
        try:
            self.send_response(200)
            self.send_header('Content-Length', str(len(response)))
            self.send_header('Connection', 'close')
            self.end_headers()
            self.wfile.write(response)
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass
