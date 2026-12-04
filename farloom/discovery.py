"""Native DNS-SD discovery; discovered peers still require certificate pairing."""

import ipaddress
import re
import socket
import subprocess

from . import core


def nearby():
    result = subprocess.run(["avahi-browse", "-rtplk", "_nvstream._tcp"],
                            capture_output=True, text=True, timeout=8)
    if result.returncode:
        raise ValueError("暂时无法发现设备，请确认两端已打开远岚并连接到同一网络")
    found = {}
    for line in result.stdout.splitlines():
        fields = line.split(";")
        if len(fields) < 9 or fields[0] != "=" or fields[2] != "IPv4" or fields[8] != "47989":
            continue
        try:
            address = core.normalize_address(fields[7])
            ipaddress.IPv4Address(address)
        except ValueError:
            continue
        try:
            name = re.sub(rb"\\([0-9]{3})", lambda match: bytes([int(match[1])]),
                          fields[3].encode("utf-8")).decode("utf-8")
        except (ValueError, UnicodeError):
            continue
        if not name or len(name.encode("utf-8")) > 128 or any(ord(c) < 32 for c in name):
            continue
        found[address] = core.Device(name, address)
    return sorted(found.values(), key=lambda device: (device.name.casefold(), device.address))


class Advertisement:
    def __init__(self, interface):
        import gi
        gi.require_version("Gio", "2.0")
        from gi.repository import Gio, GLib
        self.GLib = GLib
        self.connection = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
        reply = self.connection.call_sync("org.freedesktop.Avahi", "/", "org.freedesktop.Avahi.Server",
                                          "EntryGroupNew", None, GLib.VariantType("(o)"), 0, 4000, None)
        self.path = reply.unpack()[0]
        try:
            self.call("AddService", GLib.Variant("(iiussssqaay)", (
                interface, 0, 0, "远岚 · " + socket.gethostname()[:48],
                "_nvstream._tcp", "", "", 47989, [])))
            self.call("Commit", None)
        except Exception:
            self.close()
            raise

    def call(self, method, params):
        return self.connection.call_sync("org.freedesktop.Avahi", self.path, "org.freedesktop.Avahi.EntryGroup",
                                          method, params, None, 0, 4000, None)

    def close(self):
        if self.path:
            try:
                self.call("Free", None)
            finally:
                self.path = None
