"""Device registry and argv-only adapters to Moonlight Qt and Tailscale."""

import contextlib
import fcntl
import ipaddress
import json
import math
import os
import re
import selectors
import shutil
import signal
import socket
import statistics
import subprocess
import tempfile
import threading
import time
import unicodedata
import uuid
from dataclasses import asdict, dataclass
from pathlib import Path

from .apps import App, MAX_CATALOG_BYTES, parse_app_records, parse_catalog, select_desktop, select_id, select_live, select_name
from .settings import ConnectionSettings


@dataclass(frozen=True)
class Profile:
    label: str
    width: int
    height: int
    fps: int
    bitrate: int  # decimal Mbps; Moonlight Qt's CLI uses Kbps
    codec: str


DEFAULT_PROFILE = "balanced"
PROFILES = {
    "balanced": Profile("均衡", 1920, 1080, 60, 18, "H.264"),
    "fast": Profile("高刷新率", 1920, 1080, 120, 32, "auto"),
    "quality": Profile("1440p60 高清", 2560, 1440, 60, 35, "auto"),
    "ultra": Profile("1440p120 高刷", 2560, 1440, 120, 50, "auto"),
    "uhd": Profile("4K60 超清", 3840, 2160, 60, 80, "auto"),
    "relay": Profile("省流量", 1280, 720, 30, 4, "H.264"),
}
TAILNET = ipaddress.IPv4Network("100.64.0.0/10")
LAN = tuple(map(ipaddress.IPv4Network, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "127.0.0.0/8")))
LABEL = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\Z", re.ASCII)
FLATPAK_ID = "com.moonlight_stream.Moonlight"


def normalize_address(text: str) -> str:
    if not isinstance(text, str):
        raise ValueError("地址必须是字符串")
    text = text.strip().lower().removesuffix(".")
    try:
        address = ipaddress.IPv4Address(text)
    except ValueError:
        labels = text.split(".")
        if (len(text) <= 253 and all(LABEL.fullmatch(x) for x in labels)
                and not all(x.isdigit() for x in labels)
                and (len(labels) == 1 or text.endswith((".ts.net", ".local")))):
            return text
    else:
        if address in TAILNET or any(address in net for net in LAN):
            return str(address)
    raise ValueError("请输入 Tailscale IPv4、MagicDNS 名称或局域网地址；不要填写网址、端口或公网 IP")


@dataclass(frozen=True)
class Device:
    name: str
    address: str
    profile: str = DEFAULT_PROFILE
    settings: ConnectionSettings | None = None

    def __post_init__(self):
        name = self.name.strip() if isinstance(self.name, str) else ""
        if not 1 <= len(name) <= 64 or any(unicodedata.category(c).startswith("C") for c in name):
            raise ValueError("设备名称需为 1 至 64 个可显示字符")
        if not isinstance(self.profile, str) or self.profile not in PROFILES:
            raise ValueError("未知画质档位")
        settings = self.settings
        if isinstance(settings, dict):
            settings = ConnectionSettings.from_record(settings)
        if settings is not None and not isinstance(settings, ConnectionSettings):
            raise ValueError("连接设置格式无效")
        object.__setattr__(self, "name", name)
        object.__setattr__(self, "address", normalize_address(self.address))
        object.__setattr__(self, "settings", settings)

    def record(self):
        data = asdict(self)
        if self.settings is None:
            data.pop("settings")
        return data


def connection_settings(device: Device) -> ConnectionSettings:
    if device.settings is not None:
        return device.settings
    profile = PROFILES[device.profile]
    return ConnectionSettings(width=profile.width, height=profile.height, fps=profile.fps,
                              bitrate_kbps=profile.bitrate * 1000, codec=profile.codec)


def config_dir() -> Path:
    base = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    if not base.is_absolute():
        base = Path.home() / ".config"
    return base / "farloom"


