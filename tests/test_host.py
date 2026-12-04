from contextlib import redirect_stdout
import http.client
import http.server
import io
import json
import os
import ssl
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from farloom import cli, host


XRANDR = """Screen 0: minimum 8 x 8, current 4480 x 2160, maximum 32767 x 32767
eDP-1 connected primary 1280x720+0+0 (normal left inverted right x axis y axis) 310mm x 170mm
   2256x1504     60.00 +  48.00
   1280x720      60.00*
DP-4 connected 1080x1920-1080+-42 left (normal left inverted right x axis y axis) 530mm x 300mm
   1920x1080     59.94   60.00*+
HDMI-0 connected (normal left inverted right x axis y axis)
   3840x2160     60.00+
DP-9 disconnected (normal left inverted right x axis y axis)
   4096x2160     60.00+
Virtual-1 connected 800x600+-1600-480 (normal left inverted right x axis y axis)
   800x600        0.00*
"""


class HostTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / "test host"

    def test_selected_monitor_and_encoder(self):
        self.assertEqual(host.choose_output([("DP-5", False), ("HDMI-1", True)]), "HDMI-1")
        self.assertEqual(host.choose_output([("eDP-1", False)]), "eDP-1")
        for monitors in ([], [("DP-5", False), ("DP-1", False)]):
            with self.assertRaises(ValueError):
                host.choose_output(monitors)
        for op, enc in (("DP\nupnp = enabled", "nvenc"), ("", "auto"), ("0", "nvenc"), ("DP1", "bad")):
            with self.assertRaises(ValueError):
                host.render_config(op, enc)
        self.assertNotIn("encoder =", host.render_config("DP-4", "auto"))

    def test_new_profiles_auto_detect_and_keep_explicit_encoder_choices(self):
        profile = host.init("DP-4", root=self.root)
        self.assertNotIn("encoder =", (profile / "sunshine.conf").read_text())
        self.assertEqual(cli.parser().parse_args(["host", "init"]).encoder, "auto")
        for encoder in ("nvenc", "vaapi", "software"):
            with self.subTest(encoder=encoder):
                parsed = cli.parser().parse_args(["host", "init", "--encoder", encoder])
                self.assertIn(f"\nencoder = {encoder}\n", host.render_config("DP-4", parsed.encoder))

    @patch.dict(os.environ, {"XDG_SESSION_TYPE": "x11"})
    @patch("farloom.host.subprocess.run")
    def test_single_read_of_active_outputs_and_legacy_interface(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, XRANDR)
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            self.assertEqual(cli.main(["host", "outputs"]), 0)
        self.assertEqual(json.loads(buffer.getvalue()), [
            {"output": "eDP-1", "primary": True, "active_pixels": [1280, 720], "preferred_pixels": [2256, 1504]},
            {"output": "DP-4", "primary": False, "active_pixels": [1080, 1920], "preferred_pixels": [1920, 1080]},
            {"output": "Virtual-1", "primary": False, "active_pixels": [800, 600], "preferred_pixels": None}])
        run.assert_called_once_with(["xrandr", "--query"], capture_output=True, text=True, errors="replace", timeout=4)
        self.assertEqual(host.displays(), [("eDP-1", True), ("DP-4", False), ("Virtual-1", False)])

    def test_conflicting_or_unreadable_preferred_modes_are_unknown(self):
        report = """DP-1 connected 1280x720+0+0
   1280x720      60.00*
   1920x1080     60.00+
   2560x1440     59.94+
DP-2 connected 1366x768+0+0
   project-mode  60.00*+
DP-3 connected 1600x900+0+0
   1920x1080     60.00+ 50.00+
   1600x900      60.00*
"""
        rows = host._parse_outputs(report)
        self.assertEqual([output.active_pixels for output in rows], [(1280, 720), (1366, 768), (1600, 900)])
        self.assertEqual([output.preferred_pixels for output in rows], [None, None, (1920, 1080)])

    @patch.dict(os.environ, {"XDG_SESSION_TYPE": "x11"})
    @patch("farloom.host.subprocess.run")
    def test_failed_query_or_wayland_never_report_active_x11_pixels(self, run):
        run.return_value = subprocess.CompletedProcess([], 1, XRANDR)
        self.assertEqual(host.displays(details=True), [])
        for failure in (FileNotFoundError(), subprocess.TimeoutExpired("xrandr", 4)):
            run.side_effect = failure
            self.assertEqual(host.displays(details=True), [])
        run.reset_mock()
        with patch.dict(os.environ, {"XDG_SESSION_TYPE": "wayland"}):
            self.assertEqual(host.displays(details=True), [])
        run.assert_not_called()

    @patch.dict(os.environ, {"XDG_SESSION_TYPE": "x11"})
    @patch("farloom.host.host_binary", return_value="/usr/bin/sunshine")
    @patch("farloom.host.tail_address", return_value="100.90.2.3")
    def test_doctor_only_reports_the_configured_active_output(self, address, binary):
        dest = host.init("DP-4", root=self.root)
        conf = dest / "sunshine.conf"
        with patch.object(host, "profile_root", return_value=self.root), \
                patch.object(subprocess, "run", return_value=subprocess.CompletedProcess([], 0, XRANDR)) as run:
            report = host.doctor()
            run.assert_called_once()
            self.assertEqual(report["displays"], ["eDP-1", "DP-4", "Virtual-1"])
            self.assertEqual(report["configured_output"], "DP-4")
            self.assertEqual(report["capture_active_pixels"], (1080, 1920))
            self.assertEqual(report["capture_preferred_pixels"], (1920, 1080))
            conf.write_text("output_name = HDMI-0\n")
            offline = host.doctor()
            self.assertEqual(offline["configured_output"], "HDMI-0")
            self.assertIsNone(offline["capture_active_pixels"])
            self.assertIsNone(offline["capture_preferred_pixels"])
            for invalid in ("output_name = \nDP-4\n", "output_name = DP-4\noutput_name =\n", "output_name = 0\n"):
                conf.write_text(invalid)
                report = host.doctor()
                self.assertIsNone(report["configured_output"])
                self.assertIsNone(report["capture_active_pixels"])

    def test_init_private_no_overwrite_no_shell_apps(self):
        dest = host.init("HDMI-0", "nvenc", self.root)
        self.assertEqual(json.loads((dest / 'apps.json').read_bytes())['apps'], [{"name":"Desktop"}])
        conf = (dest / "sunshine.conf").read_text()
        for line in ("origin_web_ui_allowed = pc", "upnp = disabled", "bind_address = 127.0.0.1", "output_name = HDMI-0", "encoder = nvenc"):
            self.assertIn(line, conf.splitlines())
        self.assertEqual((dest / "sunshine.conf").stat().st_mode & 0o777, 0o600)
        with self.assertRaisesRegex(ValueError, "未覆盖"):
            host.init("DP-99", root=self.root)
        self.assertEqual(conf, (dest / "sunshine.conf").read_text())

    @patch('farloom.host.tail_address', return_value="100.90.2.3")
    @patch('farloom.host.host_binary', return_value="/usr/bin/sunshine")
    @patch('farloom.host.displays', return_value=[('DP-4', True)])
    def test_startup_guards(self, outputs, binary, address):
        with self.assertRaisesRegex(ValueError, "初始化"):
            host.invocation(setup=False, root=self.root)
        dest = host.init("DP-4", root=self.root)
        argv, env, ip = host.invocation(setup=True, root=self.root)
        self.assertEqual(ip, "127.0.0.1")
        self.assertIn("bind_address=127.0.0.1", argv)
        self.assertEqual(env["CONFIGURATION_DIRECTORY"], str(self.root))
        self.assertEqual(env["SUNSHINE_MIGRATE_CONFIG"], "0")
        self.assertEqual(env["DBUS_SYSTEM_BUS_ADDRESS"], "unix:path=/dev/null")
        with self.assertRaisesRegex(ValueError, "管理密码"):
            host.invocation(setup=False, root=self.root)
        address.assert_not_called()
        (dest / "sunshine_state.json").write_text('{"username":"lab","password":"hash","salt":"test"}')
        argv, env, ip = host.invocation(setup=False, root=self.root)
        self.assertIn("bind_address=100.90.2.3", argv)
        self.assertNotIn("bind_address=0.0.0.0", argv)
        self.assertEqual(ip, "100.90.2.3")
        with patch('farloom.host.tail_address', side_effect=ValueError("offline")), self.assertRaisesRegex(ValueError, "offline"):
            host.invocation(setup=False, root=self.root)
        outputs.return_value = [('new-monitor', True)]
        with self.assertRaisesRegex(ValueError, "屏幕未连接"):
            host.invocation(setup=False, root=self.root)

    @patch('farloom.host.subprocess.run')
    def test_disconnected_and_no_public_fallback(self, run):
        for state, ips in (("Stopped", ["100.100.0.1"]), ("Running", ["8.8.8.8"]), ("Running", ["::1"])):
            run.return_value.stdout = json.dumps({"BackendState": state, "Self": {"TailscaleIPs": ips}})
            with self.assertRaisesRegex(ValueError, "不.*回退"):
                host.tail_address()
        run.return_value.stdout = json.dumps({"BackendState": "Running", "Self": {"TailscaleIPs": ["fd00::1", "100.99.99.1"]}})
        self.assertEqual(host.tail_address(), "100.99.99.1")

    @patch('farloom.host.subprocess.run')
    def test_unverified_host_version_rejected(self, run):
        run.return_value.stdout = "install ok installed\t0.21.0"
        with self.assertRaisesRegex(ValueError, "Sunshine"):
            host.host_binary()
        run.return_value.stdout = "install ok installed\t" + host.HOST_DEB_VERSION
        with patch('farloom.host.os.access', return_value=True):
            self.assertEqual(host.host_binary(), "/usr/bin/sunshine")

    def test_native_pending_filter(self):
        good = {"name": "测试", "address": "100.88.1.1", "id": "f" * 32}
        admin = Mock()
        admin.request.return_value = {"pairings": [good, None, {}, {**good, "id": "bad"}, {**good, "name": "x" * 130}]}
        self.assertEqual(host.pending(admin), [good])

    def test_approval_only_for_selected_request(self):
        good = [{"id": k * 32, "name": "n" + k} for k in "ab"]
        admin = Mock()
        admin.request.side_effect = [{"pairings": good}, {"csrf_token": "t"}, {"status": True}]
        with patch('farloom.host.tail_address', return_value='100.66.1.2'), patch('farloom.host.Admin', return_value=admin), \
             patch('builtins.input', side_effect=['user', '2']), patch('farloom.host.getpass.getpass', side_effect=['pwd', '0123']), patch('builtins.print'):
            host.approve()
        admin.request.assert_called_with('POST', '/api/pin', {'pairing_id':'b'*32, 'name':'nb', 'pin':'0123'}, 't')


