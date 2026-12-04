"""Locate the product's private native runtime; media never enters Python."""

import json
import os
from pathlib import Path


def root():
    # The build override is for an extracted package or a development run only.
    value = os.environ.get("FARLOOM_RUNTIME")
    return Path(value) if value else Path("/opt/farloom")


def available():
    directory = root()
    return all((directory / name).is_file() for name in
               ("manifest.json", "bin/sunshine", "bin/moonlight", "bin/client"))


def binary(name):
    if name not in ("sunshine", "moonlight", "client"):
        raise ValueError("Unknown native component")
    directory = root()
    path = directory / "bin" / name
    if not available() or not os.access(path, os.X_OK):
        raise ValueError("运行组件不完整，请重新安装远岚完整安装包")
    record = json.loads((directory / "manifest.json").read_text())
    if record.get("format") != 1 or record.get("architecture") != "amd64":
        raise ValueError("运行组件版本不兼容，请重新安装远岚完整安装包")
    return str(path)


def environment():
    env = dict(os.environ)
    directory = root()
    env["LD_LIBRARY_PATH"] = str(directory / "lib")
    env["QT_PLUGIN_PATH"] = str(directory / "plugins")
    return env