class DeviceStore:
    """Lock read-modify-write across GUI/CLI processes; never replace corrupt state."""

    def __init__(self, path: Path | None = None):
        self.path = Path(path) if path is not None else config_dir() / "devices.json"

    def all(self) -> list[Device]:
        try:
            with self.path.open(encoding="utf-8") as file:
                data = json.load(file)
            if type(data.get("version")) is not int or data["version"] not in (1, 2) or not isinstance(data["devices"], list):
                raise ValueError
            devices = [Device(**item) for item in data["devices"]]
            if len({d.address for d in devices}) != len(devices):
                raise ValueError
            return devices
        except FileNotFoundError:
            return []
        except (KeyError, AttributeError, TypeError, ValueError) as e:
            raise ValueError(f"设备库格式损坏或版本不受支持，未覆盖原文件：{self.path}") from e

    @contextlib.contextmanager
    def _transaction(self):
        self.path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        fd = os.open(self.path.with_name(self.path.name + ".lock"), os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
        with os.fdopen(fd, "r+") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            devices = self.all()
            yield devices
            body = {"version": 2 if any(d.settings is not None for d in devices) else 1,
                    "devices": [d.record() for d in devices]}
            with tempfile.NamedTemporaryFile("w", dir=self.path.parent, delete=False, encoding="utf-8") as tmp:
                try:
                    json.dump(body, tmp, ensure_ascii=False, indent=2)
                    tmp.write("\n")
                    tmp.flush()
                    os.fsync(tmp.fileno())
                    os.replace(tmp.name, self.path)
                    dfd = os.open(self.path.parent, os.O_RDONLY | os.O_DIRECTORY)
                    try:
                        os.fsync(dfd)
                    finally:
                        os.close(dfd)
                finally:
                    Path(tmp.name).unlink(missing_ok=True)

    def put(self, device: Device, *, previous: str | None = None) -> None:
        previous = normalize_address(previous) if previous is not None else None
        with self._transaction() as devices:
            if device.address != previous and any(d.address == device.address for d in devices):
                raise ValueError("此地址已经在设备列表中")
            if previous is None:
                devices.append(device)
                return
            for i, old in enumerate(devices):
                if old.address == previous:
                    devices[i] = device
                    return
            raise ValueError("设备已被移除，请刷新列表")

    def remove(self, address: str) -> None:
        address = normalize_address(address)
        with self._transaction() as devices:
            for i, device in enumerate(devices):
                if device.address == address:
                    del devices[i]
                    return
            raise ValueError("找不到此设备")


def native_client() -> list[str]:
    override = os.environ.get("FARLOOM_MOONLIGHT")
    if override:
        binary = Path(override)
        if not binary.is_absolute() or not binary.is_file() or not os.access(binary, os.X_OK):
            raise ValueError("FARLOOM_MOONLIGHT 必须指向可执行文件的绝对路径")
        return [str(binary)]
    from . import runtime
    if runtime.available():
        return [runtime.binary("client")]
    native = shutil.which("moonlight")
    if native:
        return [native]
    flatpak = shutil.which("flatpak")
    if flatpak:
        return [flatpak, "run", FLATPAK_ID]
    raise FileNotFoundError("未找到 Moonlight Qt，请安装客户端或设置 FARLOOM_MOONLIGHT")


@dataclass(frozen=True)
class NativeResult:
    code: int
    stdout: str
    stderr: str = ""


class NativeError(ValueError):
    def __init__(self, message, result, event=None):
        super().__init__(message)
        self.result = result
        self.event = event


@dataclass(frozen=True)
class NativeCapabilities:
    version: str
    stream_options: frozenset[str]
    list_options: frozenset[str]
    bridge: bool = False
    display_picker: bool = False

    def require(self, action, options):
        supported = self.list_options if action == "list" else self.stream_options
        missing = sorted(set(options) - supported)
        if missing:
            joined = ", ".join("--" + name for name in missing)
            raise ValueError(f"Moonlight Qt {self.version} 不支持 {joined}；请升级客户端或选择受支持的设置")


MAX_NATIVE_BYTES = 512 * 1024
NATIVE_TOKEN = re.compile(r"[A-Za-z0-9_.:-]{1,128}\Z", re.ASCII)
NATIVE_STATES = frozenset(("capabilities", "inspecting", "inspected", "connecting", "connected", "video_ready",
                           "streaming", "resumed", "statistics", "failed", "cancelled", "disconnected",
                           "control_rejected", "disconnect_requested", "display_picker", "display_result"))
DISPLAY_COMMANDS = frozenset(("open_displays", "close_displays", "read_displays", "switch_display"))


def request_id():
    return "fl-" + uuid.uuid4().hex


def _object_pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("原生客户端返回了重复的 JSON 字段")
        result[key] = value
    return result


def _invalid_constant(value):
    raise ValueError(f"原生客户端返回了非有限 JSON 数值：{value}")


def _native_text(value, *, token=False, limit=2048):
    if (not isinstance(value, str) or not value.strip() or len(value.encode("utf-8")) > limit
            or any(unicodedata.category(char).startswith("C") for char in value)
            or (token and NATIVE_TOKEN.fullmatch(value) is None)):
        raise ValueError("原生客户端返回的文本或身份字段无效")
    return value


def _native_int(value, *, zero=True):
    if type(value) is not int or not -2_147_483_648 <= value <= 2_147_483_647 or (not zero and value == 0):
        raise ValueError("原生客户端返回的应用 ID 或整数无效")
    return value


def parse_native_record(line, token):
    """Validate one bounded metadata record before it can influence state."""
    if not isinstance(line, str) or len(line.encode("utf-8")) > MAX_NATIVE_BYTES:
        raise ValueError("原生客户端的状态记录过大")
    try:
        event = json.loads(line, object_pairs_hook=_object_pairs, parse_constant=_invalid_constant)
    except (json.JSONDecodeError, RecursionError) as exc:
        raise ValueError("原生客户端没有返回有效的 JSON 状态") from exc
    if (not isinstance(event, dict) or event.get("protocol") != "farloom-native"
            or type(event.get("protocol_version")) is not int or event["protocol_version"] != 1
            or event.get("request_id") != token or NATIVE_TOKEN.fullmatch(token) is None
            or event.get("state") not in NATIVE_STATES):
        raise ValueError("原生客户端协议、版本、请求身份或状态不匹配")
    return event


def native_records(output, token):
    if not isinstance(output, str) or len(output.encode("utf-8")) > MAX_NATIVE_BYTES:
        raise ValueError("原生客户端返回的信息过大")
    lines = output.splitlines()
    if not lines or len(lines) > 64 or any(not line.strip() for line in lines):
        raise ValueError("原生客户端没有返回完整的状态记录")
    return tuple(parse_native_record(line, token) for line in lines)


def validate_bridge_capabilities(output, token, version):
    records = native_records(output, token)
    if len(records) != 1:
        raise ValueError("原生客户端能力记录数量无效")
    event = records[0]
    if (event["state"] != "capabilities" or event.get("native_version") != version
            or event.get("app_id_domain") != "signed-int32-nonzero"
            or event.get("control_transport") != "private-stdin-pipe-jsonl"
            or event.get("streaming_evidence") != "native-render-statistics"
            or event.get("commands") != ["capabilities", "inspect", "start", "resume"]
            or event.get("controls") != ["cancel", "disconnect"]
            or any(event.get(name) is not True for name in ("start_by_id", "app_name_guard", "resume_only", "authenticated_inspect"))
            or any(event.get(name) is not False for name in ("atomic_session_compare", "remote_quit"))):
        raise ValueError("原生客户端没有提供受支持的身份、恢复和渲染证据能力")
    return event.get("display_picker") is True


@dataclass(frozen=True)
class HostSnapshot:
    host_uuid: str
    name: str
    state: str
    current_app_id: int
    apps: tuple[App, ...]
    server_codec_modes: int | None = None

    @property
    def active_app(self):
        return next((app for app in self.apps if app.id == self.current_app_id), None)

    @classmethod
    def from_event(cls, event, *, expected_uuid=None):
        host_uuid = _native_text(event.get("host_uuid"), token=True)
        if expected_uuid is not None and host_uuid.lower() != expected_uuid.lower():
            raise ValueError("主机身份已改变，请核对原生配对与设备；本次未连接")
        current = _native_int(event.get("current_app_id"))
        if (event.get("state") != "inspected" or event.get("paired") is not True
                or event.get("tls_pin_verified") is not True
                or event.get("host_state") != ("busy" if current else "ready")
                or event.get("hidden_source") != "saved_native_client_preferences"
                or event.get("direct_launch_source") != "saved_native_client_preferences"
                or type(event.get("server_codec_modes_known")) is not bool):
            raise ValueError("原生客户端没有返回经过认证的完整主机状态")
        modes = event.get("server_codec_modes")
        if event["server_codec_modes_known"]:
            _native_int(modes)
        elif modes is not None:
            raise ValueError("主机编码能力来源不明确")
        return cls(host_uuid, _native_text(event.get("name"), limit=512), event["host_state"], current,
                   parse_app_records(event.get("application_catalog")), modes)


class ResumeRequired(ValueError):
    def __init__(self, snapshot, app):
        super().__init__(f"主机正在使用“{app.name}”；请明确选择继续会话（resume），本次未启动或结束应用")
        self.snapshot, self.app = snapshot, app


class HostBusy(ValueError):
    def __init__(self, active, selected):
        current = f'正在运行“{active.name}”' if active else '活动应用未列在本次目录中'
        super().__init__(f'主机{current}，未启动“{selected.name}”或结束任何应用。')


@dataclass(frozen=True)
class PreparedStream:
    argv: list[str]
    app: App
    capabilities: NativeCapabilities
    snapshot: HostSnapshot | None = None
    request_id: str | None = None
    resume: bool = False


class NativeSession:
    """A request-scoped metadata consumer; it never reads media frames."""

    def __init__(self, prepared, settings):
        self.prepared, self.settings = prepared, settings
        self.snapshot = None
        self.rendered = self.disconnected = self.cancelled = False
        self.failure = None
        self.controls = {}
        self.last_event = None

    def control(self, command, *, control_id=None, display_id=None):
        if command not in ("cancel", "disconnect") and not (
                command in DISPLAY_COMMANDS and self.prepared.capabilities.display_picker and self.rendered):
            raise ValueError("不支持此本地连接动作")
        control_id = request_id() if control_id is None else _native_text(control_id, token=True)
        if control_id in self.controls:
            raise ValueError("重复的控制请求")
        record = {"request_id": self.prepared.request_id, "control_id": control_id, "command": command}
        if command == "switch_display":
            record["display_id"] = _native_text(display_id, limit=512)
        elif display_id is not None:
            raise ValueError("不应包含显示器参数")
        self.controls[control_id] = command, display_id
        return (json.dumps(record, separators=(",", ":"), allow_nan=False) + "\n").encode("ascii")

    def consume(self, line):
        event = parse_native_record(line, self.prepared.request_id)
        state = event["state"]
        expected = self.prepared.snapshot
        if "host_uuid" in event and _native_text(event["host_uuid"], token=True).lower() != expected.host_uuid.lower():
            raise ValueError("原生会话返回的主机身份不匹配")
        if "app_id" in event and _native_int(event["app_id"], zero=False) != self.prepared.app.id:
            raise ValueError("原生会话返回的应用身份不匹配")
        if "remote_app_quit_requested" in event and event["remote_app_quit_requested"] is not False:
            raise ValueError("原生会话试图改变远端应用结束语义")
        if state == "inspecting":
            _native_text(event.get("host_uuid"), token=True)
        elif state == "inspected":
            snapshot = HostSnapshot.from_event(event, expected_uuid=expected.host_uuid)
            select_live(self.prepared.app, snapshot.apps, by_id=True)
            if snapshot.current_app_id != (self.prepared.app.id if self.prepared.resume else 0):
                raise ValueError("主机当前会话已改变，请刷新后重新选择")
            self.snapshot = snapshot
        elif state in ("control_rejected", "disconnect_requested", "display_result"):
            pending = self.controls.pop(event.get("control_id"), None)
            if pending is None:
                raise ValueError("原生会话返回了其他控制请求的状态")
            command, target = pending
            if state == "display_result":
                if (command not in DISPLAY_COMMANDS or not self.rendered or "host_uuid" not in event or "app_id" not in event
                        or type(event.get("status")) is not int or not 100 <= event["status"] <= 599):
                    raise ValueError("无效的显示器响应")
                displays = event.get("displays")
                if not isinstance(displays, list) or len(displays) > 12:
                    raise ValueError("无效的显示器列表")
                ids, slots, current = set(), set(), []
                for output in displays:
                    if not isinstance(output, dict):
                        raise ValueError("无效的显示器")
                    identity = _native_text(output.get("id"), limit=512)
                    _native_text(output.get("name"), limit=512)
                    slot = _native_int(output.get("index"))
                    if (identity in ids or slot in slots or not 0 <= slot < 12 or type(output.get("current")) is not bool
                            or any(not 1 <= _native_int(output.get(key)) <= 32768 for key in ("width", "height"))):
                        raise ValueError("无效或重复的显示器")
                    ids.add(identity)
                    slots.add(slot)
                    if output["current"]:
                        current.append(identity)
                if len(current) > 1 or (event["status"] == 200 and command in ("read_displays", "switch_display")
                        and (not current or (target is not None and current != [target]))):
                    raise ValueError("主机未确认当前显示器")
            elif state == "control_rejected":
                raise ValueError("原生客户端拒绝了本次本地断开请求")
            elif command not in ("cancel", "disconnect") or event.get("remote_app_quit_requested") is not False:
                raise ValueError("原生断开没有确认保留远端应用")
        elif state == "display_picker":
            if not self.prepared.capabilities.display_picker or not self.rendered or "host_uuid" not in event or "app_id" not in event:
                raise ValueError("无法核实显示器选择请求的会话")
        elif state in ("failed", "cancelled"):
            if state == "failed":
                _native_text(event.get("error"))
                if "error_code" in event:
                    _native_int(event["error_code"])
                self.failure = event
            else:
                self.cancelled = True
        elif state in ("connecting", "connected", "video_ready", "streaming", "resumed", "statistics", "disconnected"):
            if self.snapshot is None or "host_uuid" not in event or "app_id" not in event:
                raise ValueError("原生会话状态缺少已验证的主机和应用身份")
            if state == "disconnected":
                if event.get("remote_app_quit_requested") is not False:
                    raise ValueError("原生断开没有确认保留远端应用")
                self.disconnected = True
            elif state == "connecting":
                if "operation" in event and event["operation"] != ("resume" if self.prepared.resume else "start"):
                    raise ValueError("原生会话动作不匹配")
                if "stage" in event:
                    _native_text(event["stage"], limit=512)
            elif state in ("video_ready", "streaming", "resumed", "statistics"):
                self._video(event)
                if state in ("streaming", "resumed", "statistics"):
                    if state == "statistics" and not self.rendered:
                        raise ValueError("原生统计缺少首次渲染状态")
                    if state in ("streaming", "resumed") and state != ("resumed" if self.prepared.resume else "streaming"):
                        raise ValueError("原生启动与恢复结果不匹配")
                    self.rendered = True
        else:
            raise ValueError("原生会话返回了不属于会话的状态")
        self.last_event = event
        return event

    def _video(self, event):
        video = event.get("negotiated")
        if (not isinstance(video, dict) or video.get("fps") is not None or "fps" not in video
                or video.get("fps_source") != "not_reported_by_protocol"
                or video.get("codec_source") != "rtsp_negotiation" or video.get("codec") not in ("h264", "hevc", "av1")
                or type(video.get("hardware_decoder")) is not bool or type(video.get("video_format")) is not int
                or video["video_format"] <= 0):
            raise ValueError("原生客户端的视频协商证据格式无效")
        if self.settings.codec != "auto" and video["codec"] != {"H.264": "h264", "HEVC": "hevc", "AV1": "av1"}[self.settings.codec]:
            raise ValueError("原生视频编码与本次请求不一致")
        if self.settings.decoder != "auto" and video["hardware_decoder"] != (self.settings.decoder == "hardware"):
            raise ValueError("原生解码器与本次请求不一致")
        if event["state"] == "video_ready":
            if video.get("width") is not None or video.get("height") is not None or video.get("dimensions_source") != "not_yet_observed":
                raise ValueError("视频准备状态不能冒充已解码画面尺寸")
            return
        if (video.get("dimensions_source") != "decoded_avframe" or type(video.get("width")) is not int
                or type(video.get("height")) is not int or (video["width"], video["height"]) != (self.settings.width, self.settings.height)):
            raise ValueError("实际解码画面尺寸与本次请求不一致")
        requested = event.get("requested")
        if requested != {"width": self.settings.width, "height": self.settings.height, "fps": self.settings.fps,
                         "bitrate_kbps": self.settings.bitrate_kbps,
                         "video_codec": {"H.264": "h264", "HEVC": "hevc", "AV1": "av1", "auto": "auto"}[self.settings.codec]}:
            raise ValueError("原生客户端报告的请求参数与本次连接不一致")
        frames = event.get("rendered_frames")
        if type(frames) is not int or frames < 0 or (not frames and event["state"] != "statistics"):
            raise ValueError("原生会话没有已渲染帧证据")
        for name, minimum, maximum in (("render_fps", 0, 10000), ("received_fps", 0, 10000),
                                       ("network_drop_pct", 0, 100), ("sample_duration_us", 0, 1e12)):
            value = event.get(name)
            if type(value) not in (int, float) or not math.isfinite(value) or not minimum <= value <= maximum:
                raise ValueError("原生客户端的渲染统计无效")
        if event["sample_duration_us"] <= 0 or (frames == 0) != (event["render_fps"] == 0):
            raise ValueError("原生会话没有有效的渲染速率证据")


_CAPABILITIES = {}
_CAPABILITIES_LOCK = threading.Lock()


def capture_native(argv, *, timeout=45) -> NativeResult:
    """Capture finite native metadata, with bounded output and process-group cleanup."""
    proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            start_new_session=True, cwd="/")
    output = {proc.stdout: bytearray(), proc.stderr: bytearray()}
    deadline = time.monotonic() + timeout
    try:
        with selectors.DefaultSelector() as streams:
            for pipe in output:
                streams.register(pipe, selectors.EVENT_READ)
            while streams.get_map():
                if time.monotonic() >= deadline:
                    raise ValueError("读取原生客户端信息超时，请检查客户端、地址和配对状态")
                for key, _ in streams.select(.1):
                    chunk = os.read(key.fd, 8192)
                    if not chunk:
                        streams.unregister(key.fileobj)
                    else:
                        output[key.fileobj].extend(chunk)
                        if len(output[key.fileobj]) > MAX_CATALOG_BYTES:
                            raise ValueError("原生客户端返回的信息过大，未继续操作")
        code = proc.wait(timeout=max(.1, deadline - time.monotonic()))
        return NativeResult(code, output[proc.stdout].decode("utf-8", "replace"),
                            output[proc.stderr].decode("utf-8", "replace"))
    except subprocess.TimeoutExpired as exc:
        raise ValueError("读取原生客户端信息超时，请检查客户端、地址和配对状态") from exc
    finally:
        if proc.returncode is None:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait()
        proc.stdout.close()
        proc.stderr.close()


