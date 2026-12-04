"""Own the bundled host, its private local identity, and pairing lifecycle."""

import fcntl
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import socket
import subprocess
import tempfile
import threading
import time

from . import host, runtime


PRIVATE_NETWORKS = tuple(map(ipaddress.IPv4Network, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))


def local_interface():
    """Choose an up physical private interface; never infer WAN reachability."""
    result = subprocess.run(["ip", "-j", "-4", "address", "show", "up"], check=True,
                            capture_output=True, text=True, timeout=4)
    candidates = []
    for interface in json.loads(result.stdout):
        name = interface.get("ifname", "")
        if name == "lo" or name.startswith(("tailscale", "docker", "veth", "br-", "virbr", "tun", "tap")):
            continue
        for item in interface.get("addr_info", []):
            if item.get("scope") != "global" or item.get("family") != "inet":
                continue
            try:
                address = ipaddress.IPv4Address(item["local"])
            except (KeyError, ValueError):
                continue
            if any(address in network for network in PRIVATE_NETWORKS):
                candidates.append((int(interface["ifindex"]), str(address)))
    if not candidates:
        raise ValueError("尚未连接可用网络，请连接 Wi-Fi 或网线后重试")
    route = subprocess.run(["ip", "-j", "-4", "route", "show", "default"], check=True,
                           capture_output=True, text=True, timeout=4)
    names = {item.get("dev") for item in json.loads(route.stdout)}
    preferred = [candidate for candidate in candidates if any(
        interface.get("ifindex") == candidate[0] and interface.get("ifname") in names
        for interface in json.loads(result.stdout))]
    return (preferred or candidates)[0]


def identity(root):
    """Create before first setup, so an interrupted bootstrap can resume safely."""
    path = root / "local-identity.json"
    if path.is_symlink():
        raise ValueError("本机身份文件异常，未启动远控")
    if not path.exists():
        if host.admin_ready(root):
            raise ValueError("检测到旧版手动配置，未覆盖原有配对身份")
        data = {"version": 1, "username": "farloom-local", "password": secrets.token_urlsafe(48)}
        try:
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
        except FileExistsError:
            pass
        else:
            with os.fdopen(fd, "w") as stream:
                json.dump(data, stream)
                stream.flush()
                os.fsync(stream.fileno())
    stat = path.stat()
    if stat.st_uid != os.getuid() or stat.st_mode & 0o077:
        raise ValueError("本机身份文件权限异常，未启动远控")
    data = json.loads(path.read_text())
    if (data.get("version") != 1 or data.get("username") != "farloom-local" or
            not isinstance(data.get("password"), str) or len(data["password"]) < 48):
        raise ValueError("本机身份文件损坏，未重置原有配对")
    return data


