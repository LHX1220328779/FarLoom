import concurrent.futures
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from farloom import core
from farloom.apps import App, parse_catalog, select_desktop, select_live
from farloom.settings import ConnectionSettings


CATALOG_HEADER = "Name, ID, HDR Support, App Collection Game, Hidden, Direct Launch, Boxart URL\n"
CATALOG = CATALOG_HEADER + '"Desktop",1,false,false,false,true,""\n'
STREAM_FLAGS = frozenset(("resolution", "fps", "bitrate", "video-codec", "video-decoder", "display-mode",
                         "audio-config", "capture-system-keys", "frame-pacing", "no-frame-pacing", "vsync", "no-vsync",
                         "audio-on-host", "no-audio-on-host", "performance-overlay", "no-performance-overlay",
                         "absolute-mouse", "no-quit-after"))
CAPS = core.NativeCapabilities("6.2.0", STREAM_FLAGS, frozenset(("csv",)))


def register(args):
    path, i = args
    core.DeviceStore(path).put(core.Device(f"设备 {i}", f"100.65.0.{i}"))


class RegistryTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "private" / "devices.json"
        self.store = core.DeviceStore(self.path)

    def test_device_validation(self):
        for address in ("HoST.Ts.NeT.", "127.0.0.1", "100.127.255.254", "ubuntu-22", "10.23.12.4", "test.local"):
            self.assertEqual(core.normalize_address(address), address.lower().removesuffix("."))
        for address in ("", " -arg", "10.1.0.1:47989", "x;ls", "8.8.8.8", "https://test", "256.1.2.3", "ff00::", "a..ts.net", "a." * 200, "2000", "x\nrun", "example.com"):
            with self.subTest(address=address), self.assertRaises(ValueError):
                core.normalize_address(address)
        for args in (("", "a"), ("x‮b", "a"), ("长" * 65, "a"), ("ok", "x", "invalid")):
            with self.assertRaises(ValueError):
                core.Device(*args)

    def test_crud_and_modes(self):
        self.assertEqual(self.store.all(), [])
        self.assertFalse(self.path.parent.exists())
        d = core.Device("  主机  ", "PC.TS.NET", "fast")
        self.store.put(d)
        self.assertEqual((self.path.stat().st_mode & 0o777, self.path.parent.stat().st_mode & 0o777), (0o600, 0o700))
        with self.assertRaisesRegex(ValueError, "已经"):
            self.store.put(d)
        d2 = core.Device("新名称", "100.74.0.1", "quality")
        self.store.put(d2, previous=d.address)
        self.assertEqual(self.store.all(), [d2])
        self.store.put(d2, previous=d2.address)
        with self.assertRaises(ValueError):
            self.store.put(d, previous="gone")
        self.store.remove(d2.address)
        with self.assertRaises(ValueError):
            self.store.remove(d2.address)

    def test_malformed_store_preserved(self):
        self.path.parent.mkdir()
        for body in ("bad json", "null", "[]", '{"version":true,"devices":[]}', '{"version":2}', '{"version":1,"devices":42}',
                     json.dumps({"version": 1, "devices": [dict(name="x", address="h")] * 2})):
            self.path.write_text(body)
            with self.assertRaisesRegex(ValueError, "未覆盖"):
                self.store.put(core.Device("ok", "a"))
            self.assertEqual(self.path.read_text(), body)

    def test_atomic_failure_preserves_prior_revision(self):
        self.store.put(core.Device("one", "first"))
        with patch("farloom.core.os.replace", side_effect=OSError("full")), self.assertRaises(OSError):
            self.store.put(core.Device("two", "second"))
        self.assertEqual([d.name for d in self.store.all()], ["one"])
        self.assertEqual(sorted(p.name for p in self.path.parent.iterdir()), ["devices.json", "devices.json.lock"])

    def test_parallel_writers_do_not_lose_updates(self):
        with concurrent.futures.ProcessPoolExecutor(max_workers=4) as pool:
            list(pool.map(register, [(self.path, i) for i in range(1, 25)]))
        self.assertEqual(len(self.store.all()), 24)


