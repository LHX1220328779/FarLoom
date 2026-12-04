"""Real GTK workflows on a private Unix-socket display; never launch Moonlight."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import Mock, call, patch


PRIVATE = __name__ == "__main__" and sys.argv[1:] == ["--private-gtk"]


class PrivateDisplayTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("broadwayd"), "需要 GTK 3 的私有测试显示 broadwayd")
    def test_native_workflows(self):
        with tempfile.TemporaryDirectory() as home:
            env = {**os.environ, "HOME": home, "XDG_RUNTIME_DIR": home, "XDG_CONFIG_HOME": home + "/cfg",
                   "XDG_DATA_HOME": home + "/data", "XDG_CACHE_HOME": home + "/cache", "XDG_STATE_HOME": home + "/state",
                   "GDK_BACKEND": "broadway", "BROADWAY_DISPLAY": ":1", "NO_AT_BRIDGE": "1", "GTK_MODULES": "", "GTK_IM_MODULE": "gtk-im-context-simple",
                   "GTK_USE_PORTAL": "0", "GSETTINGS_BACKEND": "memory", "GIO_USE_VFS": "local", "G_DEBUG": "fatal-criticals",
                   "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + home + "/no-session-bus", "FARLOOM_MOONLIGHT": home + "/not-a-client",
                   "FARLOOM_RUNTIME": home + "/not-a-runtime"}
            for key in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_STARTER_ADDRESS", "DBUS_STARTER_BUS_TYPE"):
                env.pop(key, None)
            socket = Path(home, "test-display.sock")
            display = subprocess.Popen(["broadwayd", f"--unixsocket={socket}", ":1"], env=env, cwd=home,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                deadline = time.monotonic() + 3
                while not socket.exists() and display.poll() is None and time.monotonic() < deadline:
                    time.sleep(.02)
                self.assertTrue(socket.exists(), "broadwayd did not create its private socket")
                argv = ["/usr/bin/python3", "-I", "-B", str(Path(__file__).resolve()), "--private-gtk"]
                if shutil.which("dbus-run-session"):
                    argv = ["dbus-run-session", "--", *argv]
                p = subprocess.run(argv, env=env, cwd=home, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, timeout=50, text=True, errors="replace")
                self.assertEqual(p.returncode, 0, p.stdout)
            finally:
                display.terminate()
                display.wait(timeout=3)


# Importing Gtk initializes its display backend. Only do that inside the isolated child.
if PRIVATE:
    assert os.environ.get("GDK_BACKEND") == "broadway" and not os.environ.get("DISPLAY")
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from farloom import core, gui
    from farloom.apps import App
    from farloom.settings import ConnectionSettings
    from gi.repository import GLib, Gtk
    CATALOG_HEADER = "Name, ID, HDR Support, App Collection Game, Hidden, Direct Launch, Boxart URL\n"
    CATALOG = CATALOG_HEADER + '"Desktop",1,false,false,false,true,""\n'
    CAPS = core.NativeCapabilities("6.2.0", frozenset(("resolution", "fps", "bitrate", "video-codec", "video-decoder",
                "display-mode", "audio-config", "capture-system-keys", "frame-pacing", "no-frame-pacing", "vsync",
                "no-vsync", "audio-on-host", "no-audio-on-host", "performance-overlay", "no-performance-overlay",
                "absolute-mouse", "no-quit-after")), frozenset(("csv",)))


class NativeCases(unittest.TestCase if PRIVATE else object):
    def setUp(self):
        window_size = patch.object(gui.Console, "DEFAULT_SIZE", (660, 500))
        window_size.start()
        self.addCleanup(window_size.stop)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.store = core.DeviceStore(Path(self.tmp.name, "devices.json"))
        self.a = core.Device("工作站", "desk.local")
        self.b = core.Device("书房", "study.local", "relay")
        self.window = None
        for name in ("native_client", "diagnose"):
            stub = patch.object(core, name, side_effect=AssertionError(f"未请求的动作：{name}"))
            setattr(self, name, stub.start())
            self.addCleanup(stub.stop)
        capabilities = patch.object(core, "native_capabilities", return_value=CAPS)
        self.capabilities = capabilities.start()
        self.addCleanup(capabilities.stop)

    def wait(self, predicate, timeout=4):
        loop = GLib.MainContext.default()
        deadline = time.monotonic() + timeout
        while True:
            while loop.pending():
                loop.iteration(False)
            if predicate():
                return
            if time.monotonic() >= deadline:
                self.fail("GTK 工作流未按时完成")
            time.sleep(.008)

    def ready(self):
        self.wait(lambda: not self.window._db_busy and self.window.task is None)

    def open(self, *devices, homepage=True):
        for device in devices:
            self.store.put(device)
        self.window = gui.Console(None, self.store)
        self.ready()
        if devices and homepage:
            self.show_device(0)
        return self.window

    def show_device(self, index):
        row = self.window.rows.get_row_at_index(index)
        self.window.rows.emit("row-activated", row)
        return row

    def tearDown(self):
        if self.window:
            if self.window.task:
                self.window._cancel()
                self.ready()
            if not self.window._disposed:
                self.window.destroy()

    def fake(self, program, *, catalog=None):
        self.native_client.side_effect = None
        if catalog is not False:
            metadata = CATALOG if catalog is None else catalog
            program = ("import sys\nif len(sys.argv)>1 and sys.argv[1]=='list':\n"
                       f" print({metadata!r},end=''); sys.exit(0)\n" + program)
        self.native_client.return_value = [sys.executable, "-I", "-u", "-c", program]

    def dialog(self, kind):
        dialogs = [w for w in Gtk.Window.list_toplevels() if isinstance(w, kind) and w.get_visible()]
        self.assertEqual(len(dialogs), 1)
        return dialogs[0]

    def test_application_activation(self):
        titles = []

        def stop():
            for win in Gtk.Window.list_toplevels():
                if isinstance(win, gui.Console) and win.get_visible() and not win._db_busy:
                    titles.append(win.get_title())
                    win.close()
                    return False
            return True

        GLib.timeout_add(35, stop)
        self.assertEqual(gui.main([]), 0)
        self.assertEqual(titles, ["远岚"])
        self.native_client.assert_not_called()
        self.diagnose.assert_not_called()

    def test_device_editor_resolution_tiers_and_confirmed_removal(self):
        w = self.open()
        self.assertEqual(w.pages.get_visible_child_name(), "empty")
        w.empty_button.clicked()
        edit = self.dialog(gui.DeviceDialog)
        self.assertEqual([row[1] for row in edit.combo.get_model()], ["720p", "1080p", "2k", "4k"])
        for tier, request in (("720p", "720P"), ("1080p", "1080P"), ("2k", "2K"), ("4k", "4K")):
            self.assertTrue(edit.combo.set_active_id(tier))
            self.assertIn(request, edit.combo.get_active_text())
        edit.combo.set_active_id("1080p")
        edit.name_entry.set_text(self.a.name)
        edit.address_entry.set_text("https://not-an-address")
        edit.response(Gtk.ResponseType.OK)
        self.assertTrue(edit.problem.get_visible())
        self.assertEqual(self.store.all(), [])
        edit.address_entry.set_text(self.a.address)
        edit.response(Gtk.ResponseType.OK)
        self.ready()
        self.a = core.Device(self.a.name, self.a.address, settings=ConnectionSettings(bitrate_kbps=20000))
        self.assertEqual(self.store.all(), [self.a])
        self.assertEqual(w.pages.get_visible_child_name(), "device")
        w.back_button.clicked()
        w.add_button.clicked()
        edit = self.dialog(gui.DeviceDialog)
        edit.name_entry.set_text(self.b.name)
        edit.address_entry.set_text(self.a.address)
        edit.response(Gtk.ResponseType.OK)
        self.ready()
        self.assertIn("已经", edit.problem.get_text())
        edit.address_entry.set_text(self.b.address)
        edit.combo.set_active_id("720p")
        edit.response(Gtk.ResponseType.OK)
        self.ready()
        self.b = core.Device(self.b.name, self.b.address, settings=ConnectionSettings(width=1280, height=720, bitrate_kbps=20000))
        self.assertEqual(w.selected, self.b)
        w.edit_button.clicked()
        edit = self.dialog(gui.DeviceDialog)
        edit.name_entry.set_text("书房主机")
        edit.address_entry.set_text("new.local")
        edit.response(Gtk.ResponseType.OK)
        self.ready()
        w.quality.set_active_id("2k")
        self.ready()
        self.assertEqual(self.store.all(), [self.a, core.Device("书房主机", "new.local",
                         settings=ConnectionSettings(width=2560, height=1440, bitrate_kbps=20000))])
        self.assertIn("2560", w.specs.get_text())
        w.back_button.clicked()
        self.show_device(0)
        self.assertEqual(w.quality.get_active_id(), "1080p")
        w.remove_button.clicked()
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.CANCEL)
        self.assertEqual(len(self.store.all()), 2)
        w.remove_button.clicked()
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.ACCEPT)
        self.ready()
        self.assertEqual(len(self.store.all()), 1)
        self.assertIsNone(w.selected)
        self.assertEqual(w.pages.get_visible_child_name(), "list")
        self.assertEqual(w.rows.get_row_at_index(0).device.address, "new.local")
        self.native_client.assert_not_called()
        self.diagnose.assert_not_called()

    def test_corrupt_store_and_slow_save(self):
        self.store.path.write_text("broken")
        w = self.open()
        self.assertIn("无法读取", w.empty_title.get_text())
        self.assertFalse(w.add_button.get_sensitive())
        self.assertEqual(self.store.path.read_text(), "broken")
        self.store.path.unlink()
        self.store.put(self.a)
        w.reload_button.clicked()
        self.ready()
        self.show_device(0)
        gate = threading.Event()
        original = self.store.put

        def slow(*args, **kwargs):
            gate.wait(3)
            original(*args, **kwargs)

        with patch.object(self.store, "put", side_effect=slow):
            w.quality.set_active_id("4k")
            self.assertTrue(w._db_busy)
            self.assertFalse(w.action_buttons["stream"].get_sensitive())
            ticks = []
            GLib.idle_add(lambda: ticks.append(True))
            self.wait(lambda: ticks, timeout=.8)
            gate.set()
            self.ready()
        self.assertEqual(self.store.all()[0].settings.width, 3840)
        with patch.object(self.store, "put", side_effect=OSError("只读")):
            w.quality.set_active_id("2k")
            self.ready()
        self.assertEqual(w.quality.get_active_id(), "4k")
        self.assertIn("未保存", w.status_title.get_text())

    def test_live_pair_pin_is_not_retained(self):
        w = self.open(self.a)
        self.fake("import os,sys,time; assert sys.argv[1:] == ['pair','desk.local']; "
                  "os.write(1,b'client ready\\n'); os.write(2,b'PIN: 73'); time.sleep(.15); "
                  "os.write(2,b'14'); time.sleep(12)")
        w.action_buttons["pair"].clicked()
        self.assertFalse(w.action_buttons["stream"].get_sensitive())
        self.assertTrue(w.cancel_button.get_visible())
        self.wait(lambda: "7314" in w.status_title.get_text())
        self.assertIn("client ready", w._last_output)
        self.assertTrue(w.trace.get_expanded())
        w.cancel_button.clicked()
        self.ready()
        self.assertEqual(w.status_title.get_text(), "已取消")
        self.assertNotIn("7314", w._last_output + w.activity_text.get_text() + self.store.path.read_text())
        self.assertTrue(w.action_buttons["pair"].get_sensitive())

    def test_discovery_pair_action_reaches_pairing_and_preserves_existing_preferences(self):
        from farloom import discovery
        w = self.open(self.a, homepage=False)
        self.fake("import sys; assert sys.argv[1:]==['pair','study.local']; print('PIN: 7314')")
        with patch.object(discovery, "nearby", return_value=[self.a, self.b]):
            w.discover_nearby()
            self.ready()
            dialog = self.dialog(Gtk.Dialog)
            dialog.response(Gtk.ResponseType.CANCEL)
            self.assertEqual(self.store.all(), [self.a])
            self.native_client.assert_not_called()
            w.discover_nearby()
            self.ready()
            dialog = self.dialog(Gtk.Dialog)
            choices = next(child for child in dialog.get_content_area().get_children()
                           if isinstance(child, Gtk.ComboBoxText))
            self.wait(lambda: len(choices.get_model()) == 2)
            choices.set_active(1)
            dialog.response(Gtk.ResponseType.OK)
            self.ready()
        self.assertEqual(w.selected, self.b)
        self.assertEqual(self.store.all(), [self.a, self.b])
        self.native_client.assert_called_once()
        self.assertEqual(w.status_title.get_text(), "配对流程已结束")
        self.assertNotIn("7314", w._last_output + w.activity_text.get_text())
        self.assertNotIn(self.b.address, w._observations)
        self.fake("import sys; assert sys.argv[1:]==['pair','study.local']")
        advertised = core.Device("名称更新", self.b.address)
        with patch.object(discovery, "nearby", return_value=[advertised]):
            w.discover_nearby()
            self.ready()
            dialog = self.dialog(gui.PairDialog)
            self.wait(lambda: bool(dialog.devices))
            dialog.choices.set_active(0)
            dialog.response(Gtk.ResponseType.OK)
            self.ready()
        self.assertEqual(w.selected, self.b)
        self.assertEqual(self.store.all(), [self.a, self.b])

    def test_pair_confirmation_requires_authenticated_native_state(self):
        w = self.open(self.a)
        self.fake("import sys; assert sys.argv[1:]==['pair','desk.local']")
        self.capabilities.return_value = core.NativeCapabilities(CAPS.version, CAPS.stream_options,
                                                                 CAPS.list_options, bridge=True)
        snapshot = core.HostSnapshot("host-identity", "工作站", "ready", 0, (App("Desktop", 1),))
        with patch.object(core, "inspect_host", return_value=snapshot) as inspect:
            w.action_buttons["pair"].clicked()
            self.ready()
            self.assertEqual(w.status_title.get_text(), "配对已确认")
            self.assertEqual(w._observations[self.a.address], gui.READY)
            self.assertEqual(w._snapshots[self.a.address], snapshot)
            self.assertIs(w.get_focus(), w.action_buttons["stream"])
            self.assertEqual(inspect.call_args.kwargs["expected_uuid"], None)
            inspect.side_effect = ValueError("主机身份已改变")
            w.action_buttons["pair"].clicked()
            self.ready()
            self.assertEqual(inspect.call_args.kwargs["expected_uuid"], snapshot.host_uuid)
            self.assertTrue(w._results[self.a.address][0].error)
            self.assertEqual(w._observations[self.a.address], gui.UNKNOWN)
            self.assertNotEqual(w.status_title.get_text(), "配对已确认")

    def test_stream_is_a_real_command_and_reports_failure(self):
        w = self.open(self.a, self.b)
        self.fake("import json,sys,time; print(json.dumps(sys.argv[1:])); time.sleep(.25); "
                  "print('Failed to connect to desk.local',file=sys.stderr); sys.exit(3)")
        self.assertFalse(w.cancel_button.get_visible())
        w.action_buttons["stream"].clicked()
        self.assertIn("已请求", w.status_title.get_text())
        self.assertFalse(w.rows.get_row_at_index(1).quick.get_sensitive())
        task = w.task
        w.start_action("list")
        self.assertIs(w.task, task)
        self.ready()
        self.assertIn('"stream", "desk.local", "Desktop"', w._last_output)
        self.assertIn("Failed to connect", w._last_output)
        self.assertIn("无法联系", w.status_title.get_text())
        self.assertTrue(w.trace.get_expanded())
        self.assertIn("进入桌面", w.activity_text.get_text())
        w.back_button.clicked()
        self.show_device(1)
        self.assertFalse(w.activity.get_visible())
        self.assertFalse(w.trace.get_visible())
        self.diagnose.assert_not_called()

    def test_list_uses_stdout_and_diagnose_is_explicit(self):
        w = self.open(self.a, self.b)
        w.back_button.clicked()
        self.show_device(1)
        self.diagnose.assert_not_called()
        catalog = CATALOG + '"Steam",2,false,false,false,true,""\n'
        self.fake("import sys; assert sys.argv[1:] == ['list','study.local','--csv']; "
                  f"print({catalog!r}); print('a diagnostic',file=sys.stderr)", catalog=False)
        w.action_buttons["list"].clicked()
        self.ready()
        self.assertIn("已列出 Desktop", w.status_title.get_text())
        self.assertIn("a diagnostic", w._last_output)
        self.diagnose.assert_not_called()
        gate = threading.Event()
        self.diagnose.side_effect = lambda _: (gate.wait(3), {"route": "relay", "detail": "测试路径"})[1]
        w.action_buttons["diagnose"].clicked()
        self.assertTrue(w.spinner.get_visible())
        self.wait(lambda: self.diagnose.called)
        self.diagnose.assert_called_once_with(self.b.address)
        gate.set()
        self.ready()
        self.assertIn("中继", w.status_title.get_text())
        self.assertEqual(w.status_detail.get_text(), "测试路径")
        self.assertFalse(w.trace.get_visible())

    def test_command_errors_and_bounded_output(self):
        w = self.open(self.a)
        self.native_client.side_effect = FileNotFoundError()
        w.action_buttons["stream"].clicked()
        self.ready()
        self.assertEqual(w.status_title.get_text(), "找不到 Moonlight")
        self.fake("import sys; print('a'*30000); print('Computer has not been paired.', file=sys.stderr); sys.exit(2)")
        w.action_buttons["stream"].clicked()
        self.ready()
        self.assertLessEqual(len(w._last_output), gui.TAIL_LIMIT)
        self.assertIn("配对", w.status_title.get_text())
        self.assertIn("当前会话", gui._client_result("stream", 2, "another session", "").detail)

    def test_close_confirmation_and_process_group_cleanup(self):
        w = self.open(self.a)
        self.fake("import os,signal,sys,subprocess,time; "
                  "subprocess.Popen([sys.executable,'-I','-u','-c',\"import os,signal,time; signal.signal(signal.SIGTERM,signal.SIG_IGN); print('helper',os.getpid()); time.sleep(15)\"]); "
                  "print('leader',os.getpid()); time.sleep(15)")
        w.action_buttons["stream"].clicked()
        self.wait(lambda: "helper " in w._last_output)
        pids = [int(line.split()[1]) for line in w._last_output.splitlines()]
        self.assertEqual(len(pids), 2)
        w.close()
        self.wait(lambda: w._close_dialog is not None)
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.CANCEL)
        self.assertFalse(w.task.stop_requested.is_set())
        w.close()
        self.wait(lambda: w._close_dialog is not None)
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.ACCEPT)
        self.assertTrue(w._closing)
        self.wait(lambda: w._disposed)
        for pid in pids:
            stat = Path(f"/proc/{pid}/stat")
            self.wait(lambda: not stat.exists() or stat.read_text().split()[2] == "Z")

    def test_host_window_and_close_veto(self):
        from farloom import host, host_gui
        w = self.open()
        with patch.object(host, "displays", return_value=[]):
            w.host_button.clicked()
            host_window = w._farloom_host
            self.wait(lambda: not host_window.busy)
            w.host_button.clicked()
            self.assertIs(host_window, w._farloom_host)
        with patch.object(host_gui, "close_for_parent", return_value=False) as guard:
            self.assertTrue(w._delete())
            guard.assert_called_once_with(w)
            self.assertTrue(host_window.get_visible())
        w.close()
        self.wait(lambda: w._disposed and not host_window.alive)

    def test_bundled_host_prepares_itself_and_pairing_only_asks_for_client_and_pin(self):
        from farloom import host_gui, managed_host
        w = self.open()
        manager = Mock()
        manager.cancelled = threading.Event()
        manager.start.return_value = "192.168.1.20"
        manager.proc.poll.return_value = None
        manager.pending.return_value = [{"id": "a" * 32, "name": "First"},
                                        {"id": "b" * 32, "name": "Selected phone"}]
        manager.close.side_effect = lambda: setattr(manager.proc.poll, "return_value", 0)
        with patch.object(host_gui.runtime, "available", return_value=True), \
                patch.object(managed_host, "ManagedHost", return_value=manager):
            w.host_button.clicked()
            hwnd = w._farloom_host
            self.wait(lambda: not hwnd.busy)
            manager.start.assert_called_once_with()
            self.assertIn("已准备好", hwnd.status.get_text())
            self.assertTrue(hwnd.buttons["approve"].get_sensitive())
            answers, errors, entries = [], [], []
            deadline = time.monotonic() + 3
            def answer():
                dialogs = [dlg for dlg in Gtk.Window.list_toplevels()
                           if isinstance(dlg, Gtk.Dialog) and dlg.get_transient_for() is hwnd and dlg.get_visible()]
                if not dialogs:
                    return time.monotonic() < deadline
                dialog = dialogs[0]
                try:
                    grid = next(c for c in dialog.get_content_area().get_children() if isinstance(c, Gtk.Grid))
                    fields = {c.get_accessible().get_name(): c for c in grid.get_children() if not isinstance(c, Gtk.Label)}
                    self.assertEqual(set(fields), {"请求设备", "另一台设备显示的 PIN"})
                    fields["请求设备"].set_active(1)
                    entry = fields["另一台设备显示的 PIN"]
                    entry.set_text("0437")
                    self.assertFalse(entry.get_visibility())
                    entries.append(entry)
                    answers.append(dialog.get_title())
                    dialog.response(Gtk.ResponseType.OK)
                except Exception as exc:
                    errors.append(exc)
                    dialog.response(Gtk.ResponseType.CANCEL)
                return False
            GLib.timeout_add(15, answer)
            hwnd.buttons["approve"].clicked()
            self.wait(lambda: errors or (answers and not hwnd.busy))
            if errors:
                raise errors[0]
            self.assertEqual(answers, ["配对设备"])
            manager.approve.assert_called_once_with("b" * 32, "0437")
            self.assertEqual(entries[0].get_text(), "")
            self.assertNotIn("0437", hwnd.status.get_text())
            hwnd.destroy()
            self.wait(lambda: manager.close.called)

    def test_host_stop_requires_explicit_consent(self):
        from farloom import host
        w = self.open()
        with patch.object(host, "displays", return_value=[]):
            w.host_button.clicked()
            hwnd = w._farloom_host
            self.wait(lambda: not hwnd.busy)
        hwnd.proc, hwnd.mode = Mock(), "run"
        hwnd.proc.poll.return_value = None
        proc = hwnd.proc

        def respond(response):
            dialog = next((item for item in Gtk.Window.list_toplevels()
                           if isinstance(item, Gtk.MessageDialog) and item.get_transient_for() is hwnd), None)
            if not dialog:
                return GLib.SOURCE_CONTINUE
            dialog.response(response)
            return GLib.SOURCE_REMOVE

        GLib.idle_add(respond, Gtk.ResponseType.CANCEL)
        hwnd.confirm_stop()
        proc.terminate.assert_not_called()
        GLib.idle_add(respond, Gtk.ResponseType.OK)
        hwnd.confirm_stop()
        proc.terminate.assert_called_once_with()
        proc.poll.return_value = 0
        self.assertFalse(hwnd.watch())
        self.assertEqual(hwnd.status.get_text(), "本次服务已停止")

    def test_host_initializes_selected_output_but_missing_sunshine_blocks_start(self):
        from farloom import host
        w = self.open()
        config_home = Path(self.tmp.name, "init-config")
        with patch.dict(os.environ, {"XDG_CONFIG_HOME": str(config_home)}), \
             patch.object(host, "displays", return_value=[("eDP-1", True), ("DP-4", False)]):
            w.host_button.clicked()
            hw = w._farloom_host
            self.wait(lambda: not hw.busy)
            self.assertEqual(hw.display.get_active_id(), "eDP-1")
            self.assertTrue(hw.display.set_active_id("DP-4"))
            self.assertEqual(hw.encoder.get_active_id(), "auto")
            self.assertTrue(hw.encoder.set_active_id("software"))
            self.assertTrue(hw.encoder.set_active_id("vaapi"))
            self.assertTrue(hw.buttons["init"].get_sensitive())
            hw.buttons["init"].clicked()
            self.wait(lambda: not hw.busy)

            dest = config_home / "farloom/host/sunshine"
            config = (dest / "sunshine.conf").read_text()
            self.assertIn("\noutput_name = DP-4\n", config)
            self.assertNotIn("eDP-1", config)
            self.assertIn("\nencoder = vaapi\n", config)
            self.assertEqual(json.loads((dest / "apps.json").read_text())["apps"], [{"name": "Desktop"}])
            self.assertIn("已保存", hw.status.get_text())
            self.assertTrue(hw.buttons["setup"].get_sensitive())

            missing = subprocess.CalledProcessError(1, ["dpkg-query"])
            with patch.object(host, "check_desktop"), \
                 patch.object(subprocess, "run", side_effect=missing) as lookup, \
                 patch.object(subprocess, "Popen", side_effect=AssertionError("Unexpected Sunshine launch")) as spawn:
                hw.buttons["setup"].clicked()
                self.wait(lambda: not hw.busy)
                lookup.assert_called_once()
                self.assertEqual(lookup.call_args.args[0][0], "dpkg-query")
                spawn.assert_not_called()
            self.assertIsNone(hw.proc)
            self.assertFalse(hw.buttons["web"].get_sensitive())
            self.assertIn("Sunshine", hw.status.get_text())
            self.assertIn(host.HOST_DEB_VERSION, hw.status.get_text())

    def test_host_approval_masks_credentials_and_posts_only_selected_request(self):
        from farloom import host
        w = self.open()
        username, password, pin = "test-local-admin", "test-only-secret", "0437"
        rows = [{"id": "a" * 32, "name": "首个设备", "address": "100.64.0.20"},
                {"id": "b" * 32, "name": "指定设备", "address": "100.64.0.21"}]
        config_home = Path(self.tmp.name, "approval-config")
        with patch.dict(os.environ, {"XDG_CONFIG_HOME": str(config_home)}), \
             patch.object(host, "displays", return_value=[]), \
             patch.object(host, "tail_address", return_value="100.64.0.12"), \
             patch.object(host, "Admin", autospec=True) as admin:
            dest = host.init("DP-4")
            request = admin.return_value.request
            request.side_effect = [{"pairings": rows}, {"csrf_token": "test-token"}, {"status": True}]
            w.host_button.clicked()
            hw = w._farloom_host
            self.wait(lambda: not hw.busy)
            self.assertTrue(hw.buttons["approve"].get_sensitive())
            answered, entries, errors = [], [], []
            deadline = time.monotonic() + 3

            # form() runs a nested GTK loop; answer each shown dialog on that loop.
            def answer_form():
                dialogs = [dlg for dlg in Gtk.Window.list_toplevels()
                           if isinstance(dlg, Gtk.Dialog) and dlg.get_transient_for() is hw and dlg.get_visible()]
                if not dialogs:
                    return time.monotonic() < deadline
                dlg = dialogs[0]
                try:
                    grid = next(c for c in dlg.get_content_area().get_children() if isinstance(c, Gtk.Grid))
                    fields = {c.get_accessible().get_name(): c for c in grid.get_children() if not isinstance(c, Gtk.Label)}
                    if not answered:
                        self.assertEqual(dlg.get_title(), "本机管理身份")
                        fields["用户名"].set_text(username)
                        secret, value = fields["密码"], password
                    else:
                        self.assertEqual(dlg.get_title(), "核对客户端")
                        choices = fields["请求设备"]
                        self.assertEqual(choices.get_active(), 0)
                        choices.set_active(1)
                        self.assertIn(rows[1]["name"], choices.get_active_text())
                        self.assertIn(rows[1]["address"], choices.get_active_text())
                        secret, value = fields["客户端 PIN"], pin
                    secret.set_text(value)
                    self.assertFalse(secret.get_visibility())
                    self.assertNotIn(value, secret.get_layout().get_text())
                    entries.extend(c for c in fields.values() if isinstance(c, Gtk.Entry))
                    answered.append(dlg.get_title())
                    dlg.response(Gtk.ResponseType.OK)
                except Exception as exc:
                    errors.append(exc)
                    dlg.response(Gtk.ResponseType.CANCEL)
                return len(answered) < 2 and not errors

            GLib.timeout_add(15, answer_form)
            hw.buttons["approve"].clicked()
            self.wait(lambda: errors or (len(answered) == 2 and not hw.busy))
            if errors:
                raise errors[0]
            admin.assert_called_once_with("100.64.0.12", dest / "credentials/cacert.pem", username, password)
            self.assertEqual(request.call_args_list, [call("GET", "/api/pin"), call("GET", "/api/csrf-token"),
                             call("POST", "/api/pin", {"pairing_id": rows[1]["id"], "name": rows[1]["name"], "pin": pin}, "test-token")])
            self.assertEqual([entry.get_text() for entry in entries], ["", "", ""])
            status = hw.status.get_text()
            self.assertIn("已向所选客户端提交 PIN", status)
            for value in (username, password, pin):
                self.assertNotIn(value, status)

    def test_wrapper_exits_before_native_client(self):
        w = self.open(self.a)
        self.fake("import subprocess,sys; subprocess.Popen([sys.executable,'-I','-u','-c',"
                  "\"import time; time.sleep(.8); print('native child ready'); time.sleep(10)\"])" )
        w.action_buttons["stream"].clicked()
        self.wait(lambda: "native child ready" in w._last_output)
        self.assertTrue(w.cancel_button.get_sensitive())
        w.cancel_button.clicked()
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.ACCEPT)
        self.ready()
        self.assertEqual(w.status_title.get_text(), "已取消")

    def test_device_home_quick_connect_and_return_do_not_interrupt_operation(self):
        w = self.open(self.a, self.b, homepage=False)
        self.assertEqual(w.pages.get_visible_child_name(), "list")
        self.assertIsNone(w.selected)
        first = self.show_device(0)
        self.assertEqual(w.selected, self.a)
        self.assertEqual(w.status_title.get_text(), "尚未验证")
        self.assertEqual(w.pages.get_visible_child_name(), "device")
        self.assertIs(w.get_focus(), w.back_button)
        w.back_button.clicked()
        self.assertIs(w.get_focus(), first)
        self.native_client.assert_not_called()
        self.diagnose.assert_not_called()

        self.fake("import sys,time; assert sys.argv[1:4] == ['stream','study.local','Desktop']; "
                  "assert '--no-quit-after' in sys.argv; print('native launched'); time.sleep(12)")
        second = w.rows.get_row_at_index(1)
        second.quick.clicked()
        self.wait(lambda: "native launched" in w._last_output)
        task = w.task
        self.assertEqual(task.device, self.b)
        self.assertEqual(w.selected, self.b)
        self.assertEqual(w.status_detail.get_text(), "正在核对目标应用。")
        self.assertEqual(w.status_title.get_text(), "已请求打开 Desktop")
        w.back_button.clicked()
        self.assertEqual(second.quick.get_tooltip_text(), "查看操作")
        self.assertFalse(first.quick.get_sensitive())
        self.assertTrue(second.quick.get_sensitive())
        self.show_device(0)
        self.assertFalse(w.cancel_button.get_visible())
        self.assertEqual(w.status_title.get_text(), "尚未验证")
        self.assertEqual(w._last_output, "")
        w.start_action("stream")
        w.back_button.clicked()
        second.quick.clicked()
        self.assertIs(w.task, task)
        self.assertEqual(w.selected, self.b)
        self.assertFalse(task.stop_requested.is_set())
        self.native_client.assert_called_once_with()
        w.cancel_button.clicked()
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.CANCEL)
        self.assertFalse(task.stop_requested.is_set())
        w.cancel_button.clicked()
        self.dialog(Gtk.MessageDialog).response(Gtk.ResponseType.ACCEPT)
        self.ready()
        self.assertEqual(w.status_title.get_text(), "已取消")

    def test_no_false_pairing_online_or_resume_status(self):
        w = self.open(self.a)
        for action, stdout, stderr, title, state in (
            ("stream", "", "Computer has not been paired.", "主机尚未配对", "待配对"),
            ("pair", "", "", "配对流程已结束", "尚未验证"),
            ("list", CATALOG + '"Offline World",2,false,false,false,true,""\n', "", "已列出 Desktop", "曾列出桌面"),
            ("stream", "", "", "Moonlight 已退出", "曾列出桌面"),
            ("stream", "", "Failed to connect to desk.local", "无法联系主机", "上次未能连接"),
        ):
            self.fake(f"import sys; print({stdout!r}); print({stderr!r}, file=sys.stderr)", catalog=False if action == "list" else None)
            w.action_buttons[action].clicked()
            self.ready()
            self.assertEqual(w.status_title.get_text(), title)
            pair_is_primary = w.action_buttons["pair"].get_style_context().has_class("suggested-action")
            self.assertEqual(pair_is_primary, state == "待配对")
            w.back_button.clicked()
            self.assertEqual(w.rows.get_row_at_index(0).state.get_text(), state)
            self.show_device(0)
            self.assertEqual(w.status_title.get_text(), title)

    def test_reloaded_rows_cannot_launch_the_old_address(self):
        w = self.open(self.a, homepage=False)
        old = w.rows.get_row_at_index(0)
        self.store.put(core.Device("新设备", "new.local"), previous=self.a.address)
        w.reload_button.clicked()
        self.ready()
        w._quick_connect(old)
        self.assertIsNone(w.task)
        self.assertIsNone(w.selected)
        self.native_client.assert_not_called()
        self.show_device(0)
        self.assertEqual(w.selected.address, "new.local")

    def test_keyboard_refresh_preserves_row_or_quick_action_by_address(self):
        window = self.open(self.a, self.b, homepage=False)
        key, modifiers = Gtk.accelerator_parse("<Primary>r")

        def refresh():
            self.assertTrue(Gtk.accel_groups_activate(window, key, modifiers))
            self.ready()
            self.assertEqual(window.pages.get_visible_child_name(), "list")
            self.assertIsNone(window.selected)

        for quick in (False, True):
            old_row = window._rows[self.b.address]
            (old_row.quick if quick else old_row).grab_focus()
            refresh()
            row = window._rows[self.b.address]
            self.assertIsNot(row, old_row)
            self.assertIs(window.get_focus(), row.quick if quick else row)
        self.store.remove(self.b.address)
        refresh()
        self.assertIs(window.get_focus(), window._rows[self.a.address])
        self.native_client.assert_not_called()
        self.diagnose.assert_not_called()

    def test_compact_window_keeps_quick_connect_and_device_actions_in_view(self):
        long_device = core.Device("开发工作站" * 12 + "站", ".".join(["a" * 60] * 3 + ["local"]))
        w = self.open(long_device, self.b, homepage=False)
        w.pages.set_transition_type(Gtk.StackTransitionType.NONE)
        w.resize(415, 305)
        self.wait(lambda: w.get_size().width <= 415 and w.get_size().height <= 305)

        def inside(widget):
            self.assertTrue(widget.get_mapped())
            x, y = widget.translate_coordinates(w, 0, 0)
            self.assertGreaterEqual(x, 0)
            self.assertGreaterEqual(y, 0)
            self.assertLessEqual(x + widget.get_allocated_width(), w.get_allocated_width())
            self.assertLessEqual(y + widget.get_allocated_height(), w.get_allocated_height())

        inside(w.rows.get_row_at_index(0).quick)
        self.show_device(0)
        self.wait(lambda: w.action_buttons["stream"].get_mapped() and w.action_buttons["stream"].get_allocated_width() > 1)
        for widget in (w.back_button, w.action_buttons["stream"], w.action_buttons["pair"], w.quality):
            inside(widget)
        self.native_client.assert_not_called()

    def test_catalog_lists_hidden_apps_and_disables_ambiguous_names(self):
        w = self.open(self.a)
        catalog = CATALOG + ('"Editor",7,true,false,false,true,""\n'
                             '"editor",8,false,false,false,true,""\n'
                             '"Hidden utility",9,false,false,true,true,""\n')
        self.fake("raise AssertionError('Only catalog was requested')", catalog=catalog)
        w.action_buttons["list"].clicked()
        self.ready()
        rows = w.app_rows.get_children()
        self.assertEqual({row.app.id for row in rows}, {1, 7, 8})
        for row in rows:
            self.assertEqual(row.launch.get_sensitive(), row.app.id == 1)
        w.show_hidden.set_active(True)
        self.assertEqual({row.app.id for row in w.app_rows.get_children()}, {1, 7, 8, 9})
        self.assertNotIn("在线", w.status_title.get_text())
        self.assertNotIn("正在运行", w.status_detail.get_text())

    def test_selected_app_launches_live_name_and_stale_row_is_ignored(self):
        w = self.open(self.a)
        marker = Path(self.tmp.name, "native-argv.json")
        catalog = CATALOG + '"Browser",7,false,false,false,true,""\n'
        self.fake(f"import json,sys; from pathlib import Path; Path({str(marker)!r}).write_text(json.dumps(sys.argv[1:]))",
                  catalog=catalog)
        w.action_buttons["list"].clicked()
        self.ready()
        row = next(row for row in w.app_rows.get_children() if row.app.id == 7)
        row.launch.clicked()
        self.ready()
        self.assertEqual(json.loads(marker.read_text())[:3], ["stream", "desk.local", "Browser"])
        self.assertIn("--no-quit-after", json.loads(marker.read_text()))
        marker.unlink()
        w._render_catalog()
        w._start_app(row)
        self.assertIsNone(w.task)
        self.assertFalse(marker.exists())

    def test_changed_app_id_does_not_start_any_application(self):
        w = self.open(self.a)
        marker, catalog_path = [Path(self.tmp.name, name) for name in ("wrong-target", "catalog.csv")]
        catalog_path.write_text(CATALOG_HEADER + '"Browser",7,false,false,false,true,""\n')
        program = ("import sys; from pathlib import Path\n"
                   f"if sys.argv[1]=='list':\n print(Path({str(catalog_path)!r}).read_text(),end=''); sys.exit(0)\n"
                   f"Path({str(marker)!r}).touch()")
        self.fake(program, catalog=False)
        w.action_buttons["list"].clicked()
        self.ready()
        row = w.app_rows.get_row_at_index(0)
        catalog_path.write_text(CATALOG_HEADER + '"Browser",8,false,false,false,true,""\n')
        row.launch.clicked()
        self.ready()
        self.assertFalse(marker.exists())
        self.assertIn("目录已改变", w.status_detail.get_text())

    def test_connection_settings_cancel_apply_reload_and_independent_resolution(self):
        w = self.open(self.a)
        self.assertIsNone(self.store.all()[0].settings)
        w.settings_button.clicked()
        self.wait(lambda: any(isinstance(dlg, gui.SettingsDialog) and dlg.get_visible() for dlg in Gtk.Window.list_toplevels()))
        draft = self.dialog(gui.SettingsDialog)
        draft.controls["fps"].set_active_id("120")
        draft.controls["resolution"].set_active_id("4k")
        draft.response(Gtk.ResponseType.CANCEL)
        self.assertIsNone(self.store.all()[0].settings)
        w.settings_button.clicked()
        self.wait(lambda: any(isinstance(dlg, gui.SettingsDialog) and dlg.get_visible() for dlg in Gtk.Window.list_toplevels()))
        draft = self.dialog(gui.SettingsDialog)
        self.assertEqual([row[1] for row in draft.controls["resolution"].get_model()], ["720p", "1080p", "2k", "4k"])
        self.assertEqual([row[1] for row in draft.controls["fps"].get_model()], ["30", "60", "90", "120"])
        self.assertIsInstance(draft.controls["bitrate_kbps"], Gtk.ComboBoxText)
        draft.controls["resolution"].set_active_id("2k")
        draft.controls["fps"].set_active_id("120")
        draft.controls["bitrate_kbps"].set_active_id("30000")
        draft.controls["decoder"].set_active_id("hardware")
        draft.controls["stats"].set_active(True)
        draft.response(Gtk.ResponseType.OK)
        self.ready()
        saved = self.store.all()[0].settings
        self.assertEqual((saved.width, saved.height, saved.fps, saved.bitrate_kbps, saved.decoder, saved.stats),
                         (2560, 1440, 120, 30000, "hardware", True))
        self.assertEqual(w.quality.get_active_id(), "2k")
        w.settings_button.clicked()
        self.wait(lambda: any(isinstance(dlg, gui.SettingsDialog) and dlg.get_visible() for dlg in Gtk.Window.list_toplevels()))
        reopened = self.dialog(gui.SettingsDialog)
        self.assertEqual(reopened.settings(), saved)
        reopened.response(Gtk.ResponseType.CANCEL)
        w.quality.set_active_id("720p")
        self.ready()
        changed = self.store.all()[0].settings
        self.assertEqual((changed.width, changed.height), (1280, 720))
        self.assertEqual((changed.fps, changed.bitrate_kbps, changed.decoder, changed.stats),
                         (120, 30000, "hardware", True))
        self.native_client.assert_not_called()

    def test_private_address_pairing_does_not_wait_for_or_lose_text_to_discovery(self):
        from farloom import discovery
        window = self.open()
        gate = threading.Event()
        target = "100.64.1.2"
        self.fake(f"import sys; assert sys.argv[1:]==['pair','{target}']")
        with patch.object(discovery, "nearby", side_effect=lambda: (gate.wait(3), [self.a])[1]):
            window.discover_nearby()
            dialog = self.dialog(gui.PairDialog)
            dialog.entry.set_text(target)
            self.assertTrue(dialog.confirm.get_sensitive())
            gate.set()
            self.wait(lambda: self.a.address in dialog.devices)
            self.assertEqual(dialog.entry.get_text(), target)
            dialog.response(Gtk.ResponseType.OK)
            self.ready()
            self.assertEqual(window.selected.address, target)
            self.native_client.assert_called_once_with()

    def test_live_metrics_refresh_even_when_session_title_is_unchanged(self):
        window = self.open(self.a)
        task = gui.Task("stream", self.a)
        window.task = task
        try:
            session = Mock()
            session.prepared.resume = False
            measurements = {"negotiated": {"width": 2560, "height": 1440, "codec": "h264", "hardware_decoder": True},
                            "received_fps": 59.8, "network_drop_pct": 0.0}
            session.consume.side_effect = [{"state": "streaming", "render_fps": 58.1, **measurements},
                                           {"state": "statistics", "render_fps": 42.3, **measurements}]
            with patch.object(gui.time, "monotonic", return_value=100) as clock:
                task._bridge_event(session, "validated-native-fixture")
                window._tick()
                self.assertIn("58.1", window.status_detail.get_text())
                clock.return_value += gui.METRICS_MAX_AGE
                window._tick()
                self.assertEqual(window.status_title.get_text(), gui.METRICS_STALE.title)
                self.assertNotIn("fps", window.status_detail.get_text())
                self.assertFalse(task.stop_requested.is_set())
                task._bridge_event(session, "validated-native-fixture")
                window._tick()
                self.assertEqual(window.status_title.get_text(), "正在串流")
                self.assertIn("42.3", window.status_detail.get_text())
        finally:
            window.task = None

    def test_quiet_pair_task_has_no_periodic_gtk_refresh_and_cancels(self):
        window = self.open(self.a)
        self.fake("import time; print('PIN: 1234', flush=True); time.sleep(15)")
        with patch.object(window, "_tick", wraps=window._tick) as refresh:
            window.start_action("pair")
            self.wait(lambda: "1234" in window.status_title.get_text())
            self.assertFalse(window.spinner.get_property("active"))
            self.assertFalse(window.spinner.get_visible())
            self.assertTrue(window.status_icon.get_visible())
            self.assertTrue(window.cancel_button.get_sensitive())
            calls = refresh.call_count
            start = time.monotonic()
            self.wait(lambda: time.monotonic() - start >= .32)
            self.assertEqual(refresh.call_count, calls)
            self.assertEqual(window._timer, 0)
            window._cancel()
            self.ready()
            self.assertNotIn("1234", window._last_output)

    def test_workspace_preserves_focus_selection_and_task_across_breakpoint(self):
        window = self.open(self.a, self.b, homepage=False)
        window.resize(980, 610)
        self.wait(lambda: window.wide and window.selected == self.a)
        self.show_device(1)
        self.assertIs(window.rows.get_selected_row(), window._rows[self.b.address])
        self.assertTrue(window.sidebar.get_mapped())
        self.assertFalse(window.back_button.get_visible())
        window.settings_button.grab_focus()
        window.resize(440, 400)
        self.wait(lambda: not window.wide and not window.sidebar.get_mapped())
        self.assertIs(window.get_focus(), window.settings_button)
        self.assertEqual(window.selected, self.b)
        window.back_button.clicked()
        self.assertIs(window.get_focus(), window._rows[self.b.address])
        self.native_client.assert_not_called()
        self.diagnose.assert_not_called()
        gate = threading.Event()
        self.diagnose.side_effect = lambda _: (gate.wait(3), {"route": "direct", "detail": "测试"})[1]
        self.show_device(1)
        window.start_action("diagnose")
        task = window.task
        window.resize(980, 610)
        self.wait(lambda: window.wide)
        self.assertIs(window.task, task)
        self.assertFalse(task.stop_requested.is_set())
        self.assertEqual(window.selected, self.b)
        gate.set()
        self.ready()

    def test_legacy_video_values_survive_opening_editing_and_resolution_selection(self):
        original = core.Device("超宽屏", "wide.local",
                               settings=ConnectionSettings(width=3440, height=1440, fps=75, bitrate_kbps=28500, codec="HEVC"))
        w = self.open(original)
        self.assertEqual(w.quality.get_active(), -1)
        self.assertIn("3440 × 1440", w.specs.get_text())
        editor = gui.DeviceDialog(w, original)
        self.addCleanup(editor.destroy)
        self.assertEqual(len(editor.combo.get_model()), 4)
        self.assertEqual(editor.combo.get_active(), -1)
        self.assertEqual(editor.device(), original)
        settings = gui.SettingsDialog(w, original, CAPS)
        self.addCleanup(settings.destroy)
        self.assertEqual(settings.settings(), original.settings)
        settings.controls["resolution"].set_active_id("4k")
        changed = settings.settings()
        self.assertEqual((changed.width, changed.height, changed.fps, changed.bitrate_kbps, changed.codec),
                         (3840, 2160, 75, 28500, "HEVC"))
        self.assertEqual(self.store.all(), [original])

    def test_unsupported_settings_do_not_modify_device(self):
        w = self.open(self.a)
        self.capabilities.return_value = core.NativeCapabilities("6.0.0", CAPS.stream_options - {"video-decoder"}, CAPS.list_options)
        w.settings_button.clicked()
        self.wait(lambda: any(isinstance(dlg, gui.SettingsDialog) and dlg.get_visible() for dlg in Gtk.Window.list_toplevels()))
        draft = self.dialog(gui.SettingsDialog)
        draft.controls["decoder"].set_active_id("hardware")
        draft.response(Gtk.ResponseType.OK)
        self.assertTrue(draft.problem.get_visible())
        self.assertIn("--video-decoder", draft.problem.get_text())
        self.assertIsNone(self.store.all()[0].settings)
        draft.response(Gtk.ResponseType.CANCEL)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], "NativeCases"] if PRIVATE else None, verbosity=2)
