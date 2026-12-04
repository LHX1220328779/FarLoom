#!/usr/bin/python3
"""Build the pinned patched native client using an extracted development overlay."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import tempfile
from datetime import datetime, timezone
from pathlib import Path


UPSTREAM_COMMIT = "de2467e433821664cdd2224aad8c89a625be1ad9"


def run(argv, *, cwd=None, env=None, log=None):
    if log:
        log.write(("COMMAND " + repr([str(arg) for arg in argv]) + "\n").encode())
        log.flush()
    subprocess.run([str(arg) for arg in argv], cwd=cwd, env=env, check=True,
                   stdout=log, stderr=subprocess.STDOUT if log else None)


def relocate(deps: Path) -> Path:
    # qmake/pkg-config escapes non-ASCII paths inconsistently; an ASCII symlink
    # avoids changing or copying the only active checkout or dependency tree.
    marker = deps / "ascii-stage.txt"
    stage = Path(marker.read_text().strip()) if marker.exists() else None
    if stage is None or not (stage / "deps").is_symlink() or (stage / "deps").resolve() != deps:
        stage = Path(tempfile.mkdtemp(prefix="farloom-native."))
        (stage / "deps").symlink_to(deps)
        marker.write_text(str(stage) + "\n")
    root = stage / "deps/sysroot/usr"
    conf = ("[Paths]\nPrefix=../../..\nArchData=lib/x86_64-linux-gnu/qt6\nData=share/qt6\n"
            "Headers=include/x86_64-linux-gnu/qt6\nLibraries=lib/x86_64-linux-gnu\n"
            "LibraryExecutables=lib/qt6/libexec\nBinaries=lib/qt6/bin\n"
            "Plugins=lib/x86_64-linux-gnu/qt6/plugins\nQml2Imports=lib/x86_64-linux-gnu/qt6/qml\n"
            "HostData=lib/x86_64-linux-gnu/qt6\nHostPrefix=../../..\nHostBinaries=lib/qt6/bin\n"
            "HostLibraries=lib/x86_64-linux-gnu\nHostLibraryExecutables=lib/qt6/libexec\n")
    for directory in ["bin", "libexec"]:
        (deps / "sysroot/usr/lib/qt6" / directory / "qt.conf").write_text(conf)
    pc_directory = deps / "pkgconfig"
    pc_directory.mkdir(exist_ok=True)
    for source in (deps / "sysroot/usr").rglob("*.pc"):
        text = source.read_text()
        text = text.replace("prefix=/usr", f"prefix={root}")
        text = text.replace("prefix=${pcfiledir}/../..", f"prefix={root}")
        text = text.replace("=/usr/", f"={root}/").replace(" -I/usr/", f" -I{root}/").replace(" -L/usr/", f" -L{root}/")
        if source.name == "sdl2.pc":
            text = text.replace("Cflags: ", f"Cflags: -I{root}/include -I{root}/include/x86_64-linux-gnu ")
        (pc_directory / source.name).write_text(text)
    return root


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    repository = Path(__file__).resolve().parents[2]
    parser.add_argument("--checkout", type=Path, default=repository / "build/moonlight-qt-native")
    parser.add_argument("--deps", type=Path, default=repository / "build/native-deps")
    parser.add_argument("--output", type=Path, default=repository / "build/moonlight-qt-native-build")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--apply-patch", action="store_true")
    parser.add_argument("--test", action="store_true")
    options = parser.parse_args()
    checkout, deps, output = options.checkout.resolve(), options.deps.resolve(), options.output.resolve()
    if not 1 <= options.jobs <= 16:
        parser.error("jobs must be 1..16")
    head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=checkout, check=True, capture_output=True, text=True).stdout.strip()
    if head != UPSTREAM_COMMIT:
        raise SystemExit("The native checkout must match the exact reviewed upstream commit")
    patch = repository / "desktop/native/farloom-native.patch"
    if options.apply_patch:
        reverse = subprocess.run(["git", "apply", "--reverse", "--check", str(patch)], cwd=checkout, capture_output=True)
        if reverse.returncode != 0:
            run(["git", "apply", "--check", patch], cwd=checkout)
            run(["git", "apply", patch], cwd=checkout)
    manifest = json.loads((deps / "dependencies.json").read_text())
    for package in manifest["packages"]:
        archive = deps / "archives" / package["filename"]
        if hashlib.sha256(archive.read_bytes()).hexdigest() != package["sha256"]:
            raise SystemExit(f"Dependency SHA-256 mismatch: {archive.name}")
    root = relocate(deps)
    env = dict(os.environ)
    env["LD_LIBRARY_PATH"] = str(root / "lib/x86_64-linux-gnu") + ":" + env.get("LD_LIBRARY_PATH", "")
    env["PKG_CONFIG_PATH"] = str(deps / "pkgconfig") + ":" + env.get("PKG_CONFIG_PATH", "")
    qmake = deps / "sysroot/usr/lib/qt6/bin/qmake6"
    output.mkdir(parents=True, exist_ok=True)
    with (output / "build.log").open("wb") as log:
        run([qmake, checkout / "moonlight-qt.pro", "CONFIG+=release", "-nocache"], cwd=output, env=env, log=log)
        # Regenerate an existing app Makefile after current EGL configure results.
        app_build = output / "app"
        app_build.mkdir(exist_ok=True)
        run([qmake, checkout / "app/app.pro", "CONFIG+=release"], cwd=app_build, env=env, log=log)
        run(["make", f"-j{options.jobs}", "release"], cwd=output, env=env, log=log)
        fixture_build = output / "fixture"
        fixture_build.mkdir(exist_ok=True)
        fixture_pro = fixture_build / "fixture.pro"
        fixture_source = repository / "desktop/native/tests/nvhttp-fixture.cpp"
        fixture_pro.write_text(
            "QT = core gui network\nCONFIG += c++17 link_pkgconfig\nPKGCONFIG += openssl\nTARGET = nvhttp-fixture\n"
            + f'INCLUDEPATH += "{checkout / "app"}" "{checkout / "moonlight-common-c/moonlight-common-c/src"}"\n'
            + "SOURCES += " + " ".join(f'"{filename}"' for filename in [fixture_source, checkout / "app/backend/nvhttp.cpp",
                                                                          checkout / "app/backend/nvaddress.cpp",
                                                                          checkout / "app/backend/identitymanager.cpp",
                                                                          checkout / "app/backend/nvpairingmanager.cpp"]) + "\n"
            + f'HEADERS += "{checkout / "app/backend/nvhttp.h"}"\n'
            + f'LIBS += -L"{output / "moonlight-common-c"}" -lmoonlight-common-c -pthread\n')
        run([qmake, fixture_pro], cwd=fixture_build, env=env, log=log)
        run(["make", f"-j{options.jobs}"], cwd=fixture_build, env=env, log=log)
        stats_build = output / "video-stats"
        stats_build.mkdir(exist_ok=True)
        stats_pro = stats_build / "video-stats.pro"
        stats_pro.write_text(
            "QT = core gui quick testlib\nCONFIG += c++17 link_pkgconfig console\n"
            "PKGCONFIG += sdl2 libavcodec libavutil openssl\nTARGET = video-stats-tests\n"
            + f'INCLUDEPATH += "{checkout / "app"}" "{checkout / "moonlight-common-c/moonlight-common-c/src"}"\n'
            + "SOURCES += " + " ".join(f'"{filename}"' for filename in
                [repository / "desktop/native/tests/video-stats.cpp",
                 checkout / "app/streaming/video/ffmpeg-renderers/pacer/pacer.cpp"]) + "\n"
            + f'LIBS += -L"{output / "moonlight-common-c"}" -lmoonlight-common-c -pthread\n')
        run([qmake, stats_pro], cwd=stats_build, env=env, log=log)
        # qmake's dependency scanner can omit the generated .moc dependency
        # when the checkout path contains non-ASCII characters.
        run(["make", "mocables"], cwd=stats_build, env=env, log=log)
        run(["make", f"-j{options.jobs}"], cwd=stats_build, env=env, log=log)
        background_build = output / "sdl-background"
        background_build.mkdir(exist_ok=True)
        background_pro = background_build / "sdl-background.pro"
        background_pro.write_text(
            "QT = core testlib\nCONFIG += c++17 link_pkgconfig console\nPKGCONFIG += sdl2\nTARGET = sdl-background-tests\n"
            + f'INCLUDEPATH += "{checkout / "app"}"\n'
            + f'SOURCES += "{repository / "desktop/native/tests/sdl-background.cpp"}"\n')
        run([qmake, background_pro], cwd=background_build, env=env, log=log)
        run(["make", "mocables"], cwd=background_build, env=env, log=log)
        run(["make", f"-j{options.jobs}"], cwd=background_build, env=env, log=log)
        packet_build = output / "ffmpeg-test-packet"
        packet_build.mkdir(exist_ok=True)
        packet_source = repository / "desktop/native/tests/ffmpeg-test-packet.cpp"
        packet_samples = (checkout / "app/streaming/video/ffmpeg_videosamples.cpp").read_text()
        if not packet_samples.startswith('#include "ffmpeg.h"\n'):
            raise RuntimeError("Unexpected test-sample include structure")
        (packet_build / "ffmpeg-test-samples.inc").write_text(packet_samples.split("\n", 1)[1])
        run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
             "-I" + str(checkout / "app"), "-I" + str(packet_build), "-isystem", root / "include/x86_64-linux-gnu",
             packet_source, "-L" + str(root / "lib/x86_64-linux-gnu"),
             "-Wl,-rpath-link," + str(root / "lib/x86_64-linux-gnu"),
             "-lavcodec", "-lavutil", "-o", packet_build / "ffmpeg-test-packet-tests"], log=log)
    binary = output / "app/moonlight"
    fixture = output / "fixture/nvhttp-fixture"
    if options.test:
        with (output / "ffmpeg-test-packet-results.json").open("w") as packet_results:
            subprocess.run([str(packet_build / "ffmpeg-test-packet-tests")], env=env,
                           stdout=packet_results, check=True)
        run([stats_build / "video-stats-tests", "-o", str(output / "video-stats-results.txt") + ",txt"], env=env)
        run([background_build / "sdl-background-tests", "-o", str(output / "sdl-background-results.txt") + ",txt"], env=env)
        run(["/usr/bin/python3", repository / "desktop/native/tests/test-bridge.py", "--native", binary,
             "--fixture", fixture, "--deps", deps, "--report", repository / "desktop/native/test-results.json"], env=env)
    provenance = {
        "status": "development build; not delivery or physical-device/WAN acceptance",
        "built_at_utc": datetime.now(timezone.utc).isoformat(),
        "upstream": {"repository": "https://github.com/moonlight-stream/moonlight-qt", "tag": "v6.2.0", "commit": head,
                     "submodules": subprocess.run(["git", "submodule", "status", "--recursive"], cwd=checkout,
                                                  check=True, capture_output=True, text=True).stdout.splitlines()},
        "dependencies_sha256": hashlib.sha256((deps / "dependencies.json").read_bytes()).hexdigest(),
        "dependency_packages": len(manifest["packages"]),
        "compiler": subprocess.run(["g++", "--version"], check=True, capture_output=True, text=True).stdout.splitlines()[0],
        "qt": subprocess.run([str(qmake), "-query", "QT_VERSION"], env=env, check=True, capture_output=True, text=True).stdout.strip(),
        "native_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "fixture_sha256": hashlib.sha256(fixture.read_bytes()).hexdigest(),
        "build_log_sha256": hashlib.sha256((output / "build.log").read_bytes()).hexdigest(),
        "media_build_defines": sorted(set(re.findall(r"-D(HAVE_[A-Z0-9_]+|HAS_[A-Z0-9_]+)", (output / "app/Makefile.Release").read_text()))),
        "media_build_defines_source": "configured app/Makefile.Release; remains valid for incremental builds",
        "app_makefile_sha256": hashlib.sha256((output / "app/Makefile.Release").read_bytes()).hexdigest(),
        "build_script_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "video_stats_fixture_sha256": hashlib.sha256((stats_build / "video-stats-tests").read_bytes()).hexdigest(),
        "video_stats_test_source_sha256": hashlib.sha256((repository / "desktop/native/tests/video-stats.cpp").read_bytes()).hexdigest(),
        "video_stats_tested": options.test,
        "sdl_background_fixture_sha256": hashlib.sha256((background_build / "sdl-background-tests").read_bytes()).hexdigest(),
        "sdl_background_test_source_sha256": hashlib.sha256((repository / "desktop/native/tests/sdl-background.cpp").read_bytes()).hexdigest(),
        "ffmpeg_test_packet_fixture_sha256": hashlib.sha256((packet_build / "ffmpeg-test-packet-tests").read_bytes()).hexdigest(),
        "ffmpeg_test_packet_source_sha256": hashlib.sha256(packet_source.read_bytes()).hexdigest(),
        "ffmpeg_test_packet_tested": options.test,
    }
    if patch.exists(): provenance["patch_sha256"] = hashlib.sha256(patch.read_bytes()).hexdigest()
    (repository / "desktop/native/provenance.json").write_text(json.dumps(provenance, ensure_ascii=False, indent=2) + "\n")
    (repository / "desktop/native/dependencies.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
    print(f"Development native client: {binary}\nNative request fixture: {fixture}")


if __name__ == "__main__":
    main()