class AdapterTests(unittest.TestCase):
    @patch("farloom.core.native_client", return_value=["/a b/moonlight"])
    def test_all_stream_args(self, _):
        for key, profile in core.PROFILES.items():
            d = core.Device("x", "100.66.0.5", key)
            self.assertEqual(core.command("pair", d), ["/a b/moonlight", "pair", d.address])
            self.assertEqual(core.command("list", d), ["/a b/moonlight", "list", d.address])
            argv = core.command("stream", d, overlay=True)
            self.assertEqual(argv[:4], ["/a b/moonlight", "stream", d.address, "Desktop"])
            self.assertEqual(argv[argv.index("--resolution") + 1], f"{profile.width}x{profile.height}")
            self.assertEqual(argv[argv.index("--fps") + 1], str(profile.fps))
            self.assertEqual(argv[argv.index("--bitrate") + 1], str(profile.bitrate * 1000))
            self.assertEqual(argv[argv.index("--video-codec") + 1], profile.codec)
            self.assertIn("--no-quit-after", argv)
            self.assertIn("--performance-overlay", argv)
            self.assertNotIn("--performance-overlay", core.command("stream", d))
        with self.assertRaises(ValueError):
            core.command("quit", d)

    @patch.dict(os.environ, {"FARLOOM_MOONLIGHT": "moonlight --pair"})
    def test_override_cannot_inject_args(self):
        with self.assertRaises(ValueError):
            core.native_client()

    def test_route_classification_uses_latest_sample(self):
        lines = "pong from p (100.88.0.8) via DERP(hkg) in 45ms\n"
        self.assertEqual(core.parse_pings(lines)["route"], "relay")
        for via, dt, route, ms in (("[fd00::2]:41311", "858µs", "direct", .858),
                                  ("10.1.2.3:3333", "1.2s", "direct", 1200),
                                  ("peer-relay(n)", "23ms", "peer-relay", 23), ("TSMP", "1ms", "unknown", 1)):
            got = core.parse_pings(lines + f"pong from p (100.88.0.8) via {via} in {dt}\n")
            self.assertEqual((got["route"], got["rtt_ms"]), (route, ms))
        self.assertEqual(core.parse_pings("timed out\nunknown")['route'], 'unknown')

    def test_path_metrics_do_not_mix_relay_and_direct_rtt(self):
        result = core.parse_pings("pong from peer via DERP(sfo) in 350ms\n"
                                  "timeout waiting for ping reply\n"
                                  "pong from peer via 192.168.1.3:1234 in 8ms\n"
                                  "pong from peer via 192.168.1.3:1234 in 14ms\n")
        self.assertEqual((result["route"], result["path_changes"], result["replies"], result["timeouts"]),
                         ("direct", 1, 3, 1))
        self.assertEqual((result["path_samples"], result["rtt_p50_ms"], result["rtt_p95_ms"]), (2, 11, 14))

    def test_relay_response_is_not_proof_of_service_or_pairing(self):
        with patch("farloom.core.shutil.which", return_value="/bin/tailscale"), \
                patch("farloom.core.subprocess.run", return_value=subprocess.CompletedProcess(
                    [], 1, "pong from peer via DERP(sfo) in 350ms\n")), \
                patch("farloom.core.socket.create_connection", side_effect=ConnectionRefusedError) as dial:
            result = core.diagnose("100.64.1.2")
            self.assertEqual((result["route"], result["relay_region"], result["service_tcp"]), ("relay", "sfo", "refused"))
            dial.assert_called_once_with(("100.64.1.2", 47989), timeout=2.5)

    @patch("farloom.core.subprocess.run")
    def test_lan_no_probe_and_vpn_timeout(self, run):
        self.assertEqual(core.diagnose("192.168.0.42")["route"], "local")
        run.assert_not_called()
        run.side_effect = subprocess.TimeoutExpired("tailscale", 1)
        with patch("farloom.core.shutil.which", return_value="/bin/tailscale"):
            self.assertEqual(core.diagnose("100.64.0.44")["route"], "unknown")