def native_capabilities(native=None, *, runner=None) -> NativeCapabilities:
    native = list(native if native is not None else native_client())
    run = runner or capture_native
    executable = shutil.which(native[0]) or native[0]
    try:
        info = Path(executable).stat()
        identity = (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns)
    except OSError:
        identity = None
    key = (tuple(native), identity)
    with _CAPABILITIES_LOCK:
        cached = _CAPABILITIES.get(key)
        if cached is not None and time.monotonic() - cached[0] < 30:
            return cached[1]
    version = run([*native, "--version"], timeout=8)
    version_match = re.search(r"(?mi)^\s*(?:Moonlight(?: Qt)?\s+v?)?(\d+\.\d+\.\d+)(?:[-+\w.]*)\s*$", version.stdout)
    if version.code != 0 or version_match is None:
        raise ValueError("无法确认 Moonlight Qt 版本，请检查客户端路径并安装可用的官方客户端")
    options = {}
    for action in ("list", "stream"):
        result = run([*native, action, "--help"], timeout=8)
        if result.code != 0:
            raise ValueError(f"无法读取 Moonlight Qt 的 {action} 功能，请检查或升级客户端")
        options[action] = frozenset(re.findall(r"(?<!\S)--([a-z][a-z0-9-]*)(?=[\s=,<>]|$)", result.stdout))
    version = version_match[1]
    token = request_id()
    probe = run([*native, "capabilities", "--request-id", token], timeout=8)
    bridge = "farloom-native" in probe.stdout or probe.stdout.lstrip().startswith("{")
    picker = False
    if bridge:
        if probe.code != 0:
            raise ValueError("原生桥能力检查失败；未退回普通客户端的连接方式")
        picker = validate_bridge_capabilities(probe.stdout, token, version)
    caps = NativeCapabilities(version, options["stream"], options["list"], bridge=bridge, display_picker=picker)
    with _CAPABILITIES_LOCK:
        if len(_CAPABILITIES) >= 32:
            _CAPABILITIES.clear()
        _CAPABILITIES[key] = time.monotonic(), caps
    return caps


