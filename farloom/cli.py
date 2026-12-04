import argparse
import json
import os
import re
import sys
from dataclasses import asdict, replace
from pathlib import Path

from . import __version__, core, host, qualify
from .settings import AUDIO_CONFIGS, CODECS, DECODERS, DISPLAY_MODES, SYSTEM_KEYS, RESOLUTIONS, FPS_PRESETS, BITRATE_PRESETS


def dump(obj):
    print(json.dumps(obj, ensure_ascii=False, indent=2, allow_nan=False))


def parser():
    p = argparse.ArgumentParser(prog="farloom", description="远岚远程桌面 · Android / Ubuntu → Ubuntu")
    p.add_argument("--version", action="version", version=f"远岚 {__version__}")
    sub = p.add_subparsers(dest="verb")
    sub.add_parser("gui", help="打开设备控制台")
    sub.add_parser("doctor", help="只读检查本机环境；不探测其他设备")
    sub.add_parser("profiles", help="显示四档画质及独立的帧率、码率选项")
    sub.add_parser("devices", help="列出已登记的设备")
    add = sub.add_parser("add", help="登记主机，不进行网络连接")
    add.add_argument("address")
    add.add_argument("--name", required=True)
    add.add_argument("--profile", choices=core.PROFILES, default=core.DEFAULT_PROFILE)
    for verb, text in (("remove", "从本地列表移除，不撤销主机证书"), ("pair", "原生 PIN 配对"),
                       ("stream", "连接 Desktop"), ("list", "查询主机应用"), ("route", "诊断所选设备的私网路径")):
        cmd = sub.add_parser(verb, help=text)
        cmd.add_argument("address")
        if verb == "list":
            cmd.add_argument("--catalog", action="store_true", help="读取带应用 ID 和状态的实际原生目录，输出 JSON")
        if verb == "stream":
            cmd.add_argument("--stats", action=argparse.BooleanOptionalAction, default=None, help="在 Moonlight 中显示实际串流统计")
            cmd.add_argument("--profile", choices=core.PROFILES, help="仅覆盖本次会话")
            cmd.add_argument("--resume", action="store_true", help="仅继续选中的现有会话（需要原生桥，不启动或结束应用）")
            selection = cmd.add_mutually_exclusive_group()
            selection.add_argument("--app", help="连接当前目录中唯一的应用名称；默认解析 Desktop 或桌面")
            selection.add_argument("--app-id", type=int, help="先核验实际目录中的应用 ID，再由原生客户端启动")
    settings = sub.add_parser("settings", help="查看或保存所选设备下次连接的原生参数")
    settings.add_argument("address")
    settings.add_argument("--reset", action="store_true", help="恢复该设备当前的预设档位")
    settings.add_argument("--resolution", help="视频宽度x高度，例如 2560x1440")
    settings.add_argument("--fps", type=int)
    settings.add_argument("--bitrate-kbps", type=int, help="目标视频码率，单位 Kbps")
    settings.add_argument("--codec", choices=CODECS)
    settings.add_argument("--decoder", choices=DECODERS)
    settings.add_argument("--display-mode", choices=DISPLAY_MODES)
    settings.add_argument("--audio-config", choices=AUDIO_CONFIGS)
    settings.add_argument("--system-keys", choices=SYSTEM_KEYS)
    for option in ("frame-pacing", "vsync", "audio-on-host", "stats"):
        settings.add_argument("--" + option, action=argparse.BooleanOptionalAction, default=None)
    hs = sub.add_parser("host", help="配置被控端与本机授权").add_subparsers(dest="op", required=True)
    init = hs.add_parser("init", help="创建独立主机配置，不覆盖现有文件")
    init.add_argument("--output", help="例如 eDP-1，默认选择 X11 主屏")
    init.add_argument("--encoder", choices=host.ENCODERS, default="auto")
    hs.add_parser("setup", help="仅在回环地址启动，设置本机管理账号或撤销设备")
    hs.add_parser("run", help="前台运行，仅绑定本机 Tailscale IPv4")
    hs.add_parser("approve", help="仅在被控主机本机批准一个待配对的客户端")
    hs.add_parser("outputs", help="列出活动 X11 显示接口、当前像素尺寸和已报告的首选模式")
    q = sub.add_parser("qualify", help="从真实观察值评估一轮 WAN 视频性能，不生成模拟数据")
    q.add_argument("csv", type=Path)
    q.add_argument("--client", choices=("android", "ubuntu"), required=True)
    target = q.add_mutually_exclusive_group(required=True)
    target.add_argument("--profile", choices=core.PROFILES, help="按电脑预设的请求帧率评估")
    target.add_argument("--target-fps", type=int, help="按本次实际请求的帧率评估（1–480），适用于手机或自定义设置")
    return p


