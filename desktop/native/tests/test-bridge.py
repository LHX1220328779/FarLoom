#!/usr/bin/python3
"""Behavior tests of the compiled bridge and its real native TLS boundary."""
from __future__ import annotations

import argparse
import importlib.util
import hashlib
import http.server
import json
import os
import select
import signal
import ssl
import subprocess
import tempfile
import threading
import time
import unittest
import urllib.parse
import unicodedata
from pathlib import Path
from xml.sax.saxutils import escape


OPTIONS = None
HOST_UUID = "a4679934-4b4d-4b94-a1ec-3da0b9c1d50"
APP_ID = -2147483648
APP_NAME = "桌面, 示例"


class ProtocolServer(http.server.ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, cert: Path, key: Path, client: Path):
        super().__init__(("127.0.0.1", 0), ProtocolHandler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        context.load_verify_locations(client)
        context.verify_mode = ssl.CERT_REQUIRED
        self.socket = context.wrap_socket(self.socket, server_side=True)
        self.uuid = HOST_UUID
        self.paired = 1
        self.current = APP_ID
        self.apps = [(APP_ID, APP_NAME), (19, APP_NAME)]
        self.paths = []
        self.serverinfos = 0
        self.mutation_error = None
        self.status_message = 'fixture'
        self.post_current = None
        self.change_on_info = None
        self.delay = 0
        self.extra_info = ""
        self.info_seen = threading.Event()
        self.thread = threading.Thread(target=self.serve_forever, daemon=True)
        self.thread.start()

    def stop(self):
        self.shutdown()
        self.server_close()
        self.thread.join(timeout=2)


class ProtocolHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_GET(self):
        parsed = urllib.parse.urlsplit(self.path)
        path = parsed.path.removeprefix("/")
        query = urllib.parse.parse_qs(parsed.query)
        # Keys, TLS identities and other credentials never enter test reports.
        record = {"path": path, "appid": query.get("appid", [None])[0]}
        if "farloom_displays" in query:
            record["displays"] = query["farloom_displays"]
        self.server.paths.append(record)
        code = 200
        body = ""
        if path == "serverinfo":
            self.server.serverinfos += 1
            if self.server.change_on_info and self.server.serverinfos == self.server.change_on_info[0]:
                self.server.current = self.server.change_on_info[1]
            self.server.info_seen.set()
            if self.server.delay:
                time.sleep(self.server.delay)
            state = "SUNSHINE_SERVER_BUSY" if self.server.current else "SUNSHINE_SERVER_FREE"
            body = (f"<uniqueid>{self.server.uuid}</uniqueid><PairStatus>{self.server.paired}</PairStatus>"
                    f"<state>{state}</state><currentgame>{self.server.current}</currentgame>"
                    f"<hostname>Loopback fixture</hostname><HttpsPort>{self.server.server_port}</HttpsPort>"
                    "<appversion>7.1.431.-1</appversion><GfeVersion>3.27.0.112</GfeVersion>"
                    "<ServerCodecModeSupport>1</ServerCodecModeSupport><gputype>Fixture</gputype>"
                    "<LocalIP>127.0.0.1</LocalIP>" + self.server.extra_info)
        elif path == "applist":
            body = "".join(f"<App><AppTitle>{escape(name)}</AppTitle><ID>{identifier}</ID>"
                           "<IsHdrSupported>0</IsHdrSupported></App>"
                           for identifier, name in self.server.apps)
        elif path in {"launch", "resume"}:
            if self.server.mutation_error:
                code = self.server.mutation_error
            else:
                self.server.current = self.server.post_current if self.server.post_current is not None else int(record["appid"])
                body = "<gamesession>1</gamesession><sessionUrl0>rtsp://127.0.0.1:9</sessionUrl0>"
        else:
            code = 404
        message = escape(self.server.status_message, {'"': '&quot;', '\n': '&#10;', '\r': '&#13;', '\t': '&#9;'})
        response = f'<root status_code="{code}" status_message="{message}">{body}</root>'.encode()
        try:
            self.send_response(200)
            self.send_header("Content-Type", "application/xml")
            self.send_header("Content-Length", str(len(response)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(response)
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass


class BridgeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cert_directory = tempfile.TemporaryDirectory(prefix="farloom-native-certs.")
        cls.cert_root = Path(cls.cert_directory.name)
        for name in ["server", "replacement"]:
            subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                            "-keyout", str(cls.cert_root / f"{name}.key"), "-out", str(cls.cert_root / f"{name}.pem"),
                            "-subj", "/CN=Loopback fixture", "-days", "1"], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        cls.cert_directory.cleanup()

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="farloom-native-test.")
        self.cwd = Path(self.directory.name)
        (self.cwd / "portable.dat").touch()
        self.env = dict(os.environ)
        self.env["QT_QPA_PLATFORM"] = "offscreen"
        self.env["XDG_CONFIG_HOME"] = str(self.cwd / "xdg-config")
        self.env["XDG_CACHE_HOME"] = str(self.cwd / "xdg-cache")
        self.env["XDG_DATA_HOME"] = str(self.cwd / "xdg-data")
        if OPTIONS.deps:
            library = OPTIONS.deps.resolve() / "sysroot/usr/lib/x86_64-linux-gnu"
            self.env["LD_LIBRARY_PATH"] = os.pathsep.join(filter(None, (str(library), self.env.get("LD_LIBRARY_PATH"))))
            self.env["QT_PLUGIN_PATH"] = str(library / "qt6/plugins")
        # Port is rewritten after the TLS server chooses its private loopback port.
        self.run_fixture("seed", port=48000)
        self.server = ProtocolServer(self.cert_root / "server.pem", self.cert_root / "server.key", self.cwd / "client.pem")
        self.run_fixture("seed")
        self.settings = next(self.cwd.rglob("Moonlight.ini"))

    def tearDown(self):
        self.server.stop()
        self.directory.cleanup()

    def fixture_command(self, action, *, port=None, pin="server", app_id=APP_ID, app_name=APP_NAME):
        return [str(OPTIONS.fixture.resolve()), action, str(self.cert_root / f"{pin}.pem"),
                str(port if port is not None else self.server.server_port), HOST_UUID, str(app_id), app_name]

    def run_fixture(self, action, **kwargs):
        result = subprocess.run(self.fixture_command(action, **kwargs), cwd=self.cwd, env=self.env,
                                capture_output=True, text=True, timeout=8)
        self.assertTrue(result.stdout.strip(), result.stderr)
        return result.returncode, json.loads(result.stdout)

    def native_command(self, action, *extra):
        args = [str(OPTIONS.native.resolve()), action, "--request-id", "native-fixture"]
        if action != "capabilities":
            args += [HOST_UUID, "--host-uuid", HOST_UUID, "--https-port", str(self.server.server_port)]
        if action in {"start", "resume"} and not any(arg.startswith("--app-name") for arg in extra):
            args += [f"--app-name={APP_NAME}"]
        return [*args, *extra]

    def native(self, action, *extra):
        result = subprocess.run(self.native_command(action, *extra), cwd=self.cwd, env=self.env,
                                capture_output=True, text=True, timeout=8)
        events = [json.loads(line) for line in result.stdout.splitlines()]
        self.assertTrue(events, result.stderr)
        self.assertTrue(all(event["request_id"] == "native-fixture" and event["protocol_version"] == 1 for event in events))
        return result.returncode, events

    def mutations(self):
        return [record for record in self.server.paths if record["path"] in {"launch", "resume", "cancel"}]

    def test_capabilities_are_headless_read_only_and_explicit(self):
        before = self.settings.read_bytes()
        status, events = self.native("capabilities")
        self.assertEqual(status, 0)
        self.assertTrue(events[0]["resume_only"])
        self.assertTrue(events[0]["start_by_id"])
        self.assertTrue(events[0]["app_name_guard"])
        self.assertFalse(events[0]["atomic_session_compare"])
        self.assertFalse(events[0]["remote_quit"])
        self.assertEqual(events[0]["app_id_domain"], "signed-int32-nonzero")
        self.assertEqual(self.settings.read_bytes(), before)
        self.assertEqual(self.server.paths, [])

    def test_native_error_text_preserves_reason_with_safe_bounded_display_text(self):
        cases = [("Connection terminated\n\nCheck your network\t(Error -100)",
                  "Connection terminated Check your network (Error -100)"),
                 ("\t\n\r\u202e", "Native connection failed without a diagnostic message"),
                 ("连接失败\u0001\u202e\ue000 请重试", "连接失败 请重试"),
                 ("😀" * 900, "😀" * 512)]
        for message, expected in cases:
            result = subprocess.run([str(OPTIONS.fixture.resolve()), "error-text", message],
                                    cwd=self.cwd, env=self.env, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            error = json.loads(result.stdout)["error"]
            self.assertEqual(error, expected)
            self.assertLessEqual(len(error.encode()), 2048)
            self.assertFalse(any(unicodedata.category(character).startswith("C") for character in error))
        self.assertEqual(self.server.paths, [])

    def test_authenticated_host_error_is_returned_as_valid_display_text(self):
        self.server.status_message = 'Server warning\n\nCheck network\tconnection'
        self.server.mutation_error = 503
        status, events = self.native('resume', '--app-id', str(APP_ID), '--app-name=' + APP_NAME,
                                     '--resume-only')
        self.assertNotEqual(status, 0)
        failures = [event for event in events if event['state'] == 'failed']
        self.assertTrue(failures, events)
        error = failures[-1]['error']
        self.assertIn('Server warning Check network connection', error)
        self.assertFalse(any(unicodedata.category(character).startswith('C') for character in error))
        self.assertIn('503', error)

    def test_new_pairing_requires_pin_proof_then_authenticated_matching_host(self):
        spec=importlib.util.spec_from_file_location('pairing_peer',Path(__file__).with_name('pairing-fixture.py'))
        peer_module=importlib.util.module_from_spec(spec);spec.loader.exec_module(peer_module)
        for scenario in ('success','wrong-pin','changed-uuid','short-challenge','cancel','settings-changed',
                         'corrupt-signature','replaced-leaf','malformed-status','fresh-identity'):
            prepared=subprocess.run([str(OPTIONS.fixture.resolve()),'client-only'],cwd=self.cwd,env=self.env,capture_output=True,timeout=5)
            self.assertEqual(prepared.returncode,0)
            if scenario=='fresh-identity':
                self.settings.write_bytes(b'[General]\nfixture-preserve=unchanged\n')
            before=self.settings.read_bytes()
            peer=peer_module.Peer(self.cert_root/'server.pem',self.cert_root/'server.key',
                                 None if scenario=='fresh-identity' else self.cwd/'client.pem',HOST_UUID,
                                 tls_cert=self.cert_root/'replacement.pem' if scenario=='replaced-leaf' else None,
                                 tls_key=self.cert_root/'replacement.key' if scenario=='replaced-leaf' else None)
            peer.change_uuid=scenario=='changed-uuid';peer.short_challenge=scenario=='short-challenge'
            peer.corrupt_signature=scenario=='corrupt-signature';peer.malformed_status=scenario=='malformed-status'
            try:
                command=[str(OPTIONS.native.resolve()),'pair-host','127.0.0.1','--http-port',str(peer.http.server_port),
                         '--control-stdin','--request-id','native-fixture']
                with subprocess.Popen(command,cwd=self.cwd,env=self.env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE) as process:
                    self.assertTrue(select.select([process.stdout],[],[],8)[0],'no pairing prompt')
                    prompt=json.loads(process.stdout.readline())
                    if scenario=='malformed-status':
                        self.assertEqual(prompt['state'],'failed');process.wait(timeout=8)
                        self.assertEqual(self.settings.read_bytes(),before)
                        self.assertEqual(peer.calls,['/serverinfo'])
                        continue
                    self.assertEqual(prompt['state'],'pairing_pin',prompt)
                    self.assertFalse(prompt['host_verified'])
                    self.assertRegex(prompt['pin'],r'^\d{4}$')
                    if scenario=='cancel':
                        process.stdin.write(b'{"request_id":"native-fixture","control_id":"stop","command":"cancel"}\n');process.stdin.flush()
                    else:
                        if scenario=='settings-changed':
                            with self.settings.open('ab') as modified:modified.write(b'\n[concurrent]\npreserve=yes\n')
                            before=self.settings.read_bytes()
                        peer.approve(str((int(prompt['pin'])+1)%10000).zfill(4) if scenario=='wrong-pin' else prompt['pin'])
                    self.assertTrue(select.select([process.stdout],[],[],8)[0],'pairing response timed out')
                    # Keep the control pipe open; EOF means cancel in the protocol.
                    process.wait(timeout=8)
                    output=process.stdout.read();errors=process.stderr.read()
                    self.assertEqual(errors,b'', 'private pairing emitted diagnostic logs')
                    records=[json.loads(line) for line in output.splitlines()]
                    if scenario in ('success','fresh-identity'):
                        self.assertEqual(process.returncode,0,records)
                        self.assertEqual(records[-1]['state'],'paired')
                        self.assertTrue(records[-1]['tls_pin_verified'])
                        inspected=subprocess.run([str(OPTIONS.native.resolve()),'inspect',HOST_UUID,'--host-uuid',HOST_UUID,
                            '--https-port',str(peer.https.server_port),'--request-id','native-fixture'],cwd=self.cwd,env=self.env,capture_output=True,text=True,timeout=8)
                        self.assertEqual(inspected.returncode,0,inspected.stdout)
                        self.assertEqual(json.loads(inspected.stdout.splitlines()[-1])['state'],'inspected')
                        self.assertIn(b'fixture-preserve=unchanged',self.settings.read_bytes())
                        saved=self.settings.read_bytes()
                        repeated=subprocess.run(command,cwd=self.cwd,env=self.env,input=b'',capture_output=True,timeout=8)
                        self.assertNotEqual(repeated.returncode,0)
                        self.assertEqual(self.settings.read_bytes(),saved)
                    else:
                        self.assertNotEqual(process.returncode,0)
                        self.assertEqual(self.settings.read_bytes(),before)
                    self.assertNotIn('/unpair',peer.calls)
                    self.assertNotIn('/launch',peer.calls)
                    self.assertNotIn('/resume',peer.calls)
            finally:
                peer.stop()

    def test_first_pairing_refuses_mismatched_existing_client_key_without_contact(self):
        subprocess.run([str(OPTIONS.fixture.resolve()),'mismatch-client-key',str(self.cert_root/'replacement.key')],
                       cwd=self.cwd,env=self.env,check=True,capture_output=True,timeout=5)
        before=self.settings.read_bytes()
        result=subprocess.run([str(OPTIONS.native.resolve()),'pair-host','127.0.0.1','--http-port',str(self.server.server_port),
                               '--control-stdin','--request-id','native-fixture'],cwd=self.cwd,env=self.env,input=b'',capture_output=True,text=False,timeout=8)
        self.assertNotEqual(result.returncode,0)
        self.assertEqual(self.settings.read_bytes(),before)
        self.assertEqual(self.server.paths,[])
        self.assertIn('do not match',json.loads(result.stdout.splitlines()[-1])['error'])

    def test_inspect_reports_authenticated_live_ids_and_native_preferences(self):
        before = self.settings.read_bytes()
        status, events = self.native("inspect")
        self.assertEqual(status, 0)
        snapshot = events[-1]
        self.assertEqual(snapshot["state"], "inspected")
        self.assertTrue(snapshot["paired"] and snapshot["tls_pin_verified"])
        self.assertEqual(snapshot["current_app_id"], APP_ID)
        self.assertEqual(snapshot["host_state"], "busy")
        self.assertEqual(snapshot["application_catalog"][0]["id"], APP_ID)
        self.assertTrue(snapshot["application_catalog"][0]["hidden"])
        self.assertTrue(snapshot["application_catalog"][0]["direct_launch"])
        self.assertEqual(snapshot["application_catalog"][1]["name"], APP_NAME)
        self.assertEqual(self.settings.read_bytes(), before)
        self.assertEqual(self.mutations(), [])

    def test_native_http_accepts_signed_int32_extremes(self):
        self.server.apps = [(APP_ID, APP_NAME), (2147483647, "Other")]
        status, data = self.run_fixture("inspect")
        self.assertEqual(status, 0)
        self.assertEqual(data["app_ids"], [APP_ID, 2147483647])

    def test_authenticated_inspection_survives_slow_read_without_replaying(self):
        self.server.delay = 6
        result = subprocess.run(self.native_command("inspect"), cwd=self.cwd, env=self.env,
                                capture_output=True, text=True, timeout=12)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertTrue(json.loads(result.stdout.splitlines()[-1])["tls_pin_verified"])
        self.assertEqual([record["path"] for record in self.server.paths], ["serverinfo", "applist"])

    def test_uuid_change_is_rejected_before_catalog_or_mutation(self):
        self.server.uuid = "unexpected-host"
        status, events = self.native("inspect")
        self.assertEqual(status, 3)
        self.assertEqual(events[-1]["error_code"], 401)
        self.assertEqual([r["path"] for r in self.server.paths], ["serverinfo"])

    def test_tls_replacement_is_rejected_without_http_fallback(self):
        self.run_fixture("seed", pin="replacement")
        status, events = self.native("inspect")
        self.assertEqual(status, 3)
        self.assertEqual(events[-1]["error_code"], 401)
        self.assertEqual(self.server.paths, [])

    def test_revoked_pairing_does_not_read_catalog_or_start(self):
        self.server.paired = 0
        status, events = self.native("resume", "--app-id", str(APP_ID), "--resume-only")
        self.assertEqual(status, 3)
        self.assertEqual(events[-1]["error_code"], 401)
        self.assertEqual([r["path"] for r in self.server.paths], ["serverinfo"])

    def test_duplicate_identity_fields_are_rejected(self):
        self.server.extra_info = f"<uniqueid>{HOST_UUID}</uniqueid>"
        status, data = self.run_fixture("inspect")
        self.assertEqual(status, 3)
        self.assertEqual(data["error_code"], 502)

    def test_display_inventory_requires_paired_session_stable_slots_and_one_active_output(self):
        self.server.current = APP_ID
        output = "<Display><id>DP-1</id><name>Panel</name><index>3</index><width>1280</width><height>720</height><current>1</current></Display>"
        extension = '<FarLoomDisplays version="1" selector="stable-slot">{}</FarLoomDisplays>'
        self.server.extra_info = extension.format(output)
        self.assertEqual(self.run_fixture("displays"), (0, [dict(id="DP-1", name="Panel", index=3, width=1280, height=720, current=True)]))
        self.assertEqual(self.server.paths[-1].get("displays"), ["1"])
        for contents, code in (("", 501), (extension.format(output).replace("stable-slot", "other"), 501),
                               (extension.format(output * 2), 502), (extension.format(output) * 2, 502),
                               (extension.format(output.replace("<index>3", "<index>12")), 502),
                               (extension.format(output.replace("<current>1", "<current>0")), 409)):
            self.server.extra_info = contents
            with self.subTest(contents=contents):
                self.assertEqual(self.run_fixture("displays")[1]["error_code"], code)
        self.server.extra_info = extension.format(output)
        self.server.current = 42
        self.assertEqual(self.run_fixture("displays")[1]["error_code"], 409)
        self.server.paired = 0
        self.assertEqual(self.run_fixture("displays")[1]["error_code"], 401)
        self.assertFalse(self.mutations())

    def test_pairing_preserves_all_sixteen_binary_key_bytes(self):
        import hashlib
        status, result = self.run_fixture("pair-key-vectors")
        expected = [digest(bytes(range(16)) + pin).digest()[:16].hex() for digest in (hashlib.sha1, hashlib.sha256)
                    for pin in (b"0214", b"0335", b"0605", b"0098")]
        self.assertEqual((status, result), (0, expected))
        self.assertEqual(self.server.paths, [])

    def test_zero_or_duplicate_catalog_ids_are_rejected(self):
        for records in [[(0, "Invalid")], [(APP_ID, APP_NAME), (APP_ID, "Duplicate")]]:
            self.server.apps = records
            status, data = self.run_fixture("inspect")
            self.assertEqual(status, 3)
            self.assertEqual(data["error_code"], 502)
        self.assertEqual(self.mutations(), [])

    def test_resume_uses_id_despite_duplicate_names(self):
        status, data = self.run_fixture("resume")
        self.assertEqual(status, 0)
        self.assertTrue(data["native_request_completed"])
        self.assertEqual(self.mutations(), [{"path": "resume", "appid": str(APP_ID)}])

    def test_start_uses_id_only_from_free_host(self):
        self.server.current = 0
        status, data = self.run_fixture("start")
        self.assertEqual(status, 0)
        self.assertTrue(data["native_request_completed"])
        self.assertEqual(self.mutations(), [{"path": "launch", "appid": str(APP_ID)}])

    def test_resume_session_disappears_at_final_native_guard(self):
        self.server.change_on_info = (2, 0)
        status, data = self.run_fixture("resume")
        self.assertEqual(status, 3)
        self.assertEqual(data["error_code"], 409)
        self.assertEqual(self.mutations(), [])

    def test_start_host_becomes_busy_at_final_native_guard(self):
        self.server.current = 0
        self.server.change_on_info = (2, 19)
        status, data = self.run_fixture("start")
        self.assertEqual(status, 3)
        self.assertEqual(data["error_code"], 409)
        self.assertEqual(self.mutations(), [])

    def test_changed_or_missing_id_stops_before_mutation(self):
        for records in [[(19, APP_NAME)], [(APP_ID, "Reassigned name")]]:
            self.server.apps = records
            status, data = self.run_fixture("resume")
            self.assertEqual(status, 3)
            self.assertIn(data["error_code"], [404, 409])
        self.assertEqual(self.mutations(), [])

    def test_resume_error_never_falls_back_to_launch_or_quit(self):
        self.server.mutation_error = 503
        status, data = self.run_fixture("resume")
        self.assertEqual(status, 3)
        self.assertEqual(data["error_code"], 503)
        self.assertEqual(self.mutations(), [{"path": "resume", "appid": str(APP_ID)}])

    def test_post_response_change_is_detected_without_quit(self):
        self.server.post_current = 19
        status, data = self.run_fixture("resume")
        self.assertEqual(status, 3)
        self.assertEqual(data["error_code"], 409)
        self.assertEqual(self.mutations(), [{"path": "resume", "appid": str(APP_ID)}])

    def test_native_busy_start_does_not_initialize_or_launch(self):
        status, events = self.native("start", "--app-id", str(APP_ID))
        self.assertEqual(status, 3)
        self.assertEqual(events[-1]["error_code"], 409)
        self.assertFalse(any(e["state"] in {"connected", "video_ready", "streaming", "resumed"} for e in events))
        self.assertEqual(self.mutations(), [])

    def test_native_resume_missing_session_never_launches(self):
        self.server.current = 0
        status, events = self.native("resume", "--app-id", str(APP_ID), "--resume-only")
        self.assertEqual(status, 3)
        self.assertEqual(events[-1]["error_code"], 409)
        self.assertEqual(self.mutations(), [])

    def test_native_requires_explicit_name_and_resume_only(self):
        for action, args in (("start", ["--app-name="]), ("resume", [])):
            status, events = self.native(action, "--app-id", str(APP_ID), *args)
            self.assertEqual(status, 2)
            self.assertEqual(events[-1]["state"], "failed")
        self.assertEqual(self.server.paths, [])

    def test_native_cli_rejects_the_same_id_with_a_changed_name(self):
        status, events = self.native("resume", "--app-id", str(APP_ID), "--app-name=Old name", "--resume-only")
        self.assertEqual(status, 3)
        self.assertEqual(events[-1]["error_code"], 409)
        self.assertEqual(self.mutations(), [])

    def test_invalid_native_settings_and_ids_fail_with_scoped_json(self):
        for options in [["--app-id", "0"], ["--app-id", "2147483648"], ["--app-id", str(APP_ID), "--fps", "0"],
                        ["--app-id", str(APP_ID), "--resolution", "1920x0"],
                        ["--app-id", str(APP_ID), "--video-decoder", "invented"],
                        ["--app-id", str(APP_ID), "--quit-after"]]:
            status, events = self.native("start", *options)
            self.assertEqual(status, 2, options)
            self.assertEqual(events[-1]["state"], "failed")
        self.assertEqual(self.server.paths, [])

    def test_private_pipe_cancel_aborts_native_https_before_mutation(self):
        self.server.delay = 2
        process = subprocess.Popen(self.native_command("resume", "--app-id", str(APP_ID), "--resume-only", "--control-stdin"),
                                   cwd=self.cwd, env=self.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        private_input = process.stdin
        try:
            self.assertTrue(self.server.info_seen.wait(2))
            started = time.monotonic()
            private_input.write(json.dumps({"request_id": "native-fixture", "control_id": "cancel-1", "command": "cancel"}) + "\n")
            private_input.flush()
            process.stdin = None  # Keep this private pipe open during communicate.
            stdout, stderr = process.communicate(timeout=4)
            self.assertLess(time.monotonic() - started, 1.5, stderr)
            self.assertEqual(process.returncode, 4, stderr)
            events = [json.loads(line) for line in stdout.splitlines()]
            self.assertTrue(any(e["state"] == "disconnect_requested" for e in events))
            self.assertEqual(events[-1]["state"], "cancelled")
            self.assertEqual(self.mutations(), [])
        finally:
            private_input.close()
            if process.poll() is None:
                process.kill()
                process.communicate()

    def test_native_signal_cancel_releases_wait_without_remote_mutation(self):
        self.server.delay = 2
        process = subprocess.Popen(self.native_command("inspect"), cwd=self.cwd, env=self.env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            self.assertTrue(self.server.info_seen.wait(2))
            started = time.monotonic()
            process.send_signal(signal.SIGTERM)
            stdout, stderr = process.communicate(timeout=4)
            self.assertLess(time.monotonic() - started, 1.5, stderr)
            self.assertEqual(process.returncode, 4, stderr)
            self.assertEqual(json.loads(stdout.splitlines()[-1])["state"], "cancelled")
            self.assertEqual(self.mutations(), [])
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate()

    def gtk_workflow(self, scenario):
        self.server.apps.append((1, "Desktop"))
        self.server.mutation_error = 503
        read_fd, write_fd = os.pipe()
        runtime = self.cwd / "runtime"
        runtime.mkdir(mode=0o700)
        env = {**self.env, "FARLOOM_MOONLIGHT": str(OPTIONS.native.resolve()), "GDK_BACKEND": "x11", "GTK_IM_MODULE": "simple",
               "QT_QPA_PLATFORM": "xcb", "XDG_RUNTIME_DIR": str(runtime), "GSETTINGS_BACKEND": "memory",
               "QT_QUICK_BACKEND": "software", "QT_XCB_GL_INTEGRATION": "none", "LIBGL_ALWAYS_SOFTWARE": "1", "SDL_VIDEODRIVER": "x11",
               "SDL_RENDER_DRIVER": "software", "SDL_AUDIODRIVER": "dummy", "NO_AT_BRIDGE": "1",
               "DISPLAY": "", "WAYLAND_DISPLAY": "", "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + str(runtime / "no-bus")}
        display = subprocess.Popen([str(OPTIONS.gtk_xvfb.resolve()), "-displayfd", str(write_fd), "-nolisten", "tcp",
                                    "-screen", "0", "1280x800x24", "-noreset"], pass_fds=(write_fd,), env=env,
                                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        os.close(write_fd)
        try:
            self.assertTrue(select.select([read_fd], [], [], 5)[0], "private Xvfb did not start")
            number = os.read(read_fd, 32).strip().decode("ascii")
            self.assertTrue(number.isdecimal(), "invalid Xvfb display number")
            env["DISPLAY"] = ":" + number
            env.pop("XAUTHORITY", None)
            driver = Path(__file__).resolve().with_name("gtk-bridge-workflow.py")
            result = subprocess.run(["/usr/bin/python3", "-I", "-B", driver, scenario], cwd=self.cwd, env=env,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        finally:
            os.close(read_fd)
            display.terminate()
            display.communicate(timeout=5)

    def test_gtk_confirms_only_resume_and_never_ends_a_different_app(self):
        self.gtk_workflow("resume")
        self.assertEqual(self.mutations(), [{"path": "resume", "appid": str(APP_ID)}])

    def test_gtk_launches_the_selected_duplicate_name_by_id(self):
        self.server.current = 0
        self.gtk_workflow("start")
        self.assertEqual(self.mutations(), [{"path": "launch", "appid": "19"}])

    def test_gtk_refuses_to_resume_if_the_session_changes_during_confirmation(self):
        self.server.change_on_info = (2, 19)
        self.gtk_workflow("changed")
        self.assertEqual(self.server.serverinfos, 2)
        self.assertEqual(self.mutations(), [])


def main():
    global OPTIONS
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--deps", type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--gtk-xvfb", type=Path, help="also run GTK/Qt tests under a private Xvfb in an isolated namespace")
    OPTIONS = parser.parse_args()
    test_names = [name for name in unittest.defaultTestLoader.getTestCaseNames(BridgeTests)
                  if OPTIONS.gtk_xvfb or not name.startswith("test_gtk_")]
    suite = unittest.TestSuite(BridgeTests(name) for name in test_names)
    started = time.monotonic()
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if OPTIONS.report:
        report = {"kind": "compiled native CLI and loopback mutual-TLS request-boundary fixture",
                  "tests": result.testsRun, "failures": len(result.failures), "errors": len(result.errors),
                  "gtk_workflows": sum(name.startswith("test_gtk_") for name in test_names),
                  "seconds": round(time.monotonic() - started, 3),
                  "native_sha256": hashlib.sha256(OPTIONS.native.read_bytes()).hexdigest(),
                  "fixture_sha256": hashlib.sha256(OPTIONS.fixture.read_bytes()).hexdigest(),
                  "limits": ["no production host contacted", "no real media stream, input, physical-device or WAN acceptance",
                             "GameStream has no atomic expected-session token; currentgame is an app ID"]}
        OPTIONS.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    raise SystemExit(0 if result.wasSuccessful() else 1)


if __name__ == "__main__":
    main()