def command(action: str, device: Device, *, overlay: bool | None = None, app: App | None = None,
            native=None, capabilities=None, catalog_csv=False) -> list[str]:
    if action not in ("stream", "pair", "list"):
        raise ValueError("不支持此会话动作")
    argv = list(native if native is not None else native_client()) + [action, device.address]
    options = []
    if action == "list" and catalog_csv:
        if capabilities is None:
            raise ValueError("读取应用目录前必须检查客户端功能")
        options = ["--csv"]
    if action == "stream":
        argv.append(app.name if app is not None else "Desktop")
        if device.settings is None:
            p = PROFILES[device.profile]
            options = ["--resolution", f"{p.width}x{p.height}", "--fps", str(p.fps),
                       "--bitrate", str(p.bitrate * 1000), "--video-codec", p.codec]
        else:
            options = device.settings.argv()
        options += ["--absolute-mouse", "--no-quit-after"]
        if overlay is not None:
            options = [value for value in options if value not in ("--performance-overlay", "--no-performance-overlay")]
            if overlay:
                options.append("--performance-overlay")
            elif device.settings is not None:
                options.append("--no-performance-overlay")
    if capabilities is not None:
        capabilities.require(action, (value[2:] for value in options if value.startswith("--")))
    return argv + options


def load_catalog(device, *, native=None, capabilities=None, runner=None) -> tuple[App, ...]:
    native = list(native if native is not None else native_client())
    caps = capabilities or native_capabilities(native, runner=runner)
    if caps.bridge:
        return inspect_host(device, native=native, runner=runner).apps
    argv = command("list", device, native=native, capabilities=caps, catalog_csv=True)
    result = (runner or capture_native)(argv, timeout=45)
    if result.code != 0:
        raise NativeError("无法读取主机应用目录，请检查配对、地址和客户端输出", result)
    return parse_catalog(result.stdout)


