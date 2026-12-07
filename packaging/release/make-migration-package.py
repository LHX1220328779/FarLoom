#!/usr/bin/python3
"""Repackage the fixed dev412 payload with the two-directory configure migration."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import tarfile

BASE_SHA = "77dfad32de20b23a800454be23d0e6829edb1e6fb9a00e4f8687de97ec4751fd"
VERSION = "0.1.0-4~dev413"


def sha(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2, sort_keys=True) + "\n")
    path.chmod(0o644)


def run(args):
    return sp.check_output(list(map(str, args)), stderr=sp.STDOUT)


def main(args):
    assert sha(args.base) == BASE_SHA, "Exact published dev412 base required"
    args.output.mkdir(parents=True, exist_ok=False)
    stage = args.output / "stage"
    run(["dpkg-deb", "--raw-extract", args.base, stage])
    runtime = stage / "opt/farloom"
    before = {p.name: {"sha256": sha(p), "bytes": p.stat().st_size} for p in (runtime / "bin").iterdir()}
    assert set(before) == {"farloom-workbench", "farloom-update-install", "farloom-noqt-viewer", "sunshine"}
    for name in ("release.json", "manifest.json"):
        path = runtime / name
        value = json.loads(path.read_text())
        assert value["version"] == "0.1.0-4~dev412"
        value["version"] = VERSION
        write(path, value)
    launcher = stage / "usr/bin/farloom"
    launcher.write_text(launcher.read_text().replace("0.1.0-4~dev412", VERSION))
    launcher.chmod(0o755)
    docs = stage / "usr/share/doc/farloom"
    identity = json.loads((docs / "source-record.json").read_text())
    identity["packaging_migration"] = {"version": VERSION, "base_package_sha256": BASE_SHA,
        "postinst_sha256": sha(args.postinst), "targets": ["/opt/farloom", "/opt/farloom/bin"],
        "product_binaries_unchanged": True, "product_source_version": "0.1.0-4~dev412"}
    write(docs / "source-record.json", identity)
    shutil.copyfile(args.postinst, stage / "DEBIAN/postinst")
    (stage / "DEBIAN/postinst").chmod(0o755)
    shutil.copyfile(args.postinst, docs / "directory-migration.postinst")
    (docs / "directory-migration.postinst").chmod(0o644)
    control = stage / "DEBIAN/control"
    fields = control.read_text().replace("Version: 0.1.0-4~dev412", "Version: " + VERSION)
    size = (sum(p.stat().st_size for p in stage.rglob("*") if p.is_file() and "DEBIAN" not in p.parts) + 1023) // 1024
    fields = re.sub(r"(?m)^Installed-Size: .*$", "Installed-Size: " + str(size), fields)
    control.write_text(fields)
    for path in [stage, *stage.rglob("*")]:
        assert not path.is_symlink(), "Unexpected link in fixed input stage"
        path.chmod(0o755 if path.is_dir() or path.stat().st_mode & 0o111 else 0o644)
    payload = sorted(p for p in stage.rglob("*") if p.is_file() and "DEBIAN" not in p.parts)
    (stage / "DEBIAN/md5sums").write_text("".join(f"{hashlib.md5(p.read_bytes()).hexdigest()}  {p.relative_to(stage)}\n" for p in payload))
    (stage / "DEBIAN/md5sums").chmod(0o644)
    run(["sh", "-n", stage / "DEBIAN/postinst"])
    assert {p.name for p in (stage / "DEBIAN").iterdir()} == {"control", "md5sums", "postinst"}
    assert all(sha(runtime / "bin" / name) == info["sha256"] for name, info in before.items())
    epoch = 1796601600
    for path in [stage, *stage.rglob("*")]:
        os.utime(path, (epoch, epoch), follow_symlinks=False)
    artifact = args.output / f"farloom_{VERSION}_amd64.deb"
    run(["dpkg-deb", "--root-owner-group", "-Zxz", "-z3", "--build", stage, artifact])
    count = 0
    with sp.Popen(["dpkg-deb", "--fsys-tarfile", artifact], stdout=sp.PIPE) as process:
        with tarfile.open(fileobj=process.stdout, mode="r|") as archive:
            for member in archive:
                assert member.uid == member.gid == 0 and member.mode & 0o022 == 0, member.name
                count += 1
        assert process.wait() == 0
    control_dir = args.output / "archive-control"
    run(["dpkg-deb", "--control", artifact, control_dir])
    assert sha(control_dir / "postinst") == sha(args.postinst)
    assert (control_dir / "postinst").stat().st_mode & 0o111
    assert run(["dpkg-deb", "--field", artifact, "Version"]).decode().strip() == VERSION
    result = {"package": str(artifact.resolve()), "version": VERSION, "bytes": artifact.stat().st_size,
        "sha256": sha(artifact), "base_sha256": BASE_SHA, "stage": str(stage.resolve()),
        "components": before, "product_binaries_unchanged": True, "postinst_sha256": sha(args.postinst),
        "archive_members_checked": count, "all_archive_members_root_owned_and_not_writable_by_group_or_others": True,
        "system_install_executed": False, "product_executed": False}
    write(args.output / "build.json", result)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", type=Path, required=True)
    parser.add_argument("--postinst", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    main(parser.parse_args())
