#!/usr/bin/python3
"""Download and extract a checked development sysroot; never install packages."""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import re
import shlex
import subprocess
import urllib.parse
import urllib.request
from pathlib import Path


PACKAGES = (
    "qt6-base-dev", "qt6-base-dev-tools", "qt6-declarative-dev",
    "libqt6svg6-dev", "libsdl2-dev", "libsdl2-ttf-dev", "libopus-dev",
    "libavcodec-dev", "libavutil-dev", "libswscale-dev", "libva-dev",
    "libvdpau-dev", "libdrm-dev", "libegl1-mesa-dev", "libssl-dev",
    "libva2", "libva-x11-2", "libva-drm2", "libgl-dev", "libglx-dev",
    "libopengl-dev", "libgl1", "libglx0", "libopengl0", "libglvnd0", "libglu1-mesa",
    "libdrm2", "libdrm-intel1", "libdrm-amdgpu1", "libdrm-nouveau2", "libdrm-radeon1",
    "libssl3", "libopus0", "libxv1", "libxss1", "libxxf86vm1", "libxt6", "libibus-1.0-5",
)


def package_record(line: str) -> dict:
    uri, filename, size, _md5 = shlex.split(line)
    if Path(filename).name != filename or not filename.endswith(".deb"):
        raise ValueError("Unsafe package filename")
    package, version, arch = urllib.parse.unquote(filename[:-4]).rsplit("_", 2)
    metadata = subprocess.run(
        ["apt-cache", "show", f"{package}:{arch}={version}"],
        check=True, capture_output=True, text=True,
    ).stdout
    sha = None
    for block in metadata.split("\n\n"):
        values = dict(re.findall(r"^([A-Za-z0-9-]+): (.*)$", block, re.M))
        if (values.get("Version") == version and values.get("Architecture") == arch
                and Path(values.get("Filename", "")).name
                == Path(urllib.parse.unquote(uri)).name):
            sha = values.get("SHA256")
            break
    if not sha or not re.fullmatch(r"[0-9a-f]{64}", sha):
        raise ValueError(f"No exact SHA-256 package metadata for {filename}")
    return {"package": package, "version": version, "architecture": arch,
            "filename": filename, "size": int(size), "sha256": sha,
            "metadata_uri": uri, "download_uri": uri.replace("http://", "https://", 1)}


def download(record: dict, archives: Path) -> dict:
    target = archives / record["filename"]
    if target.exists() and hashlib.sha256(target.read_bytes()).hexdigest() == record["sha256"]:
        return record
    temporary = target.with_suffix(".deb.part")
    with urllib.request.urlopen(record["download_uri"], timeout=45) as response:
        with temporary.open("wb") as output:
            total = 0
            while chunk := response.read(128 * 1024):
                total += len(chunk)
                if total > record["size"]:
                    raise ValueError(f"Package exceeds metadata size: {target.name}")
                output.write(chunk)
    if total != record["size"] or hashlib.sha256(temporary.read_bytes()).hexdigest() != record["sha256"]:
        temporary.unlink(missing_ok=True)
        raise ValueError(f"Package SHA-256/size mismatch: {target.name}")
    temporary.replace(target)
    return record


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace", type=Path, required=True)
    parser.add_argument("--uris", type=Path)
    options = parser.parse_args()
    workspace = options.workspace.resolve()
    archives, sysroot = workspace / "archives", workspace / "sysroot"
    archives.mkdir(parents=True, exist_ok=True)
    sysroot.mkdir(parents=True, exist_ok=True)
    if options.uris:
        plan = options.uris.read_text()
    else:
        # --print-uris stops before download or installation. No maintainer scripts run.
        plan = subprocess.run(
            ["apt-get", "--print-uris", "--yes", "--download-only", "--reinstall",
             "-o", "Debug::NoLocking=true", "install", *PACKAGES],
            check=True, capture_output=True, text=True,
        ).stdout
    (workspace / "dependency-plan.txt").write_text(plan)
    records = [package_record(line) for line in plan.splitlines() if line.startswith("'")]
    print(f"Checking and fetching {len(records)} packages into {workspace}", flush=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
        futures = [pool.submit(download, record, archives) for record in records]
        for count, future in enumerate(concurrent.futures.as_completed(futures), 1):
            future.result()
            if count % 10 == 0 or count == len(records):
                print(f"SHA-256 verified {count}/{len(records)}", flush=True)
    # Extraction is sequential; dpkg-deb -x never executes package scripts.
    for record in records:
        subprocess.run(["dpkg-deb", "-x", str(archives / record["filename"]), str(sysroot)], check=True)
    manifest = {"purpose": "isolated development dependencies; no system installation",
                "source": "local APT package metadata, exact package/version/architecture/filename SHA-256",
                "packages": records}
    (workspace / "dependencies.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
    print(f"Extracted {len(records)} packages into {sysroot}", flush=True)


if __name__ == "__main__":
    main()
