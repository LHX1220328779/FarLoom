"""Evaluate explicit, time-indexed observations; never treat a request as a measurement."""

import csv
import math
from pathlib import Path

from .core import PROFILES


FIELDS = ("elapsed_s", "render_fps", "network_drop_pct", "route")


def evaluate(path: Path, client: str, profile: str | None = None, *, target_fps: int | None = None) -> dict:
    if client not in ("android", "ubuntu") or (profile is not None and profile not in PROFILES):
        raise ValueError("未知客户端或档位")
    if (profile is None) == (target_fps is None):
        raise ValueError("必须在档位和目标帧率中选择一项")
    requested_fps = PROFILES[profile].fps if profile is not None else target_fps
    if type(requested_fps) is not int or not 1 <= requested_fps <= 480:
        raise ValueError("目标帧率须为 1–480 的整数")
    with Path(path).open(encoding="utf-8-sig", newline="") as file:
        reader = csv.DictReader(file)
        if reader.fieldnames != list(FIELDS):
            raise ValueError("CSV 表头必须为 " + ",".join(FIELDS))
        rows = []
        for number, row in enumerate(reader, 2):
            try:
                if len(rows) >= 10000 or None in row:
                    raise ValueError
                t, fps, drop = [float(row[k]) for k in FIELDS[:3]]
                route = row["route"]
                if (not all(map(math.isfinite, (t, fps, drop))) or t < 0 or not 0 <= fps <= 480
                        or not 0 <= drop <= 100 or route not in ("direct", "relay", "peer-relay", "unknown")
                        or (rows and rows[-1][0] >= t)):
                    raise ValueError
            except (TypeError, ValueError) as e:
                raise ValueError(f"CSV 第 {number} 行无效：请检查时间顺序、单位、测量值和路径") from e
            rows.append((t, fps, drop, route))
    if len(rows) < 2:
        raise ValueError("至少需要两个不同时间点的实测值")
    duration = rows[-1][0] - rows[0][0]
    gaps = [b[0] - a[0] for a, b in zip(rows, rows[1:])]
    def percentile(col, fraction):
        return sorted(r[col] for r in rows)[math.ceil(len(rows) * fraction) - 1]
    fps_p05, loss_p95 = percentile(1, .05), percentile(2, .95)
    gates = {"at_least_5_min": duration >= 300, "at_least_31_samples": len(rows) >= 31,
             "comparable_sampling": min(gaps) >= 5 and max(gaps) <= 15,
             "all_samples_direct": all(r[3] == "direct" for r in rows),
             "render_p05_at_least_95pct_target": fps_p05 >= .95 * requested_fps,
             "network_drop_p95_at_most_1pct": loss_p95 <= 1}
    return {"scope": "operator-provided observations; direct-WAN video only, not product acceptance",
            "client": client, "profile": profile, "requested_fps": requested_fps,
            "duration_s": duration, "samples": len(rows), "render_fps_p05": fps_p05, "network_drop_pct_p95": loss_p95,
            "routes_observed": sorted({r[3] for r in rows}), "checks": gates, "pass": all(gates.values())}
