"""FarLoom's native GTK 3 console. Selecting a device never contacts it."""

from __future__ import annotations

import codecs
from collections import deque
from dataclasses import dataclass, replace
from datetime import datetime
import math
import os
import queue
import re
import selectors
import signal
import subprocess
import sys
import threading
import time

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Atk", "1.0")
from gi.repository import Atk, Gio, GLib, Gtk

from . import core, runtime
from .apps import App, MAX_CATALOG_BYTES, name_is_unique, select_desktop
from .settings import (AUDIO_CONFIGS, CODECS, DECODERS, DISPLAY_MODES, SYSTEM_KEYS, ConnectionSettings,
                       RESOLUTIONS, FPS_PRESETS, BITRATE_PRESETS, resolution_key, select_resolution)
from .presentation import button, column, flow, form, label, nav_header, scrolled, style, tile


ACTIONS = {"stream": "进入桌面", "pair": "PIN 配对", "list": "应用列表", "status": "检查状态", "diagnose": "检查路径"}
ROUTES = {"direct": "测得直连路径", "relay": "测得中继路径", "peer-relay": "测得对等中继路径", "local": "本地地址", "unknown": "路径未确定"}
APPROVE = "请在被控电脑的远岚中打开“本机被控 → 配对设备”，核对设备并输入此码。"
TAIL_LIMIT = 12_288
METRICS_MAX_AGE = 3.0
PIN = re.compile(r"(?:\bPIN(?:\s*(?:code|码))?|配对码)\s*(?:is|为|是)?[\s:：=]+([0-9]{4})(?![0-9])", re.I)
CONTROL = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]|[\x00-\x08\x0b\x0c\x0e-\x1f\x7f]")


@dataclass(frozen=True)
class Notice:
    title: str
    detail: str = ""
    error: bool = False
    observation: str = ""
    expires_at: float | None = None


UNVERIFIED = Notice("尚未验证", "首次连接需要在被控主机批准 PIN。")
UNKNOWN = "状态未知"
READY = "上次核实：可连接"
OCCUPIED = "上次核实：使用中"
METRICS_STALE = Notice("串流统计待更新", "尚未收到新的渲染样本。")


def _app_label(app, catalog):
    return app.name if name_is_unique(app, catalog) else f"{app.name}（ID：{app.id}）"


def _host_notice(snapshot):
    if snapshot.current_app_id:
        app = snapshot.active_app
        detail = f"活动应用：{_app_label(app, snapshot.apps)}" if app else "活动应用未列在本次目录中。"
        return Notice("主机正在使用", detail, observation=OCCUPIED)
    return Notice("主机可连接", "已核实主机身份，当前没有活动应用。", observation=READY)


def _clean(text):
    return CONTROL.sub("", text.replace("\r\n", "\n").replace("\r", "\n"))


def _client_result(action, code, output, stdout, target=None):
    # Native QML error dialogs can close with exit code zero. Only match
    # specific diagnostics (not arbitrary application names on stdout).
    msg = output.casefold()
    if any(s in msg for s in ("not been paired", "not paired", "unpaired", "尚未配对", "未配对", "没有配对")):
        return Notice("主机尚未配对", "请先进行 PIN 配对，再进入桌面。", True, "待配对")
    if action == "pair" and any(s in msg for s in ("already paired", "已经配对", "已配对")):
        return Notice("Moonlight 报告已配对", "可查看应用列表或进入桌面。", observation="曾验证配对")
    if action == "stream" and any(s in msg for s in ("failed to find application", "app not found", "找不到应用", "未找到应用", "无法找到应用")):
        if target is not None and target.name_key not in ("desktop", "桌面"):
            return Notice("找不到所选应用", "请刷新应用目录后重新选择。", True)
        return Notice("找不到 Desktop", "打开应用列表，确认 Sunshine 是否发布了名为 Desktop 的桌面。", True, "未找到桌面")
    if any(s in msg for s in ("previous session is still running", "another session", "already streaming", "正在被占用", "其他会话")):
        return Notice("主机可能正在使用中", "请核对主机上的当前会话。远岚不会替你结束远端应用。", True, "可能被占用")
    if any(s in msg for s in ("failed to connect", "unable to connect", "could not connect", "无法连接", "未能连接")) or (
            code != 0 and any(s in msg for s in ("timed out", "offline", "refused", "no route", "离线", "超时", "拒绝连接"))):
        return Notice("无法联系主机", "请核对主机地址、网络与 Sunshine 服务。", True, "上次未能连接")
    if action == "pair" and any(s in msg for s in ("pairing failed", "pin mismatch", "incorrect pin", "配对失败", "不匹配")):
        return Notice("配对未完成", "请重新配对，并在被控主机批准本次 Moonlight 显示的 PIN。", True)
    if code != 0:
        return Notice(f"{ACTIONS[action]}失败", f"Moonlight 退出码：{code}。请查看客户端输出。", True)
    if action == "stream":
        return Notice("Moonlight 已退出", "退出不代表连接成功，也不代表远端桌面已结束。")
    if action == "pair":
        # Closing the native Qt dialog does not by itself prove a successful pair.
        return Notice("配对流程已结束", "可用应用列表确认配对结果。")
    apps = [line.strip() for line in stdout.splitlines() if line.strip()]
    if not apps:
        return Notice("应用列表为空", "请在 Sunshine 的应用列表中添加 Desktop。")
    if "desktop" not in {name.casefold() for name in apps}:
        return Notice("应用列表已返回", "未在本次列表中确认 Desktop。请查看返回的应用。", observation="已返回应用列表")
    return Notice("已列出 Desktop", "本次应用列表包含 Desktop；未检查是否有正在运行的会话。", observation="曾列出桌面")


