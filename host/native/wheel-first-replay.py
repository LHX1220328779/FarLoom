#!/usr/bin/env python3
"""Replay G evidence and GTK 3.24.33's XI2 scroll code without a display."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess


GTK_SOURCE = {
    "gdkdevice-xi2.c": "79fdc4d67e8728738c0db6b3710e9dc1c85f21c6b385a5ab4965bdcd68014185",
    "gdkdevicemanager-xi2.c": "a6086f5feac3a0cbd2bb231c74bcaa27a7e240407094fd0c644f45ee3db30322",
    "gtkscrolledwindow.c": "f666ee2fcb64db08861d538267c9bc5e45ed1bf975bcc96bd05198c617dd7ecc",
}


def checked_source(directory, name):
    data = (directory / name).read_bytes()
    if hashlib.sha256(data).hexdigest() != GTK_SOURCE[name]:
        raise SystemExit(f"Unexpected upstream content: {name}")
    return data.decode().splitlines(keepends=True)


def summarize(evidence):
    runs = {}
    for name in ("base1", "native1", "wheel-fix2"):
        data = (evidence / name / "events.jsonl").read_bytes()
        rows = []
        for event in map(json.loads, data.splitlines()):
            if event["action"] != "motion" or event.get("kind") != "wheel":
                continue
            before, after = event["before"], event["after"]
            height = before["geometry"][3]
            pixels = after["scroll"][0] - before["scroll"][0]
            unit = min(height ** (2 / 3), height / 2)
            during = event["xi"]["during"]
            if name == "wheel-fix2":
                count = sum(a[:2] == ["down", 5] for a in event["actions"])
                if not count or during != [[22, 1, 1, 0]] * count:
                    raise SystemExit(f"Unexpected G4 XI2 sequence: {during}")
            rows.append(dict(label=event["label"], prior=event["xi"]["prior"],
                             during=during, pixels=pixels, body_height=height,
                             units_if_page_size_equals_height=pixels / unit))
        runs[name] = dict(sha256=hashlib.sha256(data).hexdigest(), rows=rows)
    expected = [[0, 1, 0], [0, 1, 0], [0, 1, 1, 1, 1, 1, 3]]
    for run, values in zip(runs.values(), expected):
        got = [r["units_if_page_size_equals_height"] for r in run["rows"]]
        if len(got) != len(values) or any(not math.isclose(a, b, abs_tol=1e-9) for a, b in zip(got, values)):
            raise SystemExit(f"Unexpected historical displacements: {got}")
    return runs


def replay(gtk, work):
    device = checked_source(gtk, "gdkdevice-xi2.c")
    manager = checked_source(gtk, "gdkdevicemanager-xi2.c")
    scroller = checked_source(gtk, "gtkscrolledwindow.c")
    # Extract unmodified blocks only after verifying the pinned files above.
    upstream = "".join(device[36:46] + device[855:933] + manager[1455:1495])
    formula = "".join(scroller[1311:1313])
    src = work / "replay-gtk-xi2.c"
    src.write_text("".join(device[:17] + scroller[:24]) + r'''
#include <glib.h>
#include <X11/extensions/XInput2.h>
#include <math.h>
#include <stdio.h>
typedef enum { GDK_SCROLL_UP, GDK_SCROLL_DOWN, GDK_SCROLL_LEFT, GDK_SCROLL_RIGHT } GdkScrollDirection;
typedef struct { GArray *scroll_valuators; guint n_axes; } GdkX11DeviceXI2;
#define GDK_IS_X11_DEVICE_XI2(device) ((device) != NULL)
#define GDK_DEVICE(device) (device)
#define gdk_device_get_n_axes(device) ((device)->n_axes)
''' + upstream + r'''
static double feed(GdkX11DeviceXI2 *device, int mask, double sample)
{
    unsigned char bits = mask;
    XIValuatorState axes = {1, &bits, &sample};
    double dx, dy;
    gboolean recognized = scroll_valuators_changed(device, &axes, &dx, &dy);
    g_assert_cmpint(recognized, ==, !!(mask & (1 << 3)));
    g_assert_cmpfloat(dx, ==, 0);
    return dy;
}
int main(void)
{
    GdkX11DeviceXI2 device = {g_array_new(FALSE, FALSE, sizeof(ScrollValuator)), 4};
    double page_size = 672, pow_unit, scroll_unit;
''' + formula + r'''
    _gdk_x11_device_xi2_add_scroll_valuator(&device, 3, GDK_SCROLL_DOWN, 120);
    double first = feed(&device, 1 << 3, 120);
    double second = feed(&device, 1 << 3, 240);
    g_assert_cmpfloat(first, ==, 0);
    g_assert_cmpfloat(second, ==, 1);
    g_assert_cmpfloat(feed(&device, 1 << 0, 437), ==, 0);
    double after_xy = feed(&device, 1 << 3, 360);
    g_assert_cmpfloat(after_xy, ==, 1);
    _gdk_device_xi2_reset_scroll_valuators(&device);
    double after_reset = feed(&device, 1 << 3, 480);
    g_assert_cmpfloat(after_reset, ==, 0);
    double next = feed(&device, 1 << 3, 600);
    g_assert_cmpfloat(next, ==, 1);
    printf("{\"synthetic_axis_deltas\":[%.0f,%.0f,%.0f,%.0f,%.0f],"
           "\"scroll_unit_at_page_size_672\":%.15g}\n", first, second, after_xy, after_reset, next, scroll_unit);
    g_array_free(device.scroll_valuators, TRUE);
}
''')
    env = dict(os.environ, TMPDIR=str(work.resolve()), LC_ALL="C")
    for key in ("DISPLAY", "WAYLAND_DISPLAY"):
        env.pop(key, None)
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True, env=env).split()
    binary = work / "replay-gtk-xi2"
    subprocess.run(["gcc", "-O1", "-Wall", "-Werror", str(src), *flags, "-lm", "-o", str(binary)],
                   check=True, env=env)
    return json.loads(subprocess.check_output([binary.resolve()], text=True, env=env))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gtk", type=Path, required=True, help="local upstream source files, see report")
    parser.add_argument("--work", type=Path, required=True, help="empty private build directory")
    parser.add_argument("--evidence", type=Path, required=True, help="physical-20261215-g evidence directory")
    args = parser.parse_args()
    if not args.work.is_dir() or any(args.work.iterdir()):
        parser.error("--work must be an existing empty directory")
    os.umask(0o077)
    print(json.dumps(dict(recorded=summarize(args.evidence), upstream_replay=replay(args.gtk, args.work)), indent=2))