def main(argv=None):
    args = parser().parse_args(argv)
    try:
        if args.verb in (None, "gui"):
            try:
                from .gui import main as gui_main
            except ImportError as e:
                raise ValueError("图形界面需要 Ubuntu 的 python3-gi 和 gir1.2-gtk-3.0") from e
            return gui_main([])
        if args.verb == "doctor":
            dump(host.doctor())
        elif args.verb == "profiles":
            dump({"resolutions": {key: {"label": title, "width": width, "height": height}
                                  for key, (title, width, height) in RESOLUTIONS.items()},
                  "fps": FPS_PRESETS, "bitrate_kbps": BITRATE_PRESETS})
        elif args.verb == "host":
            if args.op == "init":
                print(host.init(args.output, args.encoder))
            elif args.op in ("setup", "run"):
                host.start(setup=args.op == "setup")
            elif args.op == "approve":
                host.approve()
            elif args.op == "outputs":
                dump([asdict(output) for output in host.displays(details=True)])
        elif args.verb == "qualify":
            report = qualify.evaluate(args.csv, args.client, args.profile, target_fps=args.target_fps)
            dump(report)
            return 0 if report["pass"] else 3
        else:
            store = core.DeviceStore()
            if args.verb == "devices":
                dump([d.record() for d in store.all()])
            elif args.verb == "add":
                store.put(core.Device(args.name, args.address, args.profile))
            elif args.verb == "remove":
                store.remove(args.address)
            else:
                addr = core.normalize_address(args.address)
                device = next((d for d in store.all() if d.address == addr), None)
                if device is None:
                    raise ValueError("未登记的设备；请先使用 add 或设备控制台")
                if args.verb == "route":
                    dump(core.diagnose(addr))
                elif args.verb == "settings":
                    changes = {name: getattr(args, name) for name in ("fps", "bitrate_kbps", "codec", "decoder",
                                "display_mode", "audio_config", "system_keys", "frame_pacing", "vsync", "audio_on_host", "stats")
                               if getattr(args, name) is not None}
                    if args.resolution is not None:
                        match = re.fullmatch(r"(\d+)x(\d+)", args.resolution)
                        if match is None:
                            raise ValueError("分辨率格式应为宽度x高度，例如 2560x1440")
                        changes.update(width=int(match[1]), height=int(match[2]))
                    if args.reset and changes:
                        raise ValueError("恢复预设不能同时修改连接参数")
                    if args.reset:
                        device = replace(device, settings=None)
                        store.put(device, previous=addr)
                    elif changes:
                        settings = replace(core.connection_settings(device), **changes)
                        device = replace(device, settings=settings)
                        caps = core.native_capabilities()
                        core.command("stream", device, native=["moonlight"], capabilities=caps)
                        store.put(device, previous=addr)
                    dump({"source": "custom" if device.settings is not None else "profile",
                          "profile": device.profile, "settings": core.connection_settings(device).record()})
                elif args.verb == "list" and args.catalog:
                    dump([asdict(app) for app in core.load_catalog(device)])
                else:
                    if getattr(args, "profile", None):
                        device = core.Device(device.name, device.address, args.profile)
                    if args.verb == "stream":
                        command = core.prepare_stream(device, app=args.app_id if args.app_id is not None else args.app,
                                                      overlay=args.stats, resume=args.resume).argv
                    else:
                        command = core.command(args.verb, device)
                    os.execvp(command[0], command)
        return 0
    except (OSError, ValueError, KeyError, EOFError) as e:
        print(f"远岚：{e}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        return 130