def inspect_host(device, *, native, runner=None, expected_uuid=None) -> HostSnapshot:
    token = request_id()
    argv = [*native, "inspect", device.address, "--request-id", token]
    if expected_uuid is not None:
        argv += ["--host-uuid", _native_text(expected_uuid, token=True)]
    result = (runner or capture_native)(argv, timeout=65)
    records = native_records(result.stdout, token)
    final = records[-1]
    if result.code != 0:
        detail = _native_text(final.get("error")) if final["state"] == "failed" else "主机状态查询未完成"
        raise NativeError(detail, result, final)
    if tuple(event["state"] for event in records) != ("inspecting", "inspected"):
        raise ValueError("原生桥未返回完整的认证主机状态")
    saved_uuid = _native_text(records[0].get("host_uuid"), token=True)
    if expected_uuid is not None and saved_uuid.lower() != expected_uuid.lower():
        raise ValueError("主机身份已改变，请核对原生配对与设备；本次未连接")
    return HostSnapshot.from_event(final, expected_uuid=saved_uuid)


def _select_app(app, catalog, *, by_id=False):
    if isinstance(app, App):
        return select_live(app, catalog, by_id=by_id)
    if type(app) is int:
        return select_id(app, catalog, by_id=by_id)
    if isinstance(app, str):
        return select_name(app, catalog, by_id=by_id)
    if app is None:
        return select_desktop(catalog, by_id=by_id)
    raise ValueError("应用选择格式无效")


