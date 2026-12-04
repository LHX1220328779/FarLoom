"""User-owned Sunshine profile, native pairing, and fail-closed tailnet binding."""

import base64
from dataclasses import dataclass
import getpass
import hashlib
from http.client import HTTPSConnection
import ipaddress
import json
import os
import re
import shutil
import ssl
import subprocess
import tempfile
from pathlib import Path

from .core import TAILNET, config_dir


HOST_VERSION = "2026.914.233613"
HOST_DEB_VERSION = HOST_VERSION + "-1+ubuntu22.04"
HOST_RELEASE = "https://github.com/SunshineStream/Sunshine/releases/tag/v" + HOST_VERSION
OUTPUT_ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.:-]{0,79}\Z", re.ASCII)
ENCODERS = {"auto": "自动检测", "nvenc": "NVIDIA NVENC", "vaapi": "Intel / AMD VA-API", "software": "软件编码（CPU）"}


def profile_root():
    return config_dir() / "host"


@dataclass(frozen=True)
class DisplayOutput:
    output: str
    primary: bool
    active_pixels: tuple[int, int]
    preferred_pixels: tuple[int, int] | None


def _parse_outputs(report: str) -> list[DisplayOutput]:
    header = re.compile(r"^(\S+) connected (primary )?([1-9][0-9]{0,4})x([1-9][0-9]{0,4})"
                        r"(?:\+-?|-)[0-9]+(?:\+-?|-)[0-9]+(?=\s|$)")
    size = re.compile(r"([1-9][0-9]{0,4})x([1-9][0-9]{0,4})i?")
    preferred_rate = re.compile(r"(?:[0-9]+(?:\.[0-9]+)?i?)?\*?\+")
    blocks = []
    preferred = None
    for line in report.splitlines():
        if not line.startswith((" ", "\t")):
            preferred = None
            match = header.match(line)
            if match and OUTPUT_ID.fullmatch(match[1]) and not match[1].isdigit():
                preferred = set()
                blocks.append((match[1], bool(match[2]), (int(match[3]), int(match[4])), preferred))
        elif preferred is not None:
            columns = line.split()
            if columns and any(preferred_rate.fullmatch(rate) for rate in columns[1:]):
                mode = size.fullmatch(columns[0])
                preferred.add((int(mode[1]), int(mode[2])) if mode else None)
    return [DisplayOutput(name, primary, active, next(iter(modes)) if len(modes) == 1 else None)
            for name, primary, active, modes in blocks]


def displays(*, details=False):
    if os.environ.get("XDG_SESSION_TYPE", "x11") != "x11":
        return []
    try:
        result = subprocess.run(["xrandr", "--query"], capture_output=True, text=True, errors="replace", timeout=4)
    except (OSError, subprocess.TimeoutExpired):
        return []
    outputs = _parse_outputs(result.stdout) if result.returncode == 0 else []
    return outputs if details else [(output.output, output.primary) for output in outputs]


def choose_output(monitors):
    primary = [name for name, marked in monitors if marked]
    if len(primary) == 1:
        return primary[0]
    if len(monitors) == 1:
        return monitors[0][0]
    raise ValueError("无法唯一确定采集屏幕。请在登录的 X11 会话中运行 xrandr，再用 host init --output 接口名")


def render_config(output: str, encoder: str) -> str:
    if not isinstance(output, str) or not OUTPUT_ID.fullmatch(output) or output.isdigit():
        raise ValueError("屏幕参数必须是稳定的显示接口名，不使用可变编号")
    if encoder not in ENCODERS:
        raise ValueError("未知编码器")
    lines = ["# Managed starting point. Bind overrides are also enforced at startup.", "sunshine_name = FarLoom",
             "capture = x11", f"output_name = {output}", "bind_address = 127.0.0.1", "address_family = ipv4",
             "upnp = disabled", "origin_web_ui_allowed = pc", "wan_encryption_mode = 2", "lan_encryption_mode = 2",
             "system_tray = disabled", "port = 47989"]
    if encoder != "auto":
        lines.append(f"encoder = {encoder}")
    return "\n".join(lines) + "\n"


def init(output=None, encoder="auto", root=None):
    root = Path(root) if root is not None else profile_root()
    content = render_config(output or choose_output(displays()), encoder)
    root.mkdir(mode=0o700, exist_ok=True, parents=True)
    # The upstream uses CONFIGURATION_DIRECTORY/sunshine for all relative state.
    dest = root / "sunshine"
    if dest.exists() or dest.is_symlink():
        raise ValueError(f"已有配置，未覆盖：{dest}")
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        new = Path(tmp) / "new"
        new.mkdir(mode=0o700)
        for name, body in (("sunshine.conf", content), ("apps.json", json.dumps({"env": {}, "apps": [{"name": "Desktop"}]}) + "\n")):
            with open(new / name, "x", encoding="utf-8", opener=lambda p, f: os.open(p, f, 0o600)) as file:
                file.write(body)
        new.rename(dest)
    return dest


