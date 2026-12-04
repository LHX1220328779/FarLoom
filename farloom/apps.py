"""Validated native application snapshots and explicit native target selection."""

import csv
import io
import re
import unicodedata
from dataclasses import dataclass


MAX_CATALOG_BYTES = 256 * 1024
MAX_APPS = 2048
CSV_HEADER = ("Name", "ID", "HDR Support", "App Collection Game", "Hidden", "Direct Launch", "Boxart URL")


@dataclass(frozen=True)
class App:
    name: str
    id: int
    hdr: bool = False
    hidden: bool = False
    direct_launch: bool = False

    def __post_init__(self):
        if (not isinstance(self.name, str) or not self.name.strip()
                or len(self.name.encode("utf-8")) > 512
                or any(unicodedata.category(c).startswith("C") for c in self.name)):
            raise ValueError("主机应用名称无效，请检查主机应用配置")
        if type(self.id) is not int or self.id == 0 or not -2_147_483_648 <= self.id <= 2_147_483_647:
            raise ValueError("主机应用 ID 无效，请刷新应用目录")
        if any(type(value) is not bool for value in (self.hdr, self.hidden, self.direct_launch)):
            raise ValueError("主机应用状态无效，请刷新应用目录")

    @property
    def name_key(self):
        # Stock Moonlight Qt resolves names with QString::toLower(), not by ID.
        return self.name.lower()


def parse_catalog(output: str) -> tuple[App, ...]:
    if not isinstance(output, str) or len(output.encode("utf-8")) > MAX_CATALOG_BYTES:
        raise ValueError("主机应用目录超出支持的大小")
    try:
        rows = csv.reader(io.StringIO(output), skipinitialspace=True, strict=True)
        header = next(rows)
        if tuple(cell.strip() for cell in header) != CSV_HEADER:
            raise ValueError("客户端没有返回支持的 CSV 应用目录，请检查 Moonlight Qt 版本")
        result, identifiers = [], set()
        for row in rows:
            if not row:
                continue
            if len(row) != len(CSV_HEADER) or len(result) >= MAX_APPS:
                raise ValueError("主机应用目录格式或条目数量无效")
            name, identifier, hdr, collector, hidden, direct, _boxart = row
            if re.fullmatch(r"-?[0-9]+", identifier) is None:
                raise ValueError("主机应用 ID 无效，请刷新应用目录")
            flags = tuple(value.strip().lower() for value in (hdr, collector, hidden, direct))
            if any(value not in ("true", "false") for value in flags):
                raise ValueError("主机应用状态格式无效，请刷新应用目录")
            app = App(name, int(identifier), flags[0] == "true", flags[2] == "true", flags[3] == "true")
            if app.id in identifiers:
                raise ValueError("主机返回了重复的应用 ID，请检查应用配置")
            identifiers.add(app.id)
            result.append(app)
        return tuple(result)
    except (csv.Error, StopIteration) as exc:
        raise ValueError("无法读取主机应用目录，请刷新并检查客户端版本") from exc


def parse_app_records(records) -> tuple[App, ...]:
    """Accept a complete structured snapshot, never a partially usable catalog."""
    if not isinstance(records, list) or len(records) > MAX_APPS:
        raise ValueError("原生主机应用目录格式或条目数量无效")
    result, identifiers = [], set()
    for record in records:
        if not isinstance(record, dict) or set(record) != {"id", "name", "hdr", "hidden", "direct_launch"}:
            raise ValueError("原生主机应用记录格式无效")
        app = App(**record)
        if app.id in identifiers:
            raise ValueError("主机返回了重复的应用 ID，请检查应用配置")
        identifiers.add(app.id)
        result.append(app)
    return tuple(result)


def name_is_unique(app: App, catalog: tuple[App, ...]) -> bool:
    return sum(item.name_key == app.name_key for item in catalog) == 1


def select_desktop(catalog: tuple[App, ...], *, by_id=False) -> App:
    matches = [app for app in catalog if app.name_key in ("desktop", "桌面")]
    if len(matches) != 1:
        raise ValueError("未找到唯一的 Desktop 或桌面应用，请在应用目录中选择或修改主机应用名称")
    return select_live(matches[0], catalog, by_id=by_id)


def select_name(name: str, catalog: tuple[App, ...], *, by_id=False) -> App:
    matches = [app for app in catalog if app.name_key == name.lower()]
    if len(matches) != 1:
        raise ValueError("未找到唯一的所选应用，请刷新应用目录并核对名称")
    return select_live(matches[0], catalog, by_id=by_id)


def select_id(identifier: int, catalog: tuple[App, ...], *, by_id=False) -> App:
    matches = [app for app in catalog if app.id == identifier]
    if len(matches) != 1:
        raise ValueError("所选应用 ID 不在主机当前目录中，请刷新后重新选择")
    return select_live(matches[0], catalog, by_id=by_id)


def select_live(expected: App, catalog: tuple[App, ...], *, by_id=False) -> App:
    """Verify ID/name together; stock Qt additionally needs one safe name."""
    matches = [app for app in catalog if app.id == expected.id]
    if len(matches) != 1 or (matches[0].name != expected.name if by_id else matches[0].name_key != expected.name_key):
        raise ValueError("应用目录已改变，请刷新后重新选择；本次未启动应用")
    app = matches[0]
    if not by_id and not name_is_unique(app, catalog):
        raise ValueError("主机存在同名应用，当前 Moonlight Qt 无法按 ID 启动；请先修改主机应用名称")
    if not by_id and app.name.startswith("-"):
        raise ValueError("当前 Moonlight Qt 无法安全启动以连字符开头的应用名称，请修改主机应用名称")
    return app