def prepare_bridge_stream(device, snapshot, *, native, capabilities, app=None, resume=False, control=False, overlay=None):
    selected = _select_app(app, snapshot.apps, by_id=True)
    active = snapshot.active_app
    if resume:
        if active is None or active.id != selected.id:
            raise ValueError("确认后主机活动应用已变化；未启动或结束远端应用")
    elif snapshot.current_app_id:
        if active is not None and active.id == selected.id:
            raise ResumeRequired(snapshot, selected)
        raise HostBusy(active, selected)
    token = request_id()
    settings = command("stream", device, native=native, app=selected, capabilities=capabilities, overlay=overlay)[len(native) + 3:]
    argv = [*native, "resume" if resume else "start", device.address, "--host-uuid", snapshot.host_uuid,
            "--app-id", str(selected.id), "--app-name=" + selected.name, "--request-id", token, *settings]
    if resume:
        argv.append("--resume-only")
    if control:
        argv.append("--control-stdin")
    return PreparedStream(argv, selected, capabilities, snapshot, token, resume)


def prepare_stream(device, *, app=None, native=None, capabilities=None, runner=None, overlay=None, resume=False):
    """Use the authenticated bridge when available; keep stock name-based compatibility otherwise."""
    native = list(native if native is not None else native_client())
    caps = capabilities or native_capabilities(native, runner=runner)
    if caps.bridge:
        snapshot = inspect_host(device, native=native, runner=runner)
        return prepare_bridge_stream(device, snapshot, native=native, capabilities=caps, app=app, resume=resume, overlay=overlay)
    if resume:
        raise ValueError("普通 Moonlight 无法核实主机会话，不能执行仅恢复模式")
    catalog = load_catalog(device, native=native, capabilities=caps, runner=runner)
    selected = _select_app(app, catalog)
    fresh = load_catalog(device, native=native, capabilities=caps, runner=runner)
    selected = select_live(selected, fresh)
    argv = command("stream", device, app=selected, native=native, capabilities=caps, overlay=overlay)
    return PreparedStream(argv, selected, caps)