def tail_address() -> str:
    try:
        child = subprocess.run(["tailscale", "status", "--json"], capture_output=True, timeout=5, check=True)
        data = json.loads(child.stdout)
        if data["BackendState"] == "Running":
            for text in data["Self"]["TailscaleIPs"]:
                ip = ipaddress.ip_address(text)
                if ip.version == 4 and ip in TAILNET:
                    return str(ip)
    except (KeyError, TypeError, ValueError, OSError, subprocess.SubprocessError):
        pass
    raise ValueError("本机没有已连接的 Tailscale IPv4；不会回退到公网或所有网卡")


def host_binary() -> str:
    # Older releases silently ignore unknown configuration keys, including bind_address.
    path = "/usr/bin/sunshine"
    try:
        result = subprocess.run(["dpkg-query", "-W", "-f=${Status}\t${Version}", "sunshine"],
                                capture_output=True, text=True, timeout=4, check=True)
        if result.stdout.strip() == "install ok installed\t" + HOST_DEB_VERSION and os.access(path, os.X_OK):
            return path
    except (OSError, subprocess.SubprocessError):
        pass
    raise ValueError(f"需要经过绑定检查的 Ubuntu 22.04 Sunshine 软件包 {HOST_DEB_VERSION}：{HOST_RELEASE}")


def admin_ready(root: Path) -> bool:
    try:
        data = json.loads((root / "sunshine/sunshine_state.json").read_text(encoding="utf-8"))
        return all(isinstance(data.get(key), str) and data[key] for key in ("username", "salt", "password"))
    except (AttributeError, OSError, ValueError):
        return False


def _configured_output(conf):
    outputs = re.findall(r"^[ \t]*output_name[ \t]*=([^\r\n]*)", conf.read_text(encoding="utf-8"), re.M)
    if len(outputs) == 1:
        name = outputs[0].strip()
        if OUTPUT_ID.fullmatch(name) and not name.isdigit():
            return name
    return None


def invocation(*, setup: bool, root: Path):
    conf = root / "sunshine/sunshine.conf"
    if not conf.is_file():
        raise ValueError("尚未初始化：先运行 farloom host init")
    binary = host_binary()
    if not setup and not admin_ready(root):
        raise ValueError("请先运行 farloom host setup，在主机本机设置管理密码。设置完成前不开放私网服务")
    selected = _configured_output(conf)
    if not selected or sum(name == selected for name, _ in displays()) != 1:
        raise ValueError("配置的采集屏幕未连接或不唯一；请用 host outputs 核对 output_name。未启动整桌面采集")
    address = "127.0.0.1" if setup else tail_address()
    opts = [f"bind_address={address}", "capture=x11", f"output_name={selected}", "address_family=ipv4", "origin_web_ui_allowed=pc", "upnp=disabled",
            "lan_encryption_mode=2", "wan_encryption_mode=2", "port=47989", "file_apps=apps.json",
            "file_state=sunshine_state.json", "credentials_file=sunshine_state.json", "cert=credentials/cacert.pem"]
    # Avahi uses the system bus to advertise over other interfaces. Explicit address entry needs no mDNS publication.
    env = {**os.environ, "CONFIGURATION_DIRECTORY": str(root), "SUNSHINE_MIGRATE_CONFIG": "0",
           "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=/dev/null"}
    return [binary, str(conf), *opts], env, address


def check_desktop():
    if os.geteuid() == 0:
        raise ValueError("请用登录图形桌面的普通用户启动，不要以 root 身份采集")
    if not os.environ.get("DISPLAY") or os.environ.get("XDG_SESSION_TYPE", "x11") != "x11":
        raise ValueError("此主机配置需要登录的 X11 桌面和 DISPLAY")


def start(*, setup=False):
    check_desktop()
    argv, env, addr = invocation(setup=setup, root=profile_root())
    print("本机初始化：https://127.0.0.1:47990 ；完成后停止此进程，再执行 farloom host run。" if setup else
          f"被控地址：{addr}；请在本机的另一个终端运行 farloom host approve 批准首次配对。", flush=True)
    os.umask(0o077)
    # The vendor package grants optional KMS capabilities. Our X11 path does not need them.
    os.execve("/usr/bin/setpriv", ["setpriv", "--no-new-privs", "--", *argv], env)