class Task(threading.Thread):
    """One user-requested operation. Only the GTK thread touches widgets."""

    def __init__(self, action, device, app=None, *, expected_uuid=None, resume=False, selection=None):
        super().__init__(name=f"farloom-{action}", daemon=False)
        self.action, self.device = action, device
        self.target, self.catalog = app, None
        self.expected_uuid, self.resume = expected_uuid, resume
        self.selection = selection
        self.host_checked = False
        self.snapshot = self.resume_prompt = self.bridge_notice = None
        self.stop_requested = threading.Event()
        self.finished = threading.Event()
        self.notice = Notice("操作结束")
        self._lock = threading.Lock()
        self._output = self._stdout = self._stderr = ""
        self.display_ready = False
        self.display_event = None
        self._display_commands = queue.Queue(maxsize=4)
        self.on_change = None
        self._update_queued = False
        self._wake_fd = None

    def _changed(self):
        with self._lock:
            if self.on_change is None or self._update_queued:
                return
            self._update_queued = True
        GLib.idle_add(self._dispatch_change)

    def _dispatch_change(self):
        with self._lock:
            self._update_queued = False
        self.on_change(self)
        return GLib.SOURCE_REMOVE

    def _wake_worker(self):
        with self._lock:
            if self._wake_fd is not None:
                try:
                    os.eventfd_write(self._wake_fd, 1)
                except BlockingIOError:
                    pass

    def request_stop(self):
        self.stop_requested.set()
        self._wake_worker()

    def display_command(self, command, target=None):
        if not self.display_ready or self.finished.is_set() or self.stop_requested.is_set():
            return None
        token = core.request_id()
        try:
            self._display_commands.put_nowait((command, token, target))
        except queue.Full:
            return None
        self._wake_worker()
        return token

    def output(self):
        with self._lock:
            return self._output

    def _append(self, text, is_stdout):
        if not text:
            return
        with self._lock:
            self._output = (self._output + text)[-TAIL_LIMIT:]
            if is_stdout:
                self._stdout = (self._stdout + text)[-TAIL_LIMIT:]
            else:
                self._stderr = (self._stderr + text)[-TAIL_LIMIT:]
        self._changed()

    def run(self):
        try:
            if self.stop_requested.is_set():
                return
            if self.action == "diagnose":
                route = core.diagnose(self.device.address)
                detail = [_clean(str(route["detail"]))[:1500]]
                if route.get("path_samples"):
                    detail.append(f'当前路径 {route["path_samples"]} 次回复 · RTT 中位 {route["rtt_p50_ms"]:g} ms'
                                  f' · P95 {route["rtt_p95_ms"]:g} ms')
                if route.get("timeouts"):
                    detail.append(f'探测超时 {route["timeouts"]} 次')
                service = {"reachable": "远控端口可达（未验证配对）", "refused": "远控端口拒绝连接，请核对被控端的接入网络与服务",
                           "unreachable": "远控端口不可达，请核对服务与私网访问策略"}.get(route.get("service_tcp"))
                if service:
                    detail.append(service)
                self.notice = Notice(ROUTES.get(route["route"], ROUTES["unknown"]), "\n".join(detail))
            else:
                native = core.native_client()
                if self.action == "pair":
                    argv = core.command("pair", self.device, native=native)
                else:
                    caps = core.native_capabilities(native, runner=self._capture)
                    selected_host = None
                    if caps.bridge:
                        self.host_checked = True
                        if (self.action == "stream" and not self.resume and self.target is not None and
                                self.selection is not None and self.selection.host_uuid == self.expected_uuid
                                and not self.selection.current_app_id):
                            selected_host = self.selection
                        else:
                            self.snapshot = core.inspect_host(self.device, native=native, runner=self._capture, expected_uuid=self.expected_uuid)
                            self.catalog = self.snapshot.apps
                            selected_host = self.snapshot
                    elif self.expected_uuid is not None:
                        self.host_checked = True
                        raise ValueError("已验证的设备需要受支持的原生桥；不会改用普通 Moonlight 连接")
                    if self.action == "status":
                        self.notice = (_host_notice(self.snapshot) if self.snapshot else
                                       Notice("无法核实主机状态", "普通 Moonlight 没有可信状态接口。", observation=UNKNOWN))
                        return
                    if self.action == "list":
                        if self.snapshot is not None:
                            notice = _host_notice(self.snapshot)
                            self.notice = Notice(notice.title, f"{notice.detail}\n本次读取 {len(self.catalog)} 个应用。", observation=notice.observation)
                            return
                        self.catalog = core.load_catalog(self.device, native=native, capabilities=caps, runner=self._capture)
                        try:
                            select_desktop(self.catalog)
                        except ValueError:
                            self.notice = Notice("应用目录已返回", f"本次读取 {len(self.catalog)} 个应用，可在应用目录中选择。",
                                                 observation="曾返回应用目录")
                        else:
                            self.notice = Notice("已列出 Desktop", f"本次读取 {len(self.catalog)} 个应用；未检查当前会话状态。",
                                                 observation="曾列出桌面")
                        return
                    if selected_host is not None:
                        stream = core.prepare_bridge_stream(self.device, selected_host, native=native, capabilities=caps,
                                                            app=self.target, resume=self.resume, control=True)
                    else:
                        stream = core.prepare_stream(self.device, app=self.target, native=native, capabilities=caps,
                                                     runner=self._capture, resume=self.resume)
                    self.target = stream.app
                    if stream.snapshot is not None:
                        if not self.stop_requested.is_set():
                            self._run_bridge(stream)
                        return
                    argv = stream.argv
                if not self.stop_requested.is_set():
                    code = self._client(argv)
                    diagnostic = self._stderr if self.action == "list" else self._stderr + "\n" + self._stdout
                    self.notice = _client_result(self.action, code, diagnostic, self._stdout, self.target)
                    if self.action == "pair" and code == 0 and not self.notice.error and not self.stop_requested.is_set():
                        caps = core.native_capabilities(native, runner=self._capture)
                        if caps.bridge:
                            self.host_checked = True
                            self.snapshot = core.inspect_host(self.device, native=native, runner=self._capture,
                                                              expected_uuid=self.expected_uuid)
                            self.catalog = self.snapshot.apps
                            checked = _host_notice(self.snapshot)
                            self.notice = Notice("配对已确认", checked.detail, observation=checked.observation)
        except core.ResumeRequired as exc:
            self.resume_prompt = exc
            self.notice = _host_notice(exc.snapshot)
        except core.HostBusy as exc:
            self.notice = Notice("主机正在使用", str(exc), observation=OCCUPIED)
        except core.NativeError as exc:
            if self.host_checked:
                detail = _clean(str(exc))[:1500]
                if (exc.event or {}).get("error_code") == 401 and detail.startswith((
                        "No saved client identity;", "The saved host has no TLS pin", "This client is no longer paired")):
                    self.notice = Notice("主机尚未配对", "请在被控电脑确认 PIN 配对。", True, "待配对")
                else:
                    self.notice = Notice("无法核实主机状态", detail, True, UNKNOWN)
            else:
                self._append(_clean(exc.result.stderr + "\n" + exc.result.stdout), False)
                self.notice = _client_result(self.action, exc.result.code, self.output(), exc.result.stdout, self.target)
        except FileNotFoundError as exc:
            if self.action == "diagnose":
                self.notice = Notice("无法检查路径", str(exc), True)
            else:
                self.notice = Notice("找不到 Moonlight", "请安装 Moonlight Qt 或检查已配置的客户端路径。", True)
        except Exception as exc:
            self.notice = Notice(f"{ACTIONS[self.action]}未完成", _clean(str(exc))[:1500] or "请检查本机配置并重试。", True)
        finally:
            if self.stop_requested.is_set():
                self.notice = Notice("已取消", "本次本地操作已结束。")
            self.finished.set()
            self._changed()

    def _run_bridge(self, stream):
        session = core.NativeSession(stream, core.connection_settings(self.device))
        self.bridge_notice = Notice("正在继续会话" if stream.resume else "正在连接", stream.app.name)
        self._changed()
        code = self._client(stream.argv, session=session)
        if session.failure is not None:
            self.notice = Notice("原生连接未完成", _clean(session.failure["error"])[:1500], True, UNKNOWN)
        elif code == 0 and session.rendered and session.disconnected:
            self.notice = Notice("本地连接已断开", "本次收到原生渲染证据，没有请求结束远端应用。", observation=UNKNOWN)
        elif code == 4 and session.cancelled:
            self.notice = Notice("已取消本地连接", "没有请求结束远端应用。", observation=UNKNOWN)
        else:
            self.notice = Notice("原生连接未完成", f"退出码：{code}。未收到完整的渲染和断开记录。", True, UNKNOWN)

    def _bridge_event(self, session, line):
        event = session.consume(line)
        state = event["state"]
        if state == "inspected":
            self.snapshot = session.snapshot
            self.catalog = self.snapshot.apps
        elif state == "video_ready":
            self.bridge_notice = Notice("等待画面", "媒体已就绪，尚未取得渲染证据。")
        elif state in ("streaming", "resumed", "statistics"):
            if state != "statistics" and session.prepared.capabilities.display_picker:
                self.display_ready = True
                if self.display_event:
                    GLib.idle_add(self.display_event, self, {"state": "display_ready"})
            video = event["negotiated"]
            detail = (f'{video["width"]} × {video["height"]} · {video["codec"].upper()} · '
                      f'{"硬件解码" if video["hardware_decoder"] else "软件解码"}\n'
                      f'接收 {event["received_fps"]:.1f} fps · 渲染 {event["render_fps"]:.1f} fps'
                      f' · 网络丢帧 {event["network_drop_pct"]:.2f}%')
            self.bridge_notice = Notice("已继续会话" if session.prepared.resume else "正在串流", detail,
                                        expires_at=time.monotonic() + METRICS_MAX_AGE)
        elif state in ("display_picker", "display_result") and self.display_event:
            GLib.idle_add(self.display_event, self, event)
        if state in ("video_ready", "streaming", "resumed", "statistics"):
            self._changed()

    def _capture(self, argv, *, timeout=45):
        if self.stop_requested.is_set():
            return core.NativeResult(-1, "", "")
        result = self._client(argv, capture=True, timeout=timeout)
        if "--csv" in argv and result.stderr:
            self._append(_clean(result.stderr), False)
        return result

    def _client(self, argv, *, capture=False, timeout=None, session=None):
        proc = subprocess.Popen(argv, stdin=subprocess.PIPE if session else subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, start_new_session=True, bufsize=0)

        def send(sig):
            try:
                os.killpg(proc.pid, sig)
            except ProcessLookupError:
                pass

        # Keep the leader unreaped until the last group signal: its PID must
        # not be reused while we are stopping an AppImage and its Qt child.
        stop_at = None
        exited = killed = False
        deadline = time.monotonic() + timeout if timeout is not None else None
        captured = {proc.stdout: "", proc.stderr: ""}
        pending_events = ""
        wake_fd = exit_fd = None
        try:
            with selectors.DefaultSelector() as streams:
                wake_fd = os.eventfd(0, os.EFD_NONBLOCK | os.EFD_CLOEXEC)
                streams.register(wake_fd, selectors.EVENT_READ)
                with self._lock:
                    self._wake_fd = wake_fd
                try:
                    exit_fd = os.pidfd_open(proc.pid)
                except OSError:
                    pass
                else:
                    streams.register(exit_fd, selectors.EVENT_READ)
                for pipe in (proc.stdout, proc.stderr):
                    streams.register(pipe, selectors.EVENT_READ, codecs.getincrementaldecoder("utf-8")("replace"))
                while True:
                    now = time.monotonic()
                    if deadline is not None and now >= deadline and not self.stop_requested.is_set():
                        raise ValueError("读取原生客户端信息超时，请检查客户端、地址和配对状态")
                    if self.stop_requested.is_set():
                        if stop_at is None:
                            if session:
                                try:
                                    os.write(proc.stdin.fileno(), session.control("disconnect" if session.rendered else "cancel"))
                                except BrokenPipeError:
                                    send(signal.SIGTERM)
                                stop_at = now + 4.0
                            else:
                                send(signal.SIGTERM)
                                stop_at = now + 1.0
                        elif now >= stop_at and not killed:
                            send(signal.SIGKILL)
                            killed = True
                    wake_at = deadline if stop_at is None else stop_at + (.4 if killed else 0)
                    wait = None if wake_at is None else max(0, wake_at - now)
                    if exit_fd is None and len(streams.get_map()) == 1 and not exited:
                        wait = .05 if wait is None else min(.05, wait)
                    for key, _ in streams.select(wait):
                        if key.fd == wake_fd:
                            os.eventfd_read(wake_fd)
                            continue
                        if key.fd == exit_fd:
                            exited = True
                            streams.unregister(exit_fd)
                            continue
                        chunk = os.read(key.fd, 8192)
                        decoded = key.data.decode(chunk, final=not chunk)
                        if capture:
                            captured[key.fileobj] += decoded
                            if len(captured[key.fileobj].encode("utf-8")) > MAX_CATALOG_BYTES:
                                raise ValueError("原生客户端返回的信息过大，未继续操作")
                        elif session and key.fileobj is proc.stdout:
                            pending_events += decoded
                            while "\n" in pending_events:
                                line, pending_events = pending_events.split("\n", 1)
                                self._bridge_event(session, line)
                            if len(pending_events) > core.MAX_NATIVE_BYTES or (not chunk and pending_events):
                                raise ValueError("原生连接返回了过长或不完整的状态记录")
                        else:
                            self._append(_clean(decoded), key.fileobj is proc.stdout)
                        if not chunk:
                            streams.unregister(key.fileobj)
                    if session and self.display_ready and not self.stop_requested.is_set():
                        while not self._display_commands.empty():
                            command, token, target = self._display_commands.get_nowait()
                            try:
                                os.write(proc.stdin.fileno(), session.control(command, control_id=token, display_id=target))
                            except BrokenPipeError:
                                break
                    if exit_fd is None and not exited:
                        exited = bool(os.waitid(os.P_PID, proc.pid, os.WEXITED | os.WNOHANG | os.WNOWAIT))
                    if exited and (stop_at is None or killed or session):
                        # A wrapper may exit first; keep its child's pipes and cancellation handle alive.
                        if len(streams.get_map()) == 1 or (killed and now >= stop_at + .4):
                            break
            code = proc.wait()
            if capture:
                return core.NativeResult(code, captured[proc.stdout], captured[proc.stderr])
            return code
        finally:
            if exit_fd is not None:
                os.close(exit_fd)
            if wake_fd is not None:
                with self._lock:
                    self._wake_fd = None
                os.close(wake_fd)
            if proc.returncode is None:
                if session:
                    send(signal.SIGTERM)
                    try:
                        proc.wait(timeout=1.0)
                    except subprocess.TimeoutExpired:
                        pass
                if proc.returncode is None:
                    send(signal.SIGKILL)
                    proc.wait()
            if proc.stdin:
                proc.stdin.close()
            proc.stdout.close()
            proc.stderr.close()