def parse_pings(output: str) -> dict:
    """Summarize consecutive replies on the last observed path, excluding warm-up routes."""
    route, region, path = "unknown", None, None
    samples = []
    replies = timeouts = changes = 0
    for line in output.splitlines():
        line = line.strip()
        if line.lower().startswith("timeout waiting for ping"):
            timeouts += 1
        match = re.fullmatch(r"pong from .+? via (.+?) in <?(\d+(?:\.\d+)?)(ms|µs|us|s)", line, re.I)
        if not match:
            continue
        via, duration, unit = match.groups()
        via = via.lower()
        if via != path:
            changes += int(path is not None)
            path = via
            samples.clear()
        relay = re.fullmatch(r"derp\(([a-z0-9-]{1,32})\)", via)
        region = relay[1] if relay else None
        if relay:
            route = "relay"
        elif via.startswith(("peer-relay", "peer relay")):
            route = "peer-relay"
        elif re.fullmatch(r"(?:\[[0-9a-f:%]+\]|[\d.]+):\d+", via):
            route = "direct"
        else:
            route = "unknown"
        samples.append(round(float(duration) * {"s": 1000, "ms": 1, "us": .001, "µs": .001}[unit.lower()], 3))
        replies += 1
    descriptions = {"direct": "Tailscale 点对点直连", "relay": "Tailscale DERP 中继",
                    "peer-relay": "经 Tailscale 对等中继，需实测带宽", "unknown": "未测得已知 Tailscale 路径；核对登录、地址和访问策略"}
    detail = descriptions[route] + (f" · {region.upper()}" if region else "")
    return {"route": route, "detail": detail, "relay_region": region, "rtt_ms": samples[-1] if samples else None,
            "rtt_p50_ms": statistics.median(samples) if samples else None,
            "rtt_p95_ms": sorted(samples)[math.ceil(.95 * len(samples)) - 1] if samples else None,
            "path_samples": len(samples), "replies": replies, "timeouts": timeouts, "path_changes": changes}