class Admin:
    """Pin the local certificate and use loopback source to reach our own tailnet IP."""

    def __init__(self, address, certificate, username, password, *, local=False):
        ip = ipaddress.IPv4Address(address)
        private = tuple(map(ipaddress.IPv4Network, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))
        if ip not in TAILNET and not (local and (ip.is_loopback or any(ip in net for net in private))):
            raise ValueError("管理连接只能指向本机的 Tailscale 地址")
        self.address = address
        cert = certificate.read_text(encoding="ascii")
        self.digest = hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert)).digest()
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        self.context.check_hostname = False  # IP does not occur in the upstream self-signed certificate
        self.context.load_verify_locations(cadata=cert)
        self.auth = "Basic " + base64.b64encode(f"{username}:{password}".encode()).decode("ascii")

    def request(self, method, path, body=None, token=None, *, authenticate=True):
        conn = HTTPSConnection(self.address, 47990, context=self.context, timeout=5,
                               source_address=("127.0.0.1", 0))
        try:
            conn.connect()
            if hashlib.sha256(conn.sock.getpeercert(binary_form=True)).digest() != self.digest:
                raise ValueError("主机证书与本地身份不符，未发送管理凭据")
            headers = {"Content-Type": "application/json"}
            if authenticate:
                headers["Authorization"] = self.auth
            if token:
                headers["X-CSRF-Token"] = token
            conn.request(method, path, None if body is None else json.dumps(body).encode(), headers)
            if method == "POST" and path == "/api/pin":
                conn.sock.settimeout(20)
            response = conn.getresponse()
            if response.status != 200:
                raise ValueError(f"Sunshine 管理接口返回 HTTP {response.status}，请检查本机管理凭据和运行模式")
            raw = response.read(64 * 1024 + 1)
            if len(raw) > 64 * 1024:
                raise ValueError("管理接口响应超限")
            return json.loads(raw)
        finally:
            conn.close()


def pending(admin):
    rows = admin.request("GET", "/api/pin").get("pairings", [])
    return [row for row in rows if isinstance(row, dict) and isinstance(row.get("id"), str)
            and re.fullmatch(r"[a-fA-F0-9]{32}", row["id"]) and isinstance(row.get("name"), str)
            and 1 <= len(row["name"].encode("utf-8")) <= 128]


def submit_pin(admin, row, pin):
    if not re.fullmatch(r"[0-9]{4}", pin):
        raise ValueError("PIN 必须是四位数字")
    token = admin.request("GET", "/api/csrf-token")["csrf_token"]
    if admin.request("POST", "/api/pin", {"pairing_id": row["id"], "name": row["name"], "pin": pin}, token).get("status") is not True:
        raise ValueError("主机未接受此请求，可能已过期；请重新配对")


def approve():
    root = profile_root()
    address = tail_address()
    user = input("主机本地 Sunshine 管理用户名：").strip()
    admin = Admin(address, root / "sunshine/credentials/cacert.pem", user, getpass.getpass("管理密码："))
    rows = pending(admin)
    if not rows:
        print("没有待批准的设备。请先在客户端选择配对。")
        return
    for i, row in enumerate(rows, 1):
        # Remote-controlled labels must not emit terminal escape sequences or bidi controls.
        print(f"{i}. {ascii(row['name'])}  {ascii(str(row.get('address', '')))}")
    selection = input("核对设备和地址后输入编号（回车取消）：").strip()
    if not selection:
        return
    if not selection.isascii() or not selection.isdigit() or not 1 <= int(selection) <= len(rows):
        raise ValueError("无效的设备编号")
    row = rows[int(selection) - 1]
    pin = getpass.getpass("该客户端显示的四位 PIN：")
    submit_pin(admin, row, pin)
    print("PIN 已提交给指定请求，最终配对结果请以客户端为准。")


def doctor():
    try:
        host_binary()
        host = "ready"
    except ValueError:
        host = "missing-or-unsupported"
    try:
        tail_address()
        vpn = "running"
    except ValueError:
        vpn = "not-ready"
    outputs = displays(details=True)
    conf = profile_root() / "sunshine/sunshine.conf"
    try:
        configured = _configured_output(conf)
    except (OSError, UnicodeError):
        configured = None
    matching = [output for output in outputs if output.output == configured]
    capture = matching[0] if len(matching) == 1 else None
    return {"sunshine": host, "required_sunshine": HOST_DEB_VERSION, "tailscale": vpn,
            "moonlight_binary": bool(shutil.which("moonlight")), "flatpak_binary": bool(shutil.which("flatpak")),
            "display_session": os.environ.get("XDG_SESSION_TYPE", "unknown"), "displays": [output.output for output in outputs],
            "configured_output": configured, "capture_active_pixels": capture.active_pixels if capture else None,
            "capture_preferred_pixels": capture.preferred_pixels if capture else None,
            "uinput_writable": os.access("/dev/uinput", os.W_OK), "config_initialized": conf.is_file()}