def resolution_combo(current=None):
    combo = Gtk.ComboBoxText()
    combo.get_accessible().set_name("画质档位")
    for key, (title, width, height) in RESOLUTIONS.items():
        combo.append(key, title)
    combo.set_tooltip_text("\n".join(f"{title} · {width} × {height}"
                                    for title, width, height in RESOLUTIONS.values()))
    if current is not None:
        key = resolution_key(current)
        if key is not None:
            combo.set_active_id(key)
    return combo


def video_choices(current):
    controls = {"resolution": resolution_combo(current)}
    for name, presets, unit, divisor in (("fps", FPS_PRESETS, "fps", 1),
                                         ("bitrate_kbps", BITRATE_PRESETS, "Mbps", 1000)):
        combo = Gtk.ComboBoxText()
        value = getattr(current, name)
        for preset in presets:
            combo.append(str(preset), f"{preset / divisor:g} {unit}")
        if value not in presets:
            combo.append(str(value), f"{value / divisor:g} {unit}（已保存）")
        combo.set_active_id(str(value))
        controls[name] = combo
    return controls


def video_selection(controls, current):
    key = controls["resolution"].get_active_id()
    resolution = select_resolution(current, key) if key is not None else current
    return replace(resolution, fps=int(controls["fps"].get_active_id()),
                   bitrate_kbps=int(controls["bitrate_kbps"].get_active_id()))


class DeviceDialog(Gtk.Dialog):
    def __init__(self, parent, device=None):
        super().__init__(title="编辑设备" if device else "添加设备", transient_for=parent,
                         modal=True, destroy_with_parent=True, use_header_bar=True)
        style(self)
        self.previous = device.address if device else None
        self.original = device
        self.add_button("取消", Gtk.ResponseType.CANCEL)
        save = self.add_button("保存" if device else "添加", Gtk.ResponseType.OK)
        save.get_style_context().add_class("suggested-action")
        self.set_default_response(Gtk.ResponseType.OK)
        self.set_default_size(410, 410)
        area = column(12)
        area.set_border_width(18)
        self.get_content_area().pack_start(scrolled(area), True, True, 0)
        self.current = core.connection_settings(device) if device else replace(ConnectionSettings(), bitrate_kbps=20000)
        self.name_entry = Gtk.Entry(activates_default=True, hexpand=True)
        self.address_entry = Gtk.Entry(activates_default=True, hexpand=True)
        self.name_entry.set_placeholder_text("例如：工作站")
        self.address_entry.set_placeholder_text("主机名或 IP 地址")
        self.controls = video_choices(self.current)
        self.combo = self.controls["resolution"]
        if device:
            self.name_entry.set_text(device.name)
            self.address_entry.set_text(device.address)
        area.pack_start(form((("名称(_N)", self.name_entry), ("地址(_A)", self.address_entry),
                             ("画质(_Q)", self.combo), ("帧率(_F)", self.controls["fps"]),
                             ("码率(_B)", self.controls["bitrate_kbps"]))), False, False, 0)
        if resolution_key(self.current) is None:
            area.pack_start(label(f"当前保存：{self.current.summary}。选择新档位前保留此值。", dim=True, wrap=True), False, False, 0)
        self.problem = label(wrap=True)
        self.problem.get_style_context().add_class("error")
        self.problem.set_no_show_all(True)
        area.pack_start(self.problem, False, False, 0)
        self.name_entry.grab_focus()

    def device(self):
        settings = video_selection(self.controls, self.current)
        return core.Device(name=self.name_entry.get_text().strip(), address=self.address_entry.get_text().strip(),
                           profile=self.original.profile if self.original else core.DEFAULT_PROFILE,
                           settings=self.original.settings if self.original and settings == self.current else settings)

    def show_problem(self, message):
        self.problem.set_text(message)
        self.problem.show()


