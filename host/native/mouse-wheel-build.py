#!/usr/bin/python3
"""Build one patched Sunshine candidate from the private dev418 Ninja cache."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

RECIPE = Path(__file__).resolve().parent
PATCH = RECIPE / "zzzzzzzzzzzzzzzzzzzzzzzzzzz-absolute-wheel-device.patch"
EXPECTED_BASE = "044f7a6ba7fcf9aa003464d71caf1bc59c8b59aaa6c9125f7eefacbf0552fa30"
TARGET = Path("third-party/libvirtualhid/src/platform/linux/uhid_backend.cpp")


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def run(command, *, cwd=None, env=None, output=None):
    with output.open("ab") if output else open(os.devnull, "wb") as log:
        subprocess.run(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)


def replace_build_root(build, old, new):
    old_bytes, new_bytes = os.fsencode(old), os.fsencode(new)
    for path in build.rglob("*"):
        if not path.is_file() or path.is_symlink():
            continue
        try:
            data = path.read_bytes()
        except OSError:
            continue
        if b"\0" not in data and old_bytes in data:
            path.write_bytes(data.replace(old_bytes, new_bytes))


def build(cache):
    cache = cache.resolve(strict=True)
    source = cache / "sunshine"
    cache_build = cache / "build"
    original = source / TARGET
    base_binary = cache_build / "sunshine"
    record_path = cache / "unpacked/SOURCE-FILES.json"
    check = subprocess.run(["patch", "--dry-run", "--batch", "--fuzz=0", "-p1", "-i", PATCH],
                           cwd=source, capture_output=True, text=True)
    if check.returncode or sha(base_binary) != EXPECTED_BASE:
        raise SystemExit("Pinned cache/candidate differs or the host patch no longer applies")
    records = json.loads(record_path.read_text())
    expected_source = records["sunshine"][str(Path("third-party/libvirtualhid/src/platform/linux/uhid_backend.cpp"))]
    if sha(original) != expected_source:
        raise SystemExit("Cached libvirtualhid source differs from the verified dev418 archive")

    work = Path(tempfile.mkdtemp(prefix="farloom-mouse-wheel.", dir="/tmp"))
    os.chmod(work, 0o700)
    out_build = work / "build"
    shutil.copytree(cache_build, out_build, symlinks=True, copy_function=shutil.copy2)
    replace_build_root(out_build, cache_build, out_build)
    log = work / "build.log"
    log.touch(mode=0o600)
    backup = work / "uhid_backend.cpp.original"
    shutil.copy2(original, backup)
    before_stat = original.stat()
    patched = True
    env = dict(os.environ, CUDA_VISIBLE_DEVICES="", CMAKE_BUILD_PARALLEL_LEVEL="1",
               MAKEFLAGS="-j1", NINJA_STATUS="[%f/%t] ",
               PYTHONPATH=str(cache / "sysroot/usr/lib/python3/dist-packages"))
    try:
        run(["patch", "--batch", "--fuzz=0", "-p1", "-i", PATCH], cwd=source, output=log)
        ninja = cache / "sysroot/usr/bin/ninja"
        cmake = cache / "cmake-3.31.6-linux-x86_64/bin/cmake"
        run([cmake, "-S", source, "-B", out_build, "-DFETCHCONTENT_FULLY_DISCONNECTED=ON", "-DNPM_OFFLINE=ON"],
            output=log)
        started = time.monotonic()
        run(["nice", "-n", "15", ninja, "-C", out_build, "-j", "1", "sunshine"],
            cwd=cache, env=env, output=log)
        compiled = log.read_text(errors="replace")
        steps = [line for line in compiled.splitlines() if line.startswith("[")]
        expected = ("uhid_backend.cpp.o", "libvirtualhid.a", "Linking CXX executable sunshine")
        if any(token not in compiled for token in expected) or time.monotonic() - started > 300:
            raise SystemExit("Build did not finish the single-backend incremental link: " + repr(steps[-12:]))
        candidate = out_build / "sunshine"
        candidate.chmod(0o755)
        binary = work / "sunshine"
        shutil.copy2(candidate, binary)
        receipt = {
            "base_candidate_sha256": EXPECTED_BASE,
            "source_archive_sha256": "d77c72680f73f0d6f9ba8bc5016c722f27d119e6db5c12b028b605807d34f281",
            "candidate_sha256": sha(binary),
            "source_object_sha256": sha(out_build / "third-party/libvirtualhid/src/CMakeFiles/libvirtualhid.dir/platform/linux/uhid_backend.cpp.o"),
            "libvirtualhid_sha256": sha(out_build / "third-party/libvirtualhid/src/libvirtualhid.a"),
            "binary_bytes": binary.stat().st_size,
            "build_steps": steps,
            "build_seconds": round(time.monotonic() - started, 3),
            "physical_validation": False
        }
        (work / "receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
        print(work)
    finally:
        if patched:
            shutil.copy2(backup, original)
            os.utime(original, ns=(before_stat.st_atime_ns, before_stat.st_mtime_ns))
            if sha(original) != expected_source:
                raise RuntimeError("Failed to restore cached dev418 source")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", type=Path, required=True)
    build(parser.parse_args().cache)