class ManagementTransportTests(unittest.TestCase):
    def test_real_tls_identity_and_no_credentials_on_mismatch(self):
        seen = []
        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                seen.append((self.client_address[0], self.headers.get('Authorization'), self.path))
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b'{"pairings":[]}')

        with tempfile.TemporaryDirectory() as tmp:
            cert, key = [Path(tmp) / n for n in ('cert.pem', 'key.pem')]
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1', '-subj', '/CN=isolated-test',
                            '-keyout', str(key), '-out', str(cert)], capture_output=True, check=True)
            with http.server.ThreadingHTTPServer(('127.0.0.2', 0), Handler) as server:
                tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                tls.load_cert_chain(cert, key)
                server.socket = tls.wrap_socket(server.socket, server_side=True)
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                # Only replace the destination with the isolated loopback listener. Keep real SSL and source binding.
                connection = http.client.HTTPSConnection
                def loopback(_host, _port, **kwargs):
                    return connection('127.0.0.2', server.server_port, **kwargs)
                try:
                    admin = host.Admin('100.65.0.1', cert, 'tester', 'not-a-real-password')
                    with patch('farloom.host.HTTPSConnection', side_effect=loopback):
                        self.assertEqual(host.pending(admin), [])
                        admin.digest = bytes(32)
                        with self.assertRaisesRegex(ValueError, "未发送"):
                            admin.request('GET', '/api/pin')
                    self.assertEqual(len(seen), 1)
                    self.assertEqual((seen[0][0], seen[0][2]), ('127.0.0.1', '/api/pin'))
                finally:
                    server.shutdown()
                    thread.join(2)
