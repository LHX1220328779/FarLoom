"""Local-only GTK surface for preparing a host and approving a single request."""

import subprocess
import threading
import time
import unicodedata

import gi
gi.require_version("Gtk", "3.0")
gi.require_version("Atk", "1.0")
from gi.repository import Atk, GLib, Gtk

from . import host, runtime
from .presentation import button, column, flow, form as adaptive_form, label, nav_header, scrolled, section, style, tile


def text(value):
    return ''.join(c if unicodedata.category(c)[0] != 'C' else ' ' for c in str(value))[:400]


def open_host(parent):
    existing = getattr(parent, '_farloom_host', None)
    if existing and existing.alive:
        existing.present()
        return existing
    window = HostWindow(parent)
    parent._farloom_host = window
    window.present()
    return window


def close_for_parent(parent):
    win = getattr(parent, '_farloom_host', None)
    if not win or not win.alive:
        return True
    return win.request_close()


class HostWindow(Gtk.Window):
    def __init__(self, parent):
        super().__init__(title="本机被控", transient_for=parent, destroy_with_parent=True)
        self.managed = None
        if runtime.available():
            self._automatic(parent)
            return
        self.alive, self.busy, self.close_after = True, False, False
        self.proc, self.mode, self.stop_time = None, '', None
        self._admin_ready = False
        self.set_default_size(560, 420)
        self.set_position(Gtk.WindowPosition.CENTER_ON_PARENT)
        style(self)
        self.set_titlebar(nav_header("本机被控"))
        area = column(20)
        area.set_border_width(20)
        self.add(scrolled(area))
        overview = Gtk.Box(spacing=12)
        overview.pack_start(tile("computer-symbolic", 26), False, False, 0)
        summary = column(3)
        summary.pack_start(label("被控服务", bold=True, scale=1.35), False, False, 0)
        self.status = label("读取显示器…", wrap=True)
        self.status.set_selectable(True)
        self.status.get_accessible().set_name("主机状态")
        self.status.get_accessible().set_role(Atk.Role.STATUSBAR)
        summary.pack_start(self.status, False, False, 0)
        overview.pack_start(summary, True, True, 0)
        area.pack_start(overview, False, False, 0)

        self.initial = section("采集设置")
        self.display = Gtk.ComboBoxText()
        self.encoder = Gtk.ComboBoxText()
        for encoder, name in host.ENCODERS.items():
            self.encoder.append(encoder, name)
        self.encoder.set_active_id("auto")
        self.options = adaptive_form([("采集屏幕", self.display), ("编码器", self.encoder)])
        self.initial.pack_start(self.options, False, False, 0)
        self.display.connect("changed", lambda _: self.sync())
        area.pack_start(self.initial, False, False, 0)

        self.buttons = {
            "init": button("document-save-symbolic", "保存初始配置", lambda _: self.initialize(), primary=True),
            "setup": button("preferences-system-symbolic", "本地管理", lambda _: self.launch(True)),
            "run": button("media-playback-start-symbolic", "开始私网被控", lambda _: self.launch(False), primary=True),
            "approve": button("emblem-ok-symbolic", "配对设备", lambda _: self.approval()),
            "web": button("web-browser-symbolic", "打开管理页", lambda _: self.open_web(), primary=True),
            "stop": button("media-playback-stop-symbolic", "停止本次服务", lambda _: self.confirm_stop()),
        }
        self.buttons["init"].set_halign(Gtk.Align.START)
        self.initial.pack_start(self.buttons["init"], False, False, 0)

        self.controls = section("服务与配对")
        service = flow()
        for key in ("run", "setup", "web", "stop"):
            service.add(self.buttons[key])
        self.controls.pack_start(service, False, False, 0)
        self.controls.pack_start(Gtk.Separator(), False, False, 0)
        pairing = flow()
        pairing.add(label("客户端配对", bold=True))
        pairing.add(self.buttons["approve"])
        self.controls.pack_start(pairing, False, False, 0)
        area.pack_start(self.controls, False, False, 0)

        self.connect('delete-event', lambda *_: not self.request_close())
        self.connect('destroy', self._destroyed)
        self.show_all()

        def ready(result):
            outputs, self._admin_ready = result
            rows = []
            for output in outputs:
                if isinstance(output, host.DisplayOutput):
                    name, primary = output.output, output.primary
                    width, height = output.active_pixels
                    caption = f"{name} · {width}×{height}"
                else:
                    name, primary = output
                    caption = name
                self.display.append(name, caption)
                rows.append((name, primary))
            if rows:
                selected = next((name for name, primary in rows if primary), rows[0][0])
                self.display.set_active_id(selected)
            if self.configured():
                self.status.set_text("已有本机配置，尚未由此窗口启动服务。")
            else:
                self.status.set_text("尚未配置本机" if outputs else "未找到活动的 X11 采集屏幕。")
            self.sync()
            if self.configured():
                self.buttons["run" if self._admin_ready else "setup"].grab_focus()
            elif outputs:
                self.display.grab_focus()

        self.work(lambda: (host.displays(details=True), host.admin_ready(host.profile_root())), ready)

    def _automatic(self, parent):
        from .managed_host import ManagedHost
        self.managed = ManagedHost()
        self.alive, self.busy, self.close_after = True, False, False
        self.proc, self.stop_time, self.mode = None, None, "auto"
        self.set_default_size(520, 418)
        self.set_position(Gtk.WindowPosition.CENTER_ON_PARENT)
        style(self)
        self.set_titlebar(nav_header("本机被控"))
        area = column(20)
        area.set_border_width(20)
        self.add(scrolled(area))
        heading = Gtk.Box(spacing=14)
        heading.pack_start(tile("computer-symbolic", 28), False, False, 0)
        identity = column(4)
        identity.pack_start(label("此电脑", bold=True, scale=1.45), False, False, 0)
        self.status = label("正在准备本机…", wrap=True)
        self.status.set_selectable(True)
        self.status.get_accessible().set_name("主机状态")
        self.status.get_accessible().set_role(Atk.Role.STATUSBAR)
        identity.pack_start(self.status, False, False, 0)
        heading.pack_start(identity, True, True, 0)
        area.pack_start(heading, False, False, 0)
        self.network = Gtk.ComboBoxText()
        for key, caption in (("lan", "局域网"), ("tailnet", "Tailscale 私网")):
            self.network.append(key, caption)
        self.network.set_active_id("lan")
        area.pack_start(adaptive_form([("接入网络", self.network)]), False, False, 0)
        actions = flow()
        self.buttons = {
            "approve": button("emblem-ok-symbolic", "配对设备", lambda _: self.approval(), primary=True),
            "paired": button("preferences-system-symbolic", "已配对设备", lambda _: self.paired_devices()),
            "run": button("media-playback-start-symbolic", "启动服务",
                          lambda _: self._prepare_automatic(self.network.get_active_id()), primary=True),
            "stop": button("media-playback-stop-symbolic", "停止本机远控", lambda _: self.confirm_stop()),
            "devices": button("go-previous-symbolic", "我的设备", lambda _: (self.hide(), parent.present())),
        }
        for key in ("approve", "paired", "run", "stop"):
            actions.add(self.buttons[key])
        area.pack_start(actions, False, False, 0)
        self.buttons["devices"].set_relief(Gtk.ReliefStyle.NONE)
        self.get_titlebar().pack_start(self.buttons["devices"])
        self.connect("delete-event", lambda *_: not self.request_close())
        self.connect("destroy", self._destroyed)
        self.show_all()
        self._prepare_automatic()

    def _prepare_automatic(self, network=None):
        if self.busy:
            return
        self.managed.cancelled.clear()
        self.status.set_text("正在准备本机…")
        def ready(address):
            self.proc = self.managed.proc
            self.status.set_text(f"已准备好 · {address}")
            GLib.timeout_add(1000, self.watch)
        self.work((lambda: self.managed.start(network=network)) if network else self.managed.start, ready)

    def configured(self):
        return (host.profile_root() / "sunshine/sunshine.conf").is_file()

    def sync(self):
        if self.managed is not None:
            running = self.proc is not None and self.proc.poll() is None
            if self.managed.network in ("lan", "tailnet") and not self.busy:
                self.network.set_active_id(self.managed.network)
            self.network.set_sensitive(not running and not self.busy and self.stop_time is None)
            self.network.set_tooltip_text("停止服务后可更改接入网络" if running else None)
            for key, enabled in (("approve", running), ("paired", running), ("run", not running),
                                 ("stop", running), ("devices", True)):
                self.buttons[key].set_sensitive(enabled and not self.busy and self.stop_time is None)
            self.buttons["run"].set_visible(not running)
            self.buttons["approve"].set_visible(running)
            self.buttons["stop"].set_visible(running)
            return
        has, running = self.configured(), self.proc is not None
        self.initial.set_visible(not has)
        self.controls.set_visible(has)
        self.options.set_sensitive(not self.busy)
        for key, enabled in dict(init=not has and self.display.get_active_id() is not None,
                                 setup=has and not running, run=has and not running,
                                 approve=has and self.mode != 'setup', web=running and self.mode == 'setup', stop=running).items():
            self.buttons[key].set_sensitive(bool(enabled and not self.busy and self.stop_time is None))
        for key, visible in dict(setup=not running, run=not running, approve=True,
                                 web=running and self.mode == 'setup', stop=running).items():
            self.buttons[key].set_visible(visible)
        for key, primary in (("setup", not self._admin_ready), ("run", self._admin_ready)):
            context = self.buttons[key].get_style_context()
            for css in ("suggested-action", "fl-primary"):
                (context.add_class if primary else context.remove_class)(css)

    def work(self, func, success):
        if self.busy:
            return
        self.busy = True
        self.sync()
        def worker():
            try:
                value, error = func(), None
            except Exception as exc:
                value, error = None, str(exc)
            def done():
                if self.alive:
                    self.busy = False
                    if self.managed is not None and self.close_after:
                        self.destroy()
                        return False
                    if error is None:
                        try:
                            success(value)
                        except (ValueError, OSError, GLib.Error) as exc:
                            self.status.set_text(text(exc))
                    else:
                        self.status.set_text(text(error))
                    if self.alive:
                        self.sync()
                    if self.managed is not None and self.close_after and not self.proc:
                        self.destroy()
                return False
            GLib.idle_add(done)
        threading.Thread(target=worker, daemon=True).start()

    def initialize(self):
        output, encoder = self.display.get_active_id(), self.encoder.get_active_id()
        if output:
            self.work(lambda: host.init(output, encoder), lambda _: self.status.set_text("已保存；请先进行本地管理，设置账号密码。"))

    def launch(self, setup):
        def prepare():
            host.check_desktop()
            return host.invocation(setup=setup, root=host.profile_root())
        def start(result):
            argv, env, address = result
            self.proc = subprocess.Popen(["/usr/bin/setpriv", "--no-new-privs", "--", *argv], env=env, umask=0o077,
                                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.mode = 'setup' if setup else 'run'
            self.status.set_text("本地管理进程已启动：127.0.0.1" if setup else f"主机进程已启动：{address}（未验证客户端可达性）")
            GLib.timeout_add(300, self.watch)
        self.work(prepare, start)

    def watch(self):
        if not self.alive or not self.proc:
            return False
        code = self.proc.poll()
        if code is None:
            if self.stop_time and time.monotonic() - self.stop_time > 8:
                self.proc.kill()
            return True
        stopped, local_setup = self.stop_time is not None, self.mode == "setup"
        self.proc, self.mode, self.stop_time = None, '', None
        self.status.set_text(("本机远控已停止" if self.managed is not None else "本次服务已停止") if stopped else
                             "远控服务已退出，请重新启动服务。" if self.managed is not None else
                             f"Sunshine 已退出（{code}）。请查看 {host.profile_root()}/sunshine/sunshine.log")
        if self.managed is not None:
            self.work(self.managed.close, lambda _: None)
        self.sync()
        if self.close_after:
            self.destroy()
        elif local_setup:
            self.work(lambda: host.admin_ready(host.profile_root()), lambda ready: setattr(self, "_admin_ready", ready))
        return False

    def stop(self):
        if self.managed is not None:
            self.stop_time = time.monotonic()
            self.status.set_text("正在停止本机远控…")
            self.sync()
            threading.Thread(target=self.managed.close, daemon=False).start()
            return
        if self.proc and self.proc.poll() is None:
            self.stop_time = time.monotonic()
            self.proc.terminate()
            self.status.set_text("正在停止本次服务…")
            self.sync()

    def confirm_stop(self):
        if self.proc and self.stop_time is None and self.confirm("停止本次主机服务？", "停止会断开正在使用此服务的客户端。", "停止服务"):
            self.stop()

    def open_web(self):
        try:
            Gtk.show_uri_on_window(self, "https://127.0.0.1:47990", 0)
        except GLib.Error as exc:
            self.status.set_text(text(exc))

    def form(self, title, fields, confirm):
        dialog = Gtk.Dialog(title=title, transient_for=self, modal=True, destroy_with_parent=True)
        style(dialog)
        dialog.set_default_size(440, 260)
        cancel = dialog.add_button("取消", Gtk.ResponseType.CANCEL)
        cancel.get_style_context().add_class("fl-control")
        accept = dialog.add_button(confirm, Gtk.ResponseType.OK)
        for css in ("fl-control", "fl-primary", "suggested-action"):
            accept.get_style_context().add_class(css)
        dialog.set_default_response(Gtk.ResponseType.OK)
        grid = adaptive_form(fields)
        grid.set_margin_top(20)
        grid.set_margin_bottom(20)
        grid.set_margin_start(20)
        grid.set_margin_end(20)
        dialog.get_content_area().add(grid)
        for _, control in fields:
            if isinstance(control, Gtk.Entry):
                control.set_activates_default(True)
        dialog.show_all()
        fields[0][1].grab_focus()
        ok = dialog.run() == Gtk.ResponseType.OK
        values = [c.get_text() if isinstance(c, Gtk.Entry) else c.get_active() for _, c in fields]
        for _, c in fields:
            if isinstance(c, Gtk.Entry):
                c.set_text("")
        dialog.destroy()
        return values if ok else None

    def approval(self):
        if self.managed is not None:
            def choose(rows):
                if not rows:
                    self.status.set_text("尚未收到配对请求。请先在另一台设备上选择此电脑并点“配对”。")
                    return
                choices, pin = Gtk.ComboBoxText(), Gtk.Entry(visibility=False, max_length=4)
                for row in rows:
                    choices.append_text(text(row["name"]))
                choices.set_active(0)
                answer = self.form("配对设备", [("请求设备", choices), ("另一台设备显示的 PIN", pin)], "确认配对")
                if answer and 0 <= answer[0] < len(rows):
                    request = rows[answer[0]]["id"]
                    self.work(lambda: self.managed.approve(request, answer[1]),
                              lambda _: self.status.set_text("已确认配对，请在控制端进入桌面。"))
            self.work(self.managed.pending, choose)
            return
        user, password = Gtk.Entry(), Gtk.Entry(visibility=False)
        fields = self.form("本机管理身份", [("用户名", user), ("密码", password)], "查看待配对设备")
        if not fields:
            return
        def requests():
            admin = host.Admin(host.tail_address(), host.profile_root() / 'sunshine/credentials/cacert.pem', *fields)
            return admin, host.pending(admin)
        def choose(result):
            admin, rows = result
            if not rows:
                self.status.set_text("当前没有待配对的客户端")
                return
            choices, pin = Gtk.ComboBoxText(), Gtk.Entry(visibility=False, max_length=4)
            for row in rows:
                choices.append_text(f"{text(row['name'])}  ·  {text(row.get('address', ''))}")
            choices.set_active(0)
            answer = self.form("核对客户端", [("请求设备", choices), ("客户端 PIN", pin)], "批准此设备")
            if answer and 0 <= answer[0] < len(rows):
                self.work(lambda: host.submit_pin(admin, rows[answer[0]], answer[1]), lambda _: self.status.set_text("已向所选客户端提交 PIN"))
        self.work(requests, choose)

    def paired_devices(self):
        def choose(rows):
            if not rows:
                self.status.set_text("尚无已配对设备。")
                return
            choices = Gtk.ComboBoxText()
            for row in rows:
                choices.append_text(text(row["name"]))
            choices.set_active(0)
            answer = self.form("管理已配对设备", [("设备", choices)], "解除此设备配对")
            if answer and 0 <= answer[0] < len(rows):
                uuid = rows[answer[0]]["uuid"]
                self.work(lambda: self.managed.revoke(uuid),
                          lambda _: self.status.set_text("已解除配对，该设备下次连接须重新获得批准。"))
        self.work(self.managed.clients, choose)

    def confirm(self, title, detail, accept):
        dialog = Gtk.MessageDialog(transient_for=self, modal=True, destroy_with_parent=True,
                                   message_type=Gtk.MessageType.QUESTION, buttons=Gtk.ButtonsType.NONE, text=title)
        style(dialog)
        dialog.format_secondary_text(detail)
        keep = dialog.add_button("保留服务", Gtk.ResponseType.CANCEL)
        keep.get_style_context().add_class("fl-control")
        stop = dialog.add_button(accept, Gtk.ResponseType.OK)
        stop.get_style_context().add_class("fl-control")
        stop.get_style_context().add_class("destructive-action")
        dialog.set_default_response(Gtk.ResponseType.CANCEL)
        yes = dialog.run() == Gtk.ResponseType.OK
        dialog.destroy()
        return yes

    def request_close(self):
        if self.managed is not None and self.busy:
            self.close_after = True
            self.managed.cancelled.set()
            threading.Thread(target=self.managed.close, daemon=False).start()
            return False
        if self.proc and self.proc.poll() is None:
            if self.stop_time is None and self.confirm("停止服务并关闭本机被控？", "停止会断开正在使用此服务的客户端。", "停止并关闭"):
                if self.proc:
                    self.close_after = True
                    self.stop()
                else:
                    self.destroy()
            return False
        self.destroy()
        return True

    def _destroyed(self, *_):
        self.alive = False
        if self.managed is not None:
            threading.Thread(target=self.managed.close, daemon=False).start()
            return
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