class SettingsDialog(Gtk.Dialog):
    """A local draft. Apply is the only action that persists connection requests."""

    def __init__(self, parent, device, capabilities):
        super().__init__(title="连接设置", transient_for=parent, modal=True,
                         destroy_with_parent=True, use_header_bar=True)
        style(self)
        self.device, self.capabilities = device, capabilities
        self.set_default_size(530, 560)
        self.add_button("取消", Gtk.ResponseType.CANCEL)
        self.add_button("应用", Gtk.ResponseType.OK).get_style_context().add_class("suggested-action")
        self.set_default_response(Gtk.ResponseType.OK)
        area = column(16)
        area.set_border_width(20)
        self.get_header_bar().set_subtitle(device.name)
        current = core.connection_settings(device)
        self.current = current
        self.controls = video_choices(current)

        def choices(name, values, captions):
            combo = Gtk.ComboBoxText()
            for key, caption in zip(values, captions):
                combo.append(key, caption)
            combo.set_active_id(getattr(current, name))
            self.controls[name] = combo
            return combo

        video = column(10)
        video.pack_start(label("画质与显示", bold=True), False, False, 0)
        video.pack_start(form([
            ("画质档位", self.controls["resolution"]),
            ("视频帧率", self.controls["fps"]),
            ("视频码率", self.controls["bitrate_kbps"]),
            ("视频编码", choices("codec", CODECS, ("自动", "H.264", "HEVC", "AV1"))),
            ("解码方式", choices("decoder", DECODERS, ("自动", "硬件解码", "软件解码"))),
            ("窗口模式", choices("display_mode", DISPLAY_MODES, ("全屏", "窗口", "无边框窗口"))),
        ]), False, False, 0)
        if resolution_key(current) is None:
            video.pack_start(label(f"当前保存：{current.summary}。选择新档位前保留此值。", dim=True, wrap=True), False, False, 0)
        area.pack_start(video, False, False, 0)
        input_audio = column(10)
        input_audio.pack_start(label("键盘与声音", bold=True), False, False, 0)
        input_audio.pack_start(form([
            ("系统快捷键", choices("system_keys", SYSTEM_KEYS, ("始终留给本机", "仅全屏传给主机", "始终传给主机"))),
            ("音频声道", choices("audio_config", AUDIO_CONFIGS, ("立体声", "5.1 环绕声", "7.1 环绕声"))),
        ]), False, False, 0)
        area.pack_start(input_audio, False, False, 0)
        playback = column(8)
        playback.pack_start(label("播放与统计", bold=True), False, False, 0)
        for name, caption in (("frame_pacing", "均匀呈现视频帧"), ("vsync", "垂直同步"),
                              ("audio_on_host", "主机同时播放声音"), ("stats", "显示实际串流统计")):
            toggle = Gtk.CheckButton(label=caption)
            toggle.set_active(getattr(current, name))
            toggle.get_accessible().set_name(caption)
            self.controls[name] = toggle
            playback.pack_start(toggle, False, False, 0)
        area.pack_start(playback, False, False, 0)
        self.problem = label(wrap=True)
        self.problem.get_style_context().add_class("error")
        self.problem.set_no_show_all(True)
        self.get_content_area().pack_start(scrolled(area), True, True, 0)
        self.problem.set_margin_start(20)
        self.problem.set_margin_end(20)
        self.problem.set_margin_bottom(12)
        self.get_content_area().pack_start(self.problem, False, False, 0)

    def settings(self):
        values = video_selection(self.controls, self.current).record()
        for name, control in self.controls.items():
            if name in ("resolution", "fps", "bitrate_kbps"):
                continue
            if isinstance(control, Gtk.ComboBoxText):
                values[name] = control.get_active_id()
            else:
                values[name] = control.get_active()
        settings = ConnectionSettings(**values)
        core.command("stream", core.Device(self.device.name, self.device.address, self.device.profile, settings),
                     native=["moonlight"], capabilities=self.capabilities)
        return settings

    def show_problem(self, message):
        self.problem.set_text(message)
        self.problem.show()


class PairDialog(Gtk.Dialog):
    def __init__(self, parent):
        super().__init__(title="配对设备", transient_for=parent, modal=True, destroy_with_parent=True, use_header_bar=True)
        style(self)
        self.set_default_size(410, 165)
        self.add_button("取消", Gtk.ResponseType.CANCEL)
        self.confirm = self.add_button("配对", Gtk.ResponseType.OK)
        self.confirm.get_style_context().add_class("suggested-action")
        self.set_default_response(Gtk.ResponseType.OK)
        self.devices = {}
        self.alive = True
        area = self.get_content_area()
        area.set_border_width(18)
        area.set_spacing(8)
        area.pack_start(label("设备地址", bold=True), False, False, 0)
        self.choices = Gtk.ComboBoxText.new_with_entry()
        self.entry = self.choices.get_child()
        self.entry.get_accessible().set_name("设备地址或名称")
        self.entry.set_placeholder_text("Tailscale IP、MagicDNS 或局域网地址")
        self.entry.set_activates_default(True)
        self.entry.connect("changed", lambda control: self.confirm.set_sensitive(bool(control.get_text().strip())))
        self.confirm.set_sensitive(False)
        area.pack_start(self.choices, False, False, 0)
        self.problem = label(wrap=True, dim=True)
        self.problem.set_no_show_all(True)
        area.pack_start(self.problem, False, False, 0)
        self.connect("destroy", lambda _: setattr(self, "alive", False))

    def find_nearby(self):
        from .discovery import nearby

        def found(devices):
            if self.alive:
                for device in devices:
                    self.devices[device.address] = device
                    self.choices.append(device.address, f"{device.name} · {device.address}")
            return GLib.SOURCE_REMOVE

        def discover():
            try:
                devices = nearby()
            except (ValueError, OSError, subprocess.SubprocessError):
                devices = []
            GLib.idle_add(found, devices)

        threading.Thread(target=discover, name="farloom-nearby", daemon=True).start()

    def device(self):
        device = self.devices.get(self.choices.get_active_id())
        if device and self.entry.get_text() == f"{device.name} · {device.address}":
            return device
        address = core.normalize_address(self.entry.get_text())
        return core.Device(address if len(address) <= 64 else address.split(".")[0], address)