class ManagedHost:
    """One visible application owns one native server; closing it releases ownership."""

    def __init__(self, root=None, interface=None):
        self.root = Path(root) if root is not None else host.profile_root()
        self.interface = interface
        self.proc = None
        self.admin = None
        self.address = None
        self.ifindex = None
        self.publication = None
        self.network = None
        self.cancelled = threading.Event()
        self.lock = None
        self._operation = threading.RLock()
        self._identity = None

    def _start_process(self, address):
        binary = runtime.binary("sunshine")
        with socket.socket() as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                probe.bind((address, 47990))
            except OSError:
                raise ValueError("已有远控服务占用本机端口，未修改或停止该服务") from None
        conf = self.root / "sunshine/sunshine.conf"
        argv = [binary, str(conf), f"bind_address={address}", "address_family=ipv4",
                "origin_web_ui_allowed=pc", "upnp=disabled", "capture=x11", "system_tray=disabled",
                "lan_encryption_mode=2", "wan_encryption_mode=2", "port=47989",
                "file_apps=apps.json", "file_state=sunshine_state.json",
                "credentials_file=sunshine_state.json", "cert=credentials/cacert.pem",
                "sunshine_name=" + socket.gethostname()[:64]]
        env = runtime.environment()
        env.update(CONFIGURATION_DIRECTORY=str(self.root), SUNSHINE_MIGRATE_CONFIG="0",
                   DBUS_SYSTEM_BUS_ADDRESS="unix:path=/dev/null")
        log_fd = os.open(self.root / "startup.log", os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600)
        with os.fdopen(log_fd, "wb") as log:
            self.proc = subprocess.Popen(["/usr/bin/setpriv", "--no-new-privs", "--", *argv],
                                         env=env, umask=0o077, stdin=subprocess.DEVNULL,
                                         stdout=log, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 25
        certificate = self.root / "sunshine/credentials/cacert.pem"
        while time.monotonic() < deadline:
            if self.cancelled.is_set():
                raise ValueError("已取消准备")
            if self.proc.poll() is not None:
                raise ValueError("远控组件未能启动，请查看本机诊断")
            if certificate.is_file():
                admin = None
                try:
                    admin = host.Admin(address, certificate, self._identity["username"],
                                       self._identity["password"], local=True)
                    # Only our pinned HTTPS endpoint can make this state ready.
                    admin.request("GET", "/api/pin")
                    return admin
                except (OSError, ValueError):
                    if admin is not None and not host.admin_ready(self.root):
                        try:
                            admin.request("POST", "/api/password", {
                                "currentUsername": "", "currentPassword": "",
                                "newUsername": self._identity["username"],
                                "newPassword": self._identity["password"],
                                "confirmNewPassword": self._identity["password"],
                            }, authenticate=False)
                        except (OSError, ValueError):
                            pass
            self.cancelled.wait(.15)
        raise ValueError("远控组件准备超时，请重试")

    def _stop_process(self):
        if self.proc is not None:
            if self.proc.poll() is None:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    self.proc.wait(timeout=3)
            self.proc = None
        self.admin = None

    def preferred_network(self):
        try:
            value = (self.root / "access-network").read_text().strip()
        except FileNotFoundError:
            return "lan"
        if value not in ("lan", "tailnet"):
            raise ValueError("已保存的接入网络无效，请重新选择")
        return value

    def _save_network(self, value):
        with tempfile.NamedTemporaryFile(mode="w", dir=self.root, delete=False) as output:
            try:
                output.write(value + "\n")
                output.flush()
                os.fsync(output.fileno())
                os.replace(output.name, self.root / "access-network")
            finally:
                Path(output.name).unlink(missing_ok=True)

    def start(self, *, network=None):
        with self._operation:
            explicit = network is not None
            network = network if explicit else self.preferred_network()
            if network not in ("lan", "tailnet"):
                raise ValueError("请选择已知的接入网络")
            if self.proc is not None and self.proc.poll() is None and self.admin is not None:
                if self.network != network:
                    raise ValueError("请先停止服务，再切换接入网络")
                return self.address
            self.network = network
            if self.cancelled.is_set():
                raise ValueError("已取消准备")
            if self.lock is not None:
                self._stop_process()
                os.close(self.lock)
                self.lock = None
            if self.publication is not None:
                self.publication.close()
                self.publication = None
            host.check_desktop()
            runtime.binary("sunshine")
            self.root.mkdir(parents=True, exist_ok=True, mode=0o700)
            self.lock = os.open(self.root / "owner.lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
            try:
                fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError:
                os.close(self.lock)
                self.lock = None
                raise ValueError("远岚已在另一个窗口运行，请使用原窗口") from None
            try:
                if network == "tailnet":
                    self.ifindex, self.address = None, host.tail_address()
                else:
                    self.ifindex, self.address = self.interface or local_interface()
                if not (self.root / "sunshine/sunshine.conf").exists():
                    host.init(encoder="auto", root=self.root)
                selected = host._configured_output(self.root / "sunshine/sunshine.conf")
                if sum(output == selected for output, _ in host.displays()) != 1:
                    raise ValueError("原采集屏幕已断开，未改为采集其他屏幕")
                self._identity = identity(self.root)
                # Bootstrap on loopback before exposing a paired-only media endpoint.
                self._start_process("127.0.0.1")
                self._stop_process()
                if self.cancelled.is_set():
                    raise ValueError("已取消准备")
                self.admin = self._start_process(self.address)
                if network == "lan" and self.interface is None:
                    from .discovery import Advertisement
                    self.publication = Advertisement(self.ifindex)
                if explicit:
                    self._save_network(network)
                return self.address
            except Exception:
                if self.publication is not None:
                    try:
                        self.publication.close()
                    except Exception:
                        pass
                    self.publication = None
                self._stop_process()
                os.close(self.lock)
                self.lock = None
                raise

    def pending(self):
        with self._operation:
            if self.admin is None or self.proc is None or self.proc.poll() is not None:
                raise ValueError("本机尚未准备好，请重试")
            return host.pending(self.admin)

    def approve(self, request_id, pin):
        with self._operation:
            rows = self.pending()
            selected = next((row for row in rows if row["id"] == request_id), None)
            if selected is None:
                raise ValueError("配对请求已过期，请在控制端重新配对")
            host.submit_pin(self.admin, selected, pin)

    def clients(self):
        with self._operation:
            if self.admin is None:
                raise ValueError("本机尚未准备好")
            rows = self.admin.request("GET", "/api/clients/list").get("named_certs", [])
            return [{"uuid": row["uuid"], "name": row.get("name", "已配对设备")}
                    for row in rows if isinstance(row, dict) and
                    re.fullmatch(r"[a-fA-F0-9-]{32,36}", str(row.get("uuid", "")))]

    def revoke(self, uuid):
        with self._operation:
            if not any(client["uuid"] == uuid for client in self.clients()):
                raise ValueError("此设备已不在配对列表中")
            token = self.admin.request("GET", "/api/csrf-token")["csrf_token"]
            self.admin.request("POST", "/api/clients/unpair", {"uuid": uuid}, token)
            if any(client["uuid"] == uuid for client in self.clients()):
                raise ValueError("尚未确认撤销成功，请重试")

    def close(self):
        self.cancelled.set()
        with self._operation:
            if self.publication is not None:
                try:
                    self.publication.close()
                except Exception:
                    pass
                self.publication = None
            self._stop_process()
            if self.lock is not None:
                os.close(self.lock)
                self.lock = None