class NativeCatalogTests(unittest.TestCase):
    def test_catalog_handles_unicode_commas_and_real_status(self):
        output = CATALOG + '"文档, 工作台",19,true,false,true,false,"https://host/asset"\n'
        apps = parse_catalog(output)
        self.assertEqual(select_desktop(apps), App("Desktop", 1, direct_launch=True))
        self.assertEqual(apps[1], App("文档, 工作台", 19, hdr=True, hidden=True))

    def test_invalid_or_duplicate_records_are_not_usable(self):
        for output in ("Desktop\n", CATALOG + CATALOG.splitlines()[-1] + "\n",
                       CATALOG_HEADER + '"Desktop",0,false,false,false,true,""\n',
                       CATALOG_HEADER + '"Desktop",1,false,false,maybe,true,""\n',
                       CATALOG_HEADER + '"Desk\nTop",1,false,false,false,true,""\n',
                       CATALOG_HEADER + '"Desktop",true,false,false,false,true,""\n'):
            with self.subTest(output=output), self.assertRaises(ValueError):
                parse_catalog(output)

    def test_signed_native_ids_keep_the_same_target_across_clients(self):
        output = CATALOG_HEADER + '"Desktop",-2147483648,false,false,false,true,""\n'
        catalog = parse_catalog(output)
        self.assertEqual(select_desktop(catalog).id, -2_147_483_648)
        self.assertEqual(select_live(App("Desktop", -2_147_483_648), catalog), catalog[0])
        for identifier in ("0", "2147483648", "-2147483649", "+1", "１", "1.0"):
            with self.subTest(identifier=identifier), self.assertRaises(ValueError):
                parse_catalog(CATALOG_HEADER + f'"Desktop",{identifier},false,false,false,true,""\n')

    def test_name_ambiguity_is_not_resolved_by_an_app_id(self):
        duplicate = (App("Browser", 7), App("browser", 8))
        with self.assertRaisesRegex(ValueError, "同名"):
            select_live(duplicate[0], duplicate)
        with self.assertRaises(ValueError):
            select_desktop((App("Desktop", 1), App("桌面", 2)))
        with self.assertRaises(ValueError):
            select_live(App("--quit-after", 3), (App("--quit-after", 3),))

    def test_changed_or_missing_app_stops_before_native_stream(self):
        device = core.Device("主机", "desk.local")
        before = CATALOG_HEADER + '"Browser",7,false,false,false,true,""\n'
        after = CATALOG_HEADER + '"Browser",8,false,false,false,true,""\n'
        calls = []

        def run(argv, **_):
            calls.append(argv)
            return core.NativeResult(0, before if len(calls) == 1 else after)

        with self.assertRaisesRegex(ValueError, "目录已改变"):
            core.prepare_stream(device, app=App("Browser", 7), native=["moonlight"], capabilities=CAPS, runner=run)
        self.assertEqual([argv[1] for argv in calls], ["list", "list"])
        with self.assertRaisesRegex(ValueError, "目录已改变"):
            select_live(App("Browser", 7), ())
        with self.assertRaisesRegex(ValueError, "目录已改变"):
            select_live(App("Browser", 7), (App("Editor", 7),))

    def test_live_unique_name_is_used_without_quitting_host_app(self):
        device = core.Device("主机", "desk.local")
        catalog = CATALOG_HEADER + '"浏览器",7,false,false,false,true,""\n'
        prepared = core.prepare_stream(device, app=7, native=["moonlight"], capabilities=CAPS,
                                       runner=lambda *_, **__: core.NativeResult(0, catalog))
        argv, app = prepared.argv, prepared.app
        self.assertEqual(argv[:4], ["moonlight", "stream", "desk.local", "浏览器"])
        self.assertEqual(app.id, 7)
        self.assertIn("--no-quit-after", argv)
        self.assertNotIn("quit", argv)

    def test_old_client_keeps_plain_list_and_rejects_unsupported_catalog(self):
        old = core.NativeCapabilities("5.0.0", STREAM_FLAGS, frozenset())
        device = core.Device("主机", "desk.local")
        self.assertEqual(core.command("list", device, native=["moonlight"], capabilities=old),
                         ["moonlight", "list", "desk.local"])
        runner = unittest.mock.Mock(side_effect=AssertionError("must not query an unsupported CSV interface"))
        with self.assertRaisesRegex(ValueError, "--csv"):
            core.load_catalog(device, native=["moonlight"], capabilities=old, runner=runner)
        runner.assert_not_called()

    def test_probe_uses_version_and_advertised_flags(self):
        core._CAPABILITIES.clear()
        requests = []

        def run(argv, **_):
            requests.append(argv)
            if argv[-1] == "--version":
                return core.NativeResult(0, "Moonlight 6.1.0\n")
            return core.NativeResult(0, "  --csv          Print as CSV\n" if argv[-2] == "list" else
                                     "  --fps <fps>    Specify FPS\n  --no-quit-after  Do not quit\n")

        caps = core.native_capabilities(["/nonexistent/test-moonlight"], runner=run)
        self.assertEqual(caps.version, "6.1.0")
        self.assertEqual(caps.list_options, frozenset(("csv",)))
        self.assertEqual(caps.stream_options, frozenset(("fps", "no-quit-after")))
        self.assertEqual(len(requests), 4)
        self.assertFalse(caps.bridge)
        self.assertIs(core.native_capabilities(["/nonexistent/test-moonlight"], runner=run), caps)
        self.assertEqual(len(requests), 4)
        with self.assertRaisesRegex(ValueError, "版本"):
            core.native_capabilities(["/nonexistent/wrong-client"], runner=lambda *_, **__: core.NativeResult(0, "unknown"))

    def test_an_advertised_bridge_without_name_guard_cannot_fall_back(self):
        def run(argv, **_):
            if argv[-1] == "--version":
                return core.NativeResult(0, "Moonlight 6.2.0\n")
            if argv[-1] == "--help":
                return core.NativeResult(0, "--csv  \n")
            return core.NativeResult(0, json.dumps({"protocol": "farloom-native", "protocol_version": 1,
                "request_id": argv[-1], "state": "capabilities", "native_version": "6.2.0",
                "app_id_domain": "signed-int32-nonzero", "control_transport": "private-stdin-pipe-jsonl",
                "streaming_evidence": "native-render-statistics", "commands": ["capabilities", "inspect", "start", "resume"],
                "controls": ["cancel", "disconnect"], "atomic_session_compare": False, "remote_quit": False,
                "start_by_id": True, "resume_only": True, "authenticated_inspect": True}))

        with self.assertRaisesRegex(ValueError, "身份、恢复和渲染"):
            core.native_capabilities(["/nonexistent/test-unguarded-bridge"], runner=run)