class Console(Gtk.ApplicationWindow):
    DEFAULT_SIZE = (960, 600)

    def __init__(self, application, store=None):
        super().__init__(application=application, title="远岚")
        self.store = store if store is not None else core.DeviceStore()
        self.selected = self.task = None
        self._updating = self._closing = self._store_failed = False
        self._db_busy = self._disposed = False
        self._timer = 0
        self._close_dialog = None
        self._history = deque(maxlen=30)
        self._rows = {}
        self._results = {}
        self._observations = {}
        self._catalogs = {}
        self._snapshots = {}
        self._resume_dialog = None
        self._display_dialog = None
        self._pending = None
        self._last_output = ""
        self.wide = False
        self._layout_source = 0
        self.set_default_size(*self.DEFAULT_SIZE)
        self.set_icon_name("farloom")
        style(self)
        header = nav_header("远岚")
        self.back_button = button("go-previous-symbolic", "我的设备", lambda _: self._show_list(), flat=True, compact=True)
        self.back_button.set_no_show_all(True)
        self.reload_button = button("view-refresh-symbolic", "重新读取设备列表", lambda _: self.reload(), icon_only=True)
        self.reload_button.set_no_show_all(True)
        self.host_button = button("preferences-desktop-remote-desktop-symbolic", "本机被控", self._open_host, flat=True, compact=True)
        self.host_button.set_tooltip_text("管理本机的被控服务（Ctrl+Shift+H）")
        header.pack_start(self.back_button)
        header.pack_start(self.reload_button)
        header.pack_end(self.host_button)
        self.set_titlebar(header)
        accel = Gtk.AccelGroup()
        self.add_accel_group(accel)
        for widget, shortcut in ((self.back_button, "<Alt>Left"), (self.host_button, "<Primary><Shift>h"),
                                 (self.reload_button, "<Primary>r")):
            key, mods = Gtk.accelerator_parse(shortcut)
            widget.add_accelerator("clicked", accel, key, mods, Gtk.AccelFlags.VISIBLE)
        self.connect("delete-event", self._delete)
        self.connect("destroy", self._destroyed)

        self.workspace = Gtk.Box()
        self.add(self.workspace)
        self.pages = Gtk.Stack(homogeneous=False, transition_type=Gtk.StackTransitionType.CROSSFADE, transition_duration=120)
        devices = column(10)
        devices.set_border_width(14)
        self.sidebar = scrolled(devices)
        self.sidebar.get_style_context().add_class("fl-sidebar")
        self.workspace.pack_start(self.sidebar, False, True, 0)
        self.workspace.pack_start(self.pages, True, True, 0)
        self.pages.add_named(column(), "list")
        bar = Gtk.Box(spacing=10)
        bar.pack_start(label("我的设备", bold=True, scale=1.15), True, True, 0)
        self.add_button = button("list-add-symbolic", "配对设备" if runtime.available() else "添加设备",
                                 lambda _: self.discover_nearby() if runtime.available() else self.edit_device(), icon_only=True)
        bar.pack_end(self.add_button, False, False, 0)
        devices.pack_start(bar, False, False, 0)
        self.rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.SINGLE, activate_on_single_click=True)
        self.rows.get_style_context().add_class("fl-sources")
        self.rows.get_accessible().set_name("已保存的设备")
        self.rows.connect("row-activated", lambda _, row: self._open_row(row))
        self.rows.connect_after("move-cursor", lambda box, *_: self._sidebar_cursor(box))
        devices.pack_start(self.rows, False, False, 0)

        empty = column(12)
        empty.set_border_width(20)
        empty.set_valign(Gtk.Align.CENTER)
        empty.set_halign(Gtk.Align.CENTER)
        self.empty_icon = tile("computer-symbolic", 28)
        self.empty_icon.set_halign(Gtk.Align.CENTER)
        self.empty_title = label("正在读取设备列表", bold=True, scale=1.2)
        self.empty_title.set_halign(Gtk.Align.CENTER)
        self.empty_detail = label(dim=True, wrap=True)
        self.empty_detail.set_no_show_all(True)
        self.empty_button = button("list-add-symbolic", "配对设备" if runtime.available() else "添加设备",
                                   lambda _: self.discover_nearby() if runtime.available() else self.edit_device(), primary=True)
        self.empty_button.set_halign(Gtk.Align.CENTER)
        for widget in (self.empty_icon, self.empty_title, self.empty_detail, self.empty_button):
            empty.pack_start(widget, False, False, 0)
        self.pages.add_named(scrolled(empty), "empty")
        self.pages.set_visible_child_name("empty")

        detail = column(12)
        detail.set_border_width(20)
        self.detail_scroll = scrolled(detail)
        self.detail_scroll.set_policy(Gtk.PolicyType.EXTERNAL, Gtk.PolicyType.AUTOMATIC)
        self.pages.add_named(self.detail_scroll, "device")
        head = Gtk.Box(spacing=12)
        head.pack_start(tile("video-display-symbolic", 30), False, False, 0)
        names = column(4)
        self.host = label(bold=True, scale=1.5, wrap=True, max_lines=2)
        self.address = label(dim=True, wrap=True, max_lines=2, hyphenate=False)
        self.address.set_selectable(True)
        names.pack_start(self.host, False, False, 0)
        names.pack_start(self.address, False, False, 0)
        head.pack_start(names, True, True, 0)
        detail.pack_start(head, False, False, 0)

        controls = Gtk.Box(spacing=8)
        self.action_buttons = {}
        for action, icon in (("stream", "video-display-symbolic"), ("pair", "dialog-password-symbolic")):
            widget = self._action_button(action, icon)
            controls.pack_start(widget, False, False, 0)
        detail.pack_start(controls, False, False, 0)
        self.displays_button = button("video-display-symbolic", "显示器", lambda _: self.task and self.task.display_command("open_displays"))
        self.displays_button.set_tooltip_text("选择远程显示器（Ctrl+Alt+Shift+G）")
        self.displays_button.set_no_show_all(True)
        controls.pack_start(self.displays_button, False, False, 0)
        status = Gtk.Box(spacing=10)
        status.get_accessible().set_role(Atk.Role.STATUSBAR)
        self.status_icon = Gtk.Image.new_from_icon_name("dialog-information-symbolic", Gtk.IconSize.BUTTON)
        self.spinner = Gtk.Spinner()
        self.spinner.set_no_show_all(True)
        for widget in (self.status_icon, self.spinner):
            widget.set_valign(Gtk.Align.START)
            status.pack_start(widget, False, False, 0)
        status_text = column(4)
        self.status_title = label(bold=True, wrap=True)
        self.status_detail = label(dim=True, wrap=True)
        self.status_detail.set_selectable(True)
        status_text.pack_start(self.status_title, False, False, 0)
        status_text.pack_start(self.status_detail, False, False, 0)
        status.pack_start(status_text, True, True, 0)
        self.cancel_button = button("process-stop-symbolic", "取消", self._request_cancel)
        self.cancel_button.set_no_show_all(True)
        self.cancel_button.set_valign(Gtk.Align.START)
        status.pack_end(self.cancel_button, False, False, 0)
        self.status_box = status
        status.set_no_show_all(True)
        status_text.show_all()
        self.status_icon.show()
        detail.pack_start(status, False, False, 0)

        self.trace = Gtk.Expander(label="客户端日志")
        self.trace.set_no_show_all(True)
        trace_scroll = Gtk.ScrolledWindow()
        trace_scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        trace_scroll.set_shadow_type(Gtk.ShadowType.IN)
        trace_scroll.set_min_content_height(104)
        self.trace_view = Gtk.TextView(editable=False, cursor_visible=False, monospace=True,
                                       wrap_mode=Gtk.WrapMode.WORD_CHAR, left_margin=8, right_margin=8)
        self.trace_view.get_accessible().set_name("本次客户端输出")
        trace_scroll.add(self.trace_view)
        self.trace.add(trace_scroll)
        trace_scroll.show_all()
        detail.pack_start(self.trace, False, False, 0)

        self.activity = Gtk.Expander(label="本次活动")
        self.activity.set_no_show_all(True)
        self.activity_text = label(dim=True, wrap=True)
        self.activity_text.set_margin_top(6)
        self.activity_text.set_selectable(True)
        self.activity.add(self.activity_text)
        self.activity_text.show()
        detail.pack_start(self.activity, False, False, 0)

        settings = column(8)
        settings.pack_start(Gtk.Separator(), False, False, 0)
        quality = Gtk.Box(spacing=10)
        quality.pack_start(label("连接画质", bold=True), True, True, 0)
        self.quality = resolution_combo()
        self.quality.connect("changed", self._quality_changed)
        quality.pack_end(self.quality, False, False, 0)
        self.settings_button = button("preferences-system-symbolic", "连接设置", lambda _: self.open_settings(), icon_only=True)
        quality.pack_end(self.settings_button, False, False, 0)
        settings.pack_start(quality, False, False, 0)
        self.specs = label(dim=True, wrap=True)
        settings.pack_start(self.specs, False, False, 0)
        detail.pack_start(settings, False, False, 0)

        applications = column(6)
        app_header = Gtk.Box(spacing=10)
        app_header.pack_start(label("应用", bold=True), False, False, 0)
        self.app_hint = label(dim=True, wrap=True)
        app_header.pack_start(self.app_hint, True, True, 0)
        self.app_refresh = button("view-refresh-symbolic", "读取应用目录", lambda _: self.start_action("list"), icon_only=True)
        self.action_buttons["list"] = self.app_refresh
        app_header.pack_end(self.app_refresh, False, False, 0)
        applications.pack_start(app_header, False, False, 0)
        self.show_hidden = Gtk.CheckButton(label="显示隐藏应用")
        self.show_hidden.connect("toggled", lambda _: self._render_catalog())
        applications.pack_start(self.show_hidden, False, False, 0)
        self.app_rows = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE)
        self.app_rows.get_accessible().set_name("主机应用目录")
        applications.pack_start(self.app_rows, False, False, 0)
        detail.pack_start(applications, False, False, 0)

        self.tools = Gtk.Expander(label="设备管理与诊断")
        tools = flow(spacing=4)
        for action, icon in (("status", "view-refresh-symbolic"), ("diagnose", "network-wired-symbolic")):
            tools.add(self._action_button(action, icon, flat=True))
        self.edit_button = button("document-edit-symbolic", "编辑设备", lambda _: self.edit_device(self.selected), icon_only=True)
        self.remove_button = button("user-trash-symbolic", "移除设备", self._confirm_remove, icon_only=True)
        for widget in (self.edit_button, self.remove_button):
            tools.add(widget)
        self.tools.add(tools)
        detail.pack_start(self.tools, False, False, 0)
        self.connect("size-allocate", self._queue_layout)
        self.show_all()
        self.reload()

    def _sidebar_cursor(self, box):
        row = box.get_selected_row()
        if self.wide and row is not None and row.device != self.selected:
            self._open_row(row)
        return False

    def _queue_layout(self, _, allocation):
        threshold = max(780, self.create_pango_layout("M" * 60).get_pixel_size()[0])
        self._want_wide = allocation.width >= threshold
        if self.wide != self._want_wide and not self._layout_source:
            self._layout_source = GLib.idle_add(self._apply_layout)

    def _apply_layout(self):
        self._layout_source = 0
        self.wide = self._want_wide
        focus = self.get_focus()
        if self.wide and not self.selected and self._rows and not self._db_busy:
            row = next((row for row in self._rows.values() if focus in (row, row.quick)), self.rows.get_row_at_index(0))
            self._open_row(row, focus=False)
        self._fit_panes()
        if focus is not None and not focus.get_mapped() and self.selected:
            (self._rows[self.selected.address] if self.wide else self.back_button).grab_focus()
        return GLib.SOURCE_REMOVE

    def _fit_panes(self):
        listing = self.selected is None and bool(self._rows)
        self.sidebar.set_size_request(246 if self.wide else -1, -1)
        self.workspace.set_child_packing(self.sidebar, not self.wide, True, 0, Gtk.PackType.START)
        self.sidebar.set_visible(bool(self._rows) and (self.wide or listing))
        self.pages.set_visible(not listing or self.wide)
        self.back_button.set_visible(not self.wide and self.selected is not None)
        self.reload_button.set_visible(self.wide or self.selected is None)

    def _action_button(self, action, icon, *, flat=False):
        callback = (lambda _: self._open_primary()) if action == "stream" else (lambda _: self.start_action(action))
        widget = button(icon, ACTIONS[action], callback, primary=action == "stream", flat=flat)
        self.action_buttons[action] = widget
        return widget

    def _open_host(self, _):
        from .host_gui import open_host
        open_host(self)

    def discover_nearby(self):
        if self.task or self._db_busy or self._closing:
            return
        dialog = PairDialog(self)

        def respond(widget, response):
            if self._db_busy:
                return
            if response != Gtk.ResponseType.OK:
                widget.destroy()
                return
            try:
                device = widget.device()
            except ValueError as exc:
                widget.problem.set_text(str(exc))
                widget.problem.show()
                return

            def save():
                if not any(item.address == device.address for item in self.store.all()):
                    self.store.put(device)
                return self.store.all()

            def saved(registered, error):
                if error is not None:
                    widget.set_sensitive(True)
                    widget.problem.set_text(str(error))
                    widget.problem.show()
                    return
                widget.destroy()
                self._display_devices(registered, device.address, (None, False), None)
                if self.selected and self.selected.address == device.address:
                    self.start_action("pair")

            widget.set_sensitive(False)
            self._registry(save, saved)

        dialog.connect("response", respond)
        dialog.connect("delete-event", lambda *_: self._db_busy)
        dialog.show_all()
        dialog.entry.grab_focus()
        dialog.find_nearby()

    def _host_can_close(self):
        from .host_gui import close_for_parent
        return close_for_parent(self)

    def reload(self, open_address=None):
        if self.task or self._db_busy or self._closing:
            return
        open_address = open_address or (self.selected.address if self.selected else None)
        focused = self.get_focus()
        list_focus = next(((address, focused is row.quick) for address, row in self._rows.items()
                           if focused is row or focused is row.quick), (None, False))
        if not self._rows:
            self.empty_title.set_text("正在读取设备列表")
        self._registry(self.store.all, lambda devices, error: self._display_devices(devices, open_address, list_focus, error))

    def _registry(self, work, done):
        # The registry may wait on another process's flock or on filesystem I/O.
        self._db_busy = True
        self._sensitivity()

        def finish(value, error):
            self._db_busy = False
            if not self._disposed:
                if self._closing:
                    self.destroy()
                else:
                    done(value, error)
                    self._sensitivity()
            return GLib.SOURCE_REMOVE

        def run():
            try:
                value = work()
            except Exception as exc:
                GLib.idle_add(finish, None, exc)
            else:
                GLib.idle_add(finish, value, None)

        threading.Thread(target=run, name="farloom-registry", daemon=False).start()

    def _display_devices(self, devices, open_address, list_focus, error):
        for row in self._rows.values():
            row.destroy()
        self._rows.clear()
        self._store_failed = error is not None
        if error:
            self.empty_title.set_text("无法读取设备列表")
            self.empty_detail.set_text(f"{error}\n修复后请重新读取设备列表。")
            devices = []
        else:
            self.empty_title.set_text("尚未添加设备")
            self.empty_detail.set_text("")
        self.empty_detail.set_visible(bool(error))
        self.empty_button.set_visible(not self._store_failed)
        keep = {d.address for d in devices}
        if not error:
            self._results = {addr: result for addr, result in self._results.items() if addr in keep}
            self._observations = {addr: state for addr, state in self._observations.items() if addr in keep}
            self._catalogs = {addr: apps for addr, apps in self._catalogs.items() if addr in keep}
            self._snapshots = {addr: snapshot for addr, snapshot in self._snapshots.items() if addr in keep}
            self._history = deque((h for h in self._history if h[0] in keep), maxlen=30)
        for device in devices:
            row = Gtk.ListBoxRow()
            row.device = device
            row.set_tooltip_text(f"{device.name}\n{device.address}")
            line = Gtk.Box(spacing=8, margin=7)
            line.pack_start(tile("computer-symbolic", 16), False, False, 0)
            names = column(2)
            names.pack_start(label(device.name, bold=True), False, False, 0)
            row.endpoint = label(device.address, dim=True, scale=.9)
            names.pack_start(row.endpoint, False, False, 0)
            line.pack_start(names, True, True, 0)
            row.state = label(dim=True, scale=.9)
            names.pack_start(row.state, False, False, 0)
            row.quick = button("media-playback-start-symbolic", "快捷连接", lambda _, current=row: self._quick_connect(current), icon_only=True)
            row.quick.set_valign(Gtk.Align.CENTER)
            line.pack_start(row.quick, False, False, 0)
            row.add(line)
            self.rows.add(row)
            self._rows[device.address] = row
        self.rows.show_all()
        if open_address in self._rows:
            self._open_row(self._rows[open_address], reset_scroll=self.selected is None or self.selected.address != open_address)
            if self.wide and list_focus[0] in self._rows:
                row = self._rows[list_focus[0]]
                (row.quick if list_focus[1] else row).grab_focus()
        else:
            self._show_list(*list_focus)

    def _show_list(self, address=None, quick=False):
        address = address or (self.selected.address if self.selected else None)
        row = self._rows.get(address) or self.rows.get_row_at_index(0)
        if self.wide and row:
            self._open_row(row, focus=False)
            (row.quick if quick else row).grab_focus()
            return
        self.selected = None
        self.rows.unselect_all()
        self.pages.set_visible_child_name("list" if self._rows else "empty")
        self._notice(UNVERIFIED)
        self._show_output("")
        self._show_history()
        self._sensitivity()
        row = self._rows.get(address)
        target = row.quick if row is not None and quick else row or self.rows.get_row_at_index(0)
        (target or (self.reload_button if self._store_failed else self.empty_button)).grab_focus()

    def _open_row(self, row, *, reset_scroll=True, focus=True):
        device = row.device
        if self._db_busy or self._closing or self._rows.get(device.address) is not row:
            return
        self.selected = device
        self.rows.select_row(row)
        self.pages.set_visible_child_name("device")
        self.host.set_text(device.name)
        self.host.set_tooltip_text(device.name)
        self.address.set_text(device.address)
        self.address.set_tooltip_text(device.address)
        self._updating = True
        key = resolution_key(core.connection_settings(device))
        if key is None:
            self.quality.set_active(-1)
        else:
            self.quality.set_active_id(key)
        self._updating = False
        self.specs.set_text(core.connection_settings(device).summary)
        self._render_catalog()
        self._render_status()
        self._show_history()
        self._sensitivity()
        if reset_scroll:
            self.activity.set_expanded(False)
            self.tools.set_expanded(False)
            self.detail_scroll.get_vadjustment().set_value(0)
            if focus:
                (self.cancel_button if self._task_in_view() else row if self.wide else self.back_button).grab_focus()

    def _quick_connect(self, row):
        if self._db_busy or self._closing or self._rows.get(row.device.address) is not row:
            return
        if self.task and self.task.device.address != row.device.address:
            return
        self._open_row(row)
        if not self.task:
            if self._observations.get(row.device.address) == "待配对":
                self.start_action("pair")
            else:
                self._open_primary()

    def _active_app(self, device):
        snapshot = self._snapshots.get(device.address) if device else None
        if snapshot is not None and self._observations.get(device.address) == OCCUPIED:
            return snapshot.active_app
        return None

    def _open_primary(self):
        app = self._active_app(self.selected)
        if app:
            self._confirm_resume(self.selected, app)
        else:
            self.start_action("stream")

    def _task_in_view(self):
        return self.task and self.selected and self.task.device.address == self.selected.address

    def _render_status(self):
        if not self.selected:
            return
        if self._task_in_view():
            notice, output, expanded = self._pending, self._task_output(self.task), self.task.action in ("pair", "list")
        else:
            notice, output, expanded = self._results.get(self.selected.address, (UNVERIFIED, "", False))
        self._notice(notice)
        self._show_output(output)
        self.trace.set_expanded(expanded)

    def _notice(self, notice):
        self.status_title.set_text(notice.title)
        self.status_detail.set_text(notice.detail)
        self.status_box.set_visible(notice != UNVERIFIED)
        self.status_icon.set_from_icon_name("dialog-warning-symbolic" if notice.error else "dialog-information-symbolic", Gtk.IconSize.BUTTON)

    def _sensitivity(self):
        busy = self.task is not None or self._db_busy or self._resume_dialog is not None
        self._fit_panes()
        self.back_button.set_sensitive(not self._db_busy and not self._closing)
        self.rows.set_sensitive(not self._db_busy)
        self.reload_button.set_sensitive(not busy)
        for widget in (self.add_button, self.empty_button):
            widget.set_sensitive(not busy and not self._store_failed)
        for widget in (*self.action_buttons.values(), self.quality, self.settings_button, self.edit_button,
                       self.remove_button, self.app_refresh, self.show_hidden):
            widget.set_sensitive(not busy and self.selected is not None)
        catalog = self._catalogs.get(self.selected.address, ()) if self.selected else ()
        by_id = self.selected and self.selected.address in self._snapshots
        for row in self.app_rows.get_children():
            row.launch.set_sensitive(not busy and self.selected is not None and (by_id or
                                     (name_is_unique(row.app, catalog) and not row.app.name.startswith("-"))))
        active_app = self._active_app(self.selected)
        caption = "继续会话" if active_app else ACTIONS["stream"]
        primary = self.action_buttons["stream"]
        primary.set_label(caption)
        primary.get_accessible().set_name(caption)
        primary.set_tooltip_text("只继续已核实的活动应用" if active_app else "进入桌面；不会自动结束其他应用")
        needs_pair = self.selected and self._observations.get(self.selected.address) == "待配对"
        for action, is_primary in (("stream", not needs_pair), ("pair", needs_pair)):
            context = self.action_buttons[action].get_style_context()
            for css in ("suggested-action", "fl-primary"):
                (context.add_class if is_primary else context.remove_class)(css)
        own = bool(self._task_in_view())
        # Pairing can wait for a person indefinitely, and a stream stays active
        # for its whole session. Their text and cancel action convey the state
        # without keeping GTK's animation clock awake for the entire operation.
        local_loading = bool(self._db_busy or (own and self.task.action not in ("pair", "stream")))
        self.status_icon.set_visible(not local_loading)
        self.spinner.set_visible(local_loading)
        self.displays_button.set_visible(bool(own and getattr(self.task, "display_ready", False)))
        self.cancel_button.set_visible(own)
        self.cancel_button.set_sensitive(own and not self.task.stop_requested.is_set())
        caption = "停止本次连接" if own and self.task.action == "stream" else "取消"
        self.cancel_button.set_label(caption)
        self.cancel_button.get_accessible().set_name(caption)
        if local_loading:
            self.spinner.start()
        else:
            self.spinner.stop()
        for address, row in self._rows.items():
            active = self.task and self.task.device.address == address
            status = self._observations.get(address, "尚未验证")
            if active:
                status = f"{ACTIONS[self.task.action]}请求中"
            row.state.set_text(status)
            row.state.set_visible(status != "尚未验证")
            row.endpoint.set_visible(status == "尚未验证")
            row.get_accessible().set_name(f"{row.device.name}，{address}，{status}；打开设备主页")
            caption = "查看操作" if active else ("继续会话" if self._active_app(row.device) else "PIN 配对" if status == "待配对" else "快捷连接")
            row.quick.set_tooltip_text(caption)
            row.quick.set_sensitive(not busy or bool(active))
            row.quick.get_accessible().set_name(f"{caption}：{row.device.name}")

    def edit_device(self, device=None):
        if self.task or self._store_failed or self._db_busy:
            return
        dialog = DeviceDialog(self, device)

        def response(dlg, result):
            if self._db_busy:
                return
            if result == Gtk.ResponseType.OK:
                try:
                    value = dlg.device()
                except ValueError as exc:
                    dlg.show_problem(str(exc))
                    return

                def saved(_, error):
                    if error:
                        dlg.set_sensitive(True)
                        dlg.show_problem(str(error))
                    else:
                        dlg.destroy()
                        self.reload(value.address)

                previous = dlg.previous
                dlg.set_sensitive(False)
                self._registry(lambda: self.store.put(value, previous=previous), saved)
            else:
                dlg.destroy()

        dialog.connect("response", response)
        dialog.connect("delete-event", lambda *_: self._db_busy)
        dialog.show_all()

    def _quality_changed(self, combo):
        key = combo.get_active_id()
        active = resolution_key(core.connection_settings(self.selected)) if self.selected else None
        if self._updating or self._db_busy or self.task or not self.selected or key in (None, active):
            return
        device = self.selected
        def saved(_, error):
            if error:
                self._updating = True
                if active is None:
                    combo.set_active(-1)
                else:
                    combo.set_active_id(active)
                self._updating = False
                self._notice(Notice("画质未保存", str(error), True))
            else:
                self.reload(device.address)

        self._notice(Notice("正在保存画质", device.name))
        self._registry(lambda: self.store.put(replace(device, settings=select_resolution(core.connection_settings(device), key)),
                                              previous=device.address), saved)

    def open_settings(self):
        if self.task or self._db_busy or self._closing or self.selected is None:
            return
        device = self.selected

        def opened(capabilities, error):
            if error:
                self._notice(Notice("无法读取客户端功能", _clean(str(error)), True))
                return
            dialog = SettingsDialog(self, device, capabilities)

            def response(dlg, result):
                if self._db_busy:
                    return
                if result != Gtk.ResponseType.OK:
                    dlg.destroy()
                    return
                try:
                    settings = dlg.settings()
                except ValueError as exc:
                    dlg.show_problem(str(exc))
                    return
                value = core.Device(device.name, device.address, device.profile, settings)
                dlg.set_sensitive(False)

                def saved(_, error):
                    if error:
                        dlg.set_sensitive(True)
                        dlg.show_problem(str(error))
                    else:
                        dlg.destroy()
                        self.reload(device.address)

                self._registry(lambda: self.store.put(value, previous=device.address), saved)

            dialog.connect("response", response)
            dialog.connect("delete-event", lambda *_: self._db_busy)
            dialog.show_all()
            dialog.controls["resolution"].grab_focus()

        self._registry(core.native_capabilities, opened)

    def _render_catalog(self):
        if not hasattr(self, "app_rows"):
            return
        for row in self.app_rows.get_children():
            row.destroy()
        catalog = self._catalogs.get(self.selected.address) if self.selected else None
        self.show_hidden.set_visible(any(app.hidden for app in catalog or ()))
        self.app_rows.set_visible(bool(catalog))
        if catalog is None:
            self.app_hint.set_text("未读取")
            return
        visible = [app for app in catalog if self.show_hidden.get_active() or not app.hidden]
        self.app_hint.set_text(f"{len(visible)} 个")
        for app in sorted(visible, key=lambda item: (item.name_key, item.id)):
            row = Gtk.ListBoxRow()
            row.app, row.address = app, self.selected.address
            content = Gtk.Box(spacing=12, margin=10)
            names = column(3)
            names.pack_start(label(app.name, bold=True), False, False, 0)
            descriptions = [caption for enabled, caption in ((app.hidden, "隐藏应用"), (app.hdr, "支持 HDR"),
                                                              (app.direct_launch, "支持直接启动")) if enabled]
            if not name_is_unique(app, catalog):
                descriptions.append(f"应用 ID：{app.id}" if self.selected.address in self._snapshots
                                    else "名称重复，请先修改主机应用名称")
            names.pack_start(label(" · ".join(descriptions) or "主机应用", dim=True, wrap=True), False, False, 0)
            content.pack_start(names, True, True, 0)
            row.launch = button("media-playback-start-symbolic", "启动", lambda _, current=row: self._start_app(current))
            row.launch.set_valign(Gtk.Align.CENTER)
            content.pack_end(row.launch, False, False, 0)
            row.add(content)
            self.app_rows.add(row)
        self.app_rows.show_all()
        self._sensitivity()

    def _start_app(self, row):
        if (self.selected is None or row.address != self.selected.address or row.get_parent() is not self.app_rows
                or self.task or self._db_busy or self._closing):
            return
        self.start_action("stream", app=row.app)

    def _question(self, title, detail, accept, on_response, *, destructive=True):
        dialog = Gtk.MessageDialog(transient_for=self, modal=True, destroy_with_parent=True,
                                   message_type=Gtk.MessageType.QUESTION, buttons=Gtk.ButtonsType.NONE, text=title)
        dialog.format_secondary_text(detail)
        dialog.add_button("取消", Gtk.ResponseType.CANCEL)
        dialog.add_button(accept, Gtk.ResponseType.ACCEPT).get_style_context().add_class("destructive-action" if destructive else "suggested-action")
        dialog.set_default_response(Gtk.ResponseType.CANCEL)

        def response(dlg, result):
            dlg.destroy()
            on_response(result == Gtk.ResponseType.ACCEPT)

        dialog.connect("response", response)
        dialog.show_all()
        return dialog

    def _confirm_resume(self, device, app):
        if self._resume_dialog or self.task or self._db_busy or self._closing or self.selected != device:
            return
        snapshot = self._snapshots.get(device.address)
        if snapshot is None or snapshot.active_app != app:
            return

        def confirmed(yes):
            self._resume_dialog = None
            if (yes and self.selected == device and self._snapshots.get(device.address) is snapshot
                    and self._observations.get(device.address) == OCCUPIED):
                self.start_action("stream", app=app, resume=True)
            self._sensitivity()

        self._resume_dialog = self._question(
            f"继续“{_app_label(app, snapshot.apps)}”？",
            f"{device.name} · {device.address}\n仅恢复这个活动应用，不启动或结束其他应用。",
            "继续会话", confirmed, destructive=False,
        )
        self._sensitivity()

    def _confirm_remove(self, _):
        device = self.selected
        if self.task or self._db_busy or not device:
            return

        def removed(_, error):
            if error:
                self._notice(Notice("设备未移除", str(error), True))
            else:
                self._show_list()
                self.reload()

        def confirmed(yes):
            if yes:
                self._notice(Notice("正在移除设备", device.name))
                self._registry(lambda: self.store.remove(device.address), removed)

        self._question(f"移除“{device.name}”？", f"{device.address}\n仅从远岚移除，不解除 Moonlight 与主机的配对。", "移除", confirmed)

    def start_action(self, action, *, app=None, resume=False):
        if self.task or self._db_busy or self._closing or self._resume_dialog or not self.selected or action not in ACTIONS:
            return
        snapshot = self._snapshots.get(self.selected.address)
        if action == "stream" and app is None and self.selected.address in self._catalogs:
            try:
                app = select_desktop(self._catalogs[self.selected.address], by_id=snapshot is not None)
            except ValueError as exc:
                self._notice(Notice("请先选择应用", str(exc), True))
                return
        self.task = Task(action, self.selected, app, expected_uuid=snapshot.host_uuid if snapshot else None,
                         resume=resume, selection=snapshot)
        self.task.display_event = self._display_event
        self.task.on_change = self._task_changed
        self._pending = {
            "stream": (Notice("正在复核会话", f"仅继续 {app.name}。") if resume else
                       Notice(f"已请求打开 {app.name if app else 'Desktop'}", "正在核对目标应用。")),
            "pair": Notice("等待 Moonlight 配对", "在 Moonlight 窗口或下方输出查看四位 PIN。" + APPROVE),
            "list": Notice("正在读取应用列表", self.selected.address),
            "status": Notice("正在核实主机状态", self.selected.address),
            "diagnose": Notice("正在检查路径", self.selected.address),
        }[action]
        self._render_status()
        self._sensitivity()
        self.task.start()

    def _task_changed(self, task):
        if not self._disposed and task is self.task:
            self._tick()

    def _metrics_due(self, task):
        self._timer = 0
        self._task_changed(task)
        return GLib.SOURCE_REMOVE

    def _display_event(self, task, event):
        if task is not self.task or self._disposed or task.stop_requested.is_set() or task.finished.is_set():
            return False
        if event["state"] == "display_ready":
            self._sensitivity()
        elif event["state"] == "display_picker":
            if self._display_dialog is None:
                from .display_picker import DisplayPicker
                self._display_dialog = DisplayPicker(self, task)
                def closed(_):
                    self._display_dialog = None
                    task.display_command("close_displays")
                self._display_dialog.connect("destroy", closed)
            self._display_dialog.present()
        elif self._display_dialog:
            self._display_dialog.receive(event)
        return False

    def _show_output(self, output):
        if self._last_output != output:
            self._last_output = output
            buf = self.trace_view.get_buffer()
            buf.set_text(output)
            self.trace_view.scroll_to_iter(buf.get_end_iter(), 0, False, 0, 1)
        self.trace.set_visible(bool(output))

    @staticmethod
    def _task_output(task):
        out = task.output()
        if task.action == "pair" and (task.finished.is_set() or task.stop_requested.is_set()):
            return re.sub(r"(?<![0-9])[0-9]{4}(?![0-9])", "••••", out)
        return out

    def _tick(self):
        task = self.task
        done = task.finished.is_set()
        out = self._task_output(task)
        if not done:
            if task.action == "pair" and not task.stop_requested.is_set():
                pins = PIN.findall(out)
                if pins:
                    self._pending = Notice(f"配对码  {pins[-1]}", APPROVE)
            notice = task.bridge_notice
            if notice is not None and not task.stop_requested.is_set():
                self._pending = notice
                if notice.expires_at is not None:
                    remaining = notice.expires_at - time.monotonic()
                    if remaining <= 0:
                        self._pending = METRICS_STALE
                    elif not self._timer:
                        self._timer = GLib.timeout_add(math.ceil(1000 * remaining), self._metrics_due, task)
            if self._task_in_view():
                if (self.status_title.get_text(), self.status_detail.get_text()) != (self._pending.title, self._pending.detail):
                    self._notice(self._pending)
                self._show_output(out)
            return
        if self._timer:
            GLib.source_remove(self._timer)
            self._timer = 0
        self.task = self._pending = None
        if self._display_dialog:
            self._display_dialog.destroy()
        if self._closing:
            self.destroy()
            return GLib.SOURCE_REMOVE
        address = task.device.address
        if not task.stop_requested.is_set():
            if task.snapshot is not None:
                self._snapshots[address] = task.snapshot
                self._catalogs[address] = task.snapshot.apps
            elif task.catalog is not None and not task.notice.error:
                self._catalogs[address] = task.catalog
        if task.notice.observation:
            self._observations[address] = task.notice.observation
        elif task.host_checked:
            self._observations[address] = (_host_notice(task.snapshot).observation if task.snapshot and not task.bridge_notice
                                           and not task.stop_requested.is_set() else UNKNOWN)
        elif task.action == "pair" and not task.notice.error and not task.stop_requested.is_set():
            self._observations.pop(address, None)
        self._results[address] = (task.notice, out, task.notice.error or task.action in ("pair", "list"))
        self._history.appendleft((address, f"{datetime.now():%H:%M}   {ACTIONS[task.action]} · {task.notice.title}"))
        if self.selected and self.selected.address == address:
            self._render_catalog()
            self._render_status()
            self._show_history()
        self._sensitivity()
        if task.action == "pair" and task.snapshot is not None and not task.notice.error and not task.stop_requested.is_set():
            if self.selected and self.selected.address == address:
                self.action_buttons["stream"].grab_focus()
        if task.resume_prompt and not task.stop_requested.is_set():
            self._confirm_resume(task.device, task.resume_prompt.app)
        return GLib.SOURCE_REMOVE

    def _show_history(self):
        entries = [entry for addr, entry in self._history if self.selected and addr == self.selected.address]
        self.activity_text.set_text("\n".join(entries))
        self.activity.set_visible(bool(entries))

    def _request_cancel(self, _):
        task = self.task
        if not task:
            return
        if task.action != "stream":
            self._cancel()
            return
        self._question("停止本次连接？", "这会关闭远岚启动的 Moonlight，不会向主机发送结束桌面的命令。",
                       "停止本次连接", lambda yes: self._cancel() if yes and self.task is task else None)

    def _cancel(self):
        if self.task:
            self.task.request_stop()
            self._pending = Notice("正在取消", "等待本次路径检查返回。" if self.task.action == "diagnose" else "正在结束本地 Moonlight 进程。")
            if self._task_in_view():
                self._render_status()
            self._sensitivity()

    def _delete(self, *_):
        if self._closing:
            return True
        if self._db_busy:
            if self._host_can_close():
                self._closing = True
                self.host_button.set_sensitive(False)
                self._notice(Notice("正在关闭", "等待本次设备列表操作完成。"))
            return True
        if self.task is None:
            return not self._host_can_close()
        if self._close_dialog:
            self._close_dialog.present()
            return True
        task = self.task

        def confirmed(yes):
            self._close_dialog = None
            if yes and self._host_can_close():
                if self.task is None:
                    self.destroy()
                elif self.task is task:
                    self._closing = True
                    self.host_button.set_sensitive(False)
                    self._cancel()

        self._close_dialog = self._question("结束操作并关闭远岚？", f"{task.device.name}：{ACTIONS[task.action]}尚未结束。", "结束并关闭", confirmed)
        return True

    def _destroyed(self, *_):
        self._disposed = True
        if self._layout_source:
            GLib.source_remove(self._layout_source)
            self._layout_source = 0
        if self.task:
            self.task.request_stop()
        if self._timer:
            GLib.source_remove(self._timer)
            self._timer = 0


def main(argv=None):
    GLib.set_prgname("farloom")
    GLib.set_application_name("远岚")
    if not Gtk.init_check(None)[0]:
        print("无法打开图形显示。请在 Ubuntu 桌面会话中启动远岚。", file=sys.stderr)
        return 1
    app = Gtk.Application(application_id="io.farloom.Console", flags=Gio.ApplicationFlags.FLAGS_NONE)

    def activate(application):
        window = application.get_active_window()
        created = window is None
        window = window or Console(application)
        window.present()
        if created and runtime.available():
            GLib.idle_add(lambda: (window._open_host(None), False)[1])

    app.connect("activate", activate)
    return app.run(["farloom", *(argv or [])])


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