def diagnose(address: str) -> dict:
    address = normalize_address(address)
    try:
        ip = ipaddress.IPv4Address(address)
    except ValueError:
        ip = None
    if (ip is not None and ip not in TAILNET) or address == "localhost" or address.endswith(".local"):
        return {"route": "local", "detail": "本地或局域网地址，未验证可达性，也未测量传输路径", "rtt_ms": None}
    binary = shutil.which("tailscale")
    result = parse_pings("")
    if not binary:
        return {**result, "detail": "找不到 Tailscale 命令；请确认两端已加入同一私网"}
    try:
        child = subprocess.run([binary, "ping", "--c", "5", "--until-direct=false", "--timeout", "2s", address],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=18)
    except subprocess.TimeoutExpired as exc:
        output = exc.output or b""
        result = parse_pings(output.decode(errors="replace") if isinstance(output, bytes) else output)
        return {**result, "detail": result["detail"] + "（采样超时）"}
    except OSError:
        return {**result, "detail": "Tailscale 诊断未完成；检查对端是否在线"}
    result = parse_pings(child.stdout)
    if ip is not None and result["route"] in ("direct", "relay", "peer-relay"):
        try:
            with socket.create_connection((str(ip), 47989), timeout=2.5):
                result["service_tcp"] = "reachable"
        except ConnectionRefusedError:
            result["service_tcp"] = "refused"
        except OSError:
            result["service_tcp"] = "unreachable"
    return result