class ConnectionSettingsTests(unittest.TestCase):
    def test_display_result_belongs_to_the_live_request_and_confirms_the_stable_id(self):
        app = App("Desktop", 1)
        snapshot = core.HostSnapshot("test-host", "Test", "ready", 0, (app,))
        caps = core.NativeCapabilities("6.2.0", STREAM_FLAGS, CAPS.list_options, bridge=True, display_picker=True)
        session = core.NativeSession(core.PreparedStream([], app, caps, snapshot, "session"), ConnectionSettings())
        with self.assertRaises(ValueError):
            session.control("read_displays")
        session.snapshot, session.rendered = snapshot, True
        active = dict(id="DP-2", name="Panel", index=2, width=1280, height=720, current=True)
        def result(outputs):
            token = json.loads(session.control("switch_display", display_id="DP-2"))["control_id"]
            return json.dumps(dict(protocol="farloom-native", protocol_version=1, request_id="session", host_uuid="test-host",
                                   app_id=1, control_id=token, state="display_result", status=200, displays=outputs))
        valid = result([active])
        self.assertEqual(session.consume(valid)["displays"], [active])
        with self.assertRaises(ValueError):
            session.consume(valid)
        for outputs in ([], [dict(active, id="DP-1")], [active, active], [dict(active, width=True)]):
            with self.subTest(outputs=outputs), self.assertRaises(ValueError):
                session.consume(result(outputs))

    def test_zero_window_is_observation_only_after_first_render(self):
        settings = ConnectionSettings(width=2560, height=1440, fps=60, bitrate_kbps=20000, codec="HEVC")
        app = App("Desktop", 1)
        host = core.HostSnapshot("bench", "Bench", "ready", 0, (app,))
        for resume in (False, True):
            session = core.NativeSession(core.PreparedStream([], app, CAPS, host, "sample", resume), settings)
            session.snapshot = host
            event = dict(protocol="farloom-native", protocol_version=1, request_id="sample", host_uuid="bench", app_id=1,
                         requested=dict(width=2560, height=1440, fps=60, bitrate_kbps=20000, video_codec="hevc"),
                         negotiated=dict(width=2560, height=1440, fps=None, fps_source="not_reported_by_protocol",
                                         dimensions_source="decoded_avframe", codec_source="rtsp_negotiation",
                                         codec="hevc", video_format=256, hardware_decoder=False),
                         rendered_frames=0, render_fps=0, received_fps=2, network_drop_pct=0, sample_duration_us=1000000)
            first = "resumed" if resume else "streaming"
            for state in (first, "statistics"):
                with self.assertRaises(ValueError):
                    session.consume(json.dumps(dict(event, state=state)))
                self.assertFalse(session.rendered)
            session.consume(json.dumps(dict(event, state=first, rendered_frames=1, render_fps=1)))
            session.consume(json.dumps(dict(event, state="statistics")))
            self.assertTrue(session.rendered)
            for invalid in ({"render_fps": 1}, {"rendered_frames": 1}, {"sample_duration_us": 0},
                            {"rendered_frames": -1}, {"host_uuid": "other"}, {"app_id": 2}):
                with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                    session.consume(json.dumps(dict(event, state="statistics", **invalid)))

    def test_validation_rejects_bad_values_without_changing_store(self):
        for changes in ({"width": True}, {"fps": 481}, {"bitrate_kbps": 0}, {"codec": "secret-codec"},
                        {"stats": "yes"}, {"system_keys": "sometimes"}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                ConnectionSettings(**changes)
        with self.assertRaises(ValueError):
            ConnectionSettings.from_record({"fps": 120})

    def test_custom_settings_persist_and_presets_remain_compatible(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "devices.json"
            store = core.DeviceStore(path)
            old = core.Device("主机", "desk.local", "ultra")
            store.put(old)
            self.assertEqual(json.loads(path.read_text())["version"], 1)
            self.assertNotIn("settings", old.record())
            custom = core.Device(old.name, old.address, old.profile,
                                 ConnectionSettings(width=2560, height=1440, fps=120, bitrate_kbps=35000,
                                                    codec="HEVC", decoder="hardware", stats=True))
            store.put(custom, previous=old.address)
            self.assertEqual(json.loads(path.read_text())["version"], 2)
            self.assertEqual(core.DeviceStore(path).all(), [custom])
            argv = core.command("stream", custom, native=["moonlight"], capabilities=CAPS)
            self.assertEqual(argv[argv.index("--bitrate") + 1], "35000")
            self.assertIn("--performance-overlay", argv)
            store.put(old, previous=old.address)
            self.assertEqual(core.DeviceStore(path).all(), [old])
            self.assertEqual(json.loads(path.read_text())["version"], 1)

    def test_settings_only_use_supported_native_options(self):
        limited = core.NativeCapabilities("6.0.0", STREAM_FLAGS - {"video-decoder"}, frozenset(("csv",)))
        device = core.Device("主机", "desk.local", settings=ConnectionSettings(decoder="hardware"))
        with self.assertRaisesRegex(ValueError, "--video-decoder"):
            core.command("stream", device, native=["moonlight"], capabilities=limited)
