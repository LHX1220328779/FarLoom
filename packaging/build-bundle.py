"""Build one Ubuntu amd64 installer with both native media components."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SUN_SHA = "c7645396027b0601a09d49de89674b80b3c9ac7a3dffe0d52703738dab072f1c"
VERSION = "0.1.0-3~rc7"
NAME = f"farloom_{VERSION}_amd64.deb"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def reject_loader_paths(path):
    dynamic = subprocess.run(["readelf", "--dynamic", "--wide", path],
                             check=True, capture_output=True, text=True).stdout
    if re.search(r"\((?:RPATH|RUNPATH)\)", dynamic):
        raise ValueError(f"Product binary must not search build/current directories: {path.name}")


def clean_dependency_paths(private, patchelf):
    changes = {}
    for category in ("lib", "plugins", "qml"):
        for path in sorted((private / category).rglob("*")):
            if path.is_symlink() or not path.is_file():
                continue
            with path.open("rb") as source:
                if source.read(4) != b"\x7fELF":
                    continue
            before = digest(path)
            # Vendor $ORIGIN paths assume /usr/lib's original hierarchy; after
            # relocation they can escape /opt/farloom. Launchers provide the
            # explicit private library directory instead.
            subprocess.run([patchelf, "--remove-rpath", path], check=True)
            reject_loader_paths(path)
            after = digest(path)
            if before != after:
                changes[str(path.relative_to(private))] = {"input_sha256": before, "sha256": after}
    return changes


def install(source, target, mode=0o644):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    target.chmod(mode)


def build(destination):
    sunshine = ROOT / "dist/companions/sunshine/sunshine_2026.914.233613-1+ubuntu22.04_amd64.deb"
    host_binary = ROOT / "build/sunshine-host-build/sunshine"
    host_provenance = ROOT / "build/sunshine-host-build/provenance.json"
    host_record = json.loads(host_provenance.read_text())
    host_patches = {path.name: digest(path) for path in sorted((ROOT / "host/native").glob("*.patch"))}
    if (host_record.get("cuda_compute") not in (True, False) or
            (host_record.get("cuda_compute") and host_record.get("cuda_runtime") != "static") or
            digest(host_binary) != host_record.get("sunshine_sha256") or
            host_record.get("patches") != host_patches or
            digest(ROOT / "host/native/build.py") != host_record.get("build_recipe_sha256") or
            digest(ROOT / "host/native/dependencies.json") != host_record.get("dependencies_sha256")):
        raise ValueError("Native host must match the current build provenance with no Toolkit runtime requirement")
    native = ROOT / "build/moonlight-qt-native-build/app/moonlight"
    native_record = json.loads((ROOT / "desktop/native/provenance.json").read_text())
    if digest(sunshine) != SUN_SHA or digest(native) != native_record["native_sha256"]:
        raise ValueError("Native inputs do not match their reviewed provenance")
    if digest(ROOT / "desktop/native/farloom-native.patch") != native_record["patch_sha256"]:
        raise ValueError("Native client was not built from the current patch")
    console = ROOT / "build/native-console/app/farloom-console"
    console_record = json.loads((ROOT / "build/native-console/provenance.json").read_text())
    console_sources = {str(path.relative_to(ROOT / "desktop/console")): digest(path)
                       for path in sorted((ROOT / "desktop/console").glob("*"))
                       if path.suffix in (".cpp", ".h", ".pro", ".sh")}
    if digest(console) != console_record["binary_sha256"] or console_sources != console_record["sources"]:
        raise ValueError("Native desktop must match its reviewed source and build provenance")
    for binary in (host_binary, native, console):
        reject_loader_paths(binary)
    input_root = ROOT / "build/inputmethod"
    input_record = json.loads((input_root / "provenance.json").read_text())
    input_plugin = input_root / "install/plugins/platforminputcontexts/libfcitx5platforminputcontextplugin.so"
    input_sources = ROOT / "desktop/inputmethod"
    input_archive = input_root / "fcitx5-qt-5.1.16.tar.gz"
    if (digest(input_plugin) != input_record["plugin"]["sha256"] or
            input_record["plugin"]["qt_version"] != console_record["qt"] or
            digest(input_archive) != input_record["source"]["archive_sha256"] or
            digest(input_sources / "build.py") != input_record["recipe_sha256"] or
            digest(input_sources / "dependencies.json") != input_record["dependencies_sha256"]):
        raise ValueError("Qt input method must match its source, runtime and build provenance")
    reject_loader_paths(input_plugin)
    libraries = ROOT / "build/native-deps/sysroot/usr/lib/x86_64-linux-gnu"
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="bundle.", dir=ROOT / "build") as scratch:
        work = Path(scratch)
        unpacked, package = work / "sunshine", work / "package"
        build_tools = json.loads((ROOT / "packaging/build-tools.json").read_text())
        tool_record = build_tools["patchelf"]
        tool_archive = ROOT / "build/bundle-tools" / tool_record["filename"]
        if digest(tool_archive) != tool_record["sha256"]:
            raise ValueError("Package build tool differs from pinned Ubuntu input")
        subprocess.run(["dpkg-deb", "--extract", tool_archive, work / "build-tools"], check=True)
        patchelf = work / "build-tools/usr/bin/patchelf"
        subprocess.run(["dpkg-deb", "--extract", sunshine, unpacked], check=True)
        private = package / "opt/farloom"
        (private / "bin").mkdir(parents=True)
        install(host_binary, private / "bin/sunshine", 0o755)
        # Retain the pinned assets at the location compiled into our native host.
        shutil.copytree(unpacked / "usr/share/sunshine", package / "usr/share/sunshine")
        install(native, private / "bin/moonlight", 0o755)
        subprocess.run(["strip", "--strip-unneeded", private / "bin/moonlight"], check=True)
        install(console, private / "bin/farloom-console", 0o755)
        subprocess.run(["strip", "--strip-unneeded", private / "bin/farloom-console"], check=True)
        # Keep application libraries private; system graphics drivers remain system-owned.
        omitted = re.compile(r"lib(?:GL|EGL|OpenGL|glapi|glx|glvnd|drm|gbm|vulkan)")
        for source in libraries.iterdir():
            if ".so" not in source.name or omitted.match(source.name) or not source.is_file():
                continue
            target = private / "lib" / source.name
            resolved = source.resolve()
            if libraries not in resolved.parents:
                raise ValueError(f"Library escaped verified runtime inputs: {source.name}")
            canonical = private / "lib" / resolved.name
            if not canonical.exists():
                install(resolved, canonical, 0o644)
            if target != canonical and not target.exists():
                target.symlink_to(canonical.name)
        for category in ("platforms", "imageformats", "styles", "platforminputcontexts", "tls", "xcbglintegrations"):
            source = libraries / "qt6/plugins" / category
            if source.is_dir():
                shutil.copytree(source, private / "plugins" / category)
        input_target = private / "plugins/platforminputcontexts" / input_plugin.name
        install(input_plugin, input_target)
        qml_root = work / "qml-runtime"
        qml_manifest = json.loads((ROOT / "packaging/bundle-dependencies.json").read_text())
        for dependency in qml_manifest["packages"]:
            archive = ROOT / "build/bundle-deps/archives" / dependency["filename"]
            if digest(archive) != dependency["sha256"]:
                raise ValueError("QML runtime archive differs from its manifest")
            subprocess.run(["dpkg-deb", "--extract", archive, qml_root], check=True)
        qml = qml_root / "usr/lib/x86_64-linux-gnu/qt6/qml"
        if not (qml / "QtQuick/Controls/qmldir").is_file():
            raise ValueError("Verified QML runtime modules are missing")
        shutil.copytree(qml, private / "qml")
        launcher_source = ROOT / "desktop/native/launcher.cpp"
        launcher = private / "bin/client"
        launcher_flags = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-D_FORTIFY_SOURCE=2",
                          "-fstack-protector-strong", "-fPIE", "-pie", "-Wl,-z,relro,-z,now"]
        subprocess.run(["/usr/bin/c++", *launcher_flags, str(launcher_source), "-o", str(launcher)], check=True)
        subprocess.run(["strip", "--strip-unneeded", str(launcher)], check=True)
        launcher.chmod(0o755)
        desktop_launcher_source = ROOT / "desktop/console/launcher.cpp"
        desktop_launcher = package / "usr/bin/farloom"
        desktop_launcher.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["/usr/bin/c++", *launcher_flags, str(desktop_launcher_source),
                        "-o", str(desktop_launcher)], check=True)
        subprocess.run(["strip", "--strip-unneeded", str(desktop_launcher)], check=True)
        desktop_launcher.chmod(0o755)
        dependency_rewrites = clean_dependency_paths(private, patchelf)
        record = {
            "format": 1, "architecture": "amd64",
            "sunshine_deb_sha256": SUN_SHA,
            "sunshine_unmodified": False,
            "sunshine_upstream": host_record["upstream"],
            "sunshine_patches": host_patches,
            "sunshine_cuda_compute": host_record["cuda_compute"],
            "sunshine_provenance_sha256": digest(host_provenance),
            "sunshine_assets": "/usr/share/sunshine",
            "native_client_input_sha256": native_record["native_sha256"],
            "native_client_patch_sha256": native_record["patch_sha256"],
            "qml_dependencies_sha256": digest(ROOT / "packaging/bundle-dependencies.json"),
            "sunshine_sha256": digest(private / "bin/sunshine"),
            "moonlight_sha256": digest(private / "bin/moonlight"),
            "client_launcher_sha256": digest(launcher),
            "client_launcher_source_sha256": digest(launcher_source),
            "client_launcher_flags": launcher_flags,
            "desktop_runtime": "C++17/Qt Widgets",
            "desktop_console_sha256": digest(private / "bin/farloom-console"),
            "desktop_console_sources": console_sources,
            "desktop_console_input_sha256": console_record["binary_sha256"],
            "desktop_launcher_sha256": digest(desktop_launcher),
            "desktop_launcher_source_sha256": digest(desktop_launcher_source),
            "input_method_plugin_sha256": digest(input_target),
            "input_method_provenance_sha256": digest(input_root / "provenance.json"),
            "runtime_loader_rewrites": dependency_rewrites,
            "runtime_loader_build_tools_sha256": digest(ROOT / "packaging/build-tools.json"),
        }
        (private / "manifest.json").write_text(json.dumps(record, indent=2) + "\n")
        for source, target, mode in (
            ("desktop/farloom.desktop", "usr/share/applications/farloom.desktop", 0o644),
            ("desktop/farloom.svg", "usr/share/icons/hicolor/scalable/apps/farloom.svg", 0o644),
            ("NOTICE.md", "usr/share/doc/farloom/copyright", 0o644),
            ("LICENSE", "usr/share/doc/farloom/LICENSE", 0o644),
        ):
            install(ROOT / source, package / target, mode)
        for source in (unpacked / "usr/share/doc/sunshine").glob("*"):
            if source.is_file():
                install(source, package / "usr/share/doc/farloom/sunshine" / source.name)
        install(host_provenance, package / "usr/share/doc/farloom/sunshine/provenance.json")
        for source in (ROOT / "host/native").glob("*"):
            if source.is_file():
                install(source, package / "usr/share/doc/farloom/sunshine/native" / source.name)
        host_tools = ROOT / "build/sunshine-host-tools"
        for source in (host_tools / "sysroot/usr/share/doc").glob("*/copyright"):
            if source.is_file():
                install(source, package / "usr/share/doc/farloom/libraries" / source.parent.name / "copyright")
        for source, name in (
            (host_tools / "boost-1.89.0/LICENSE_1_0.txt", "boost"),
            (host_tools / "json/LICENSE.MIT", "nlohmann-json"),
            (ROOT / "build/sunshine-host-native/LICENSE", "sunshine"),
        ):
            if source.is_file():
                install(source, package / "usr/share/doc/farloom/libraries" / name / source.name)
        for directory in host_record["upstream"]["submodules"]:
            for source in (ROOT / "build/sunshine-host-native" / directory).glob("LICENSE*"):
                if source.is_file():
                    install(source, package / "usr/share/doc/farloom/sunshine" / directory / source.name)
        install(ROOT / "build/moonlight-qt-native/LICENSE", package / "usr/share/doc/farloom/moonlight/LICENSE")
        install(ROOT / "desktop/native/provenance.json", package / "usr/share/doc/farloom/moonlight/provenance.json")
        install(launcher_source, package / "usr/share/doc/farloom/moonlight/launcher.cpp")
        for source in (ROOT / "desktop/console").iterdir():
            if source.is_file() and source.suffix in (".cpp", ".h", ".pro", ".sh", ".md"):
                install(source, package / "usr/share/doc/farloom/desktop" / source.name)
        install(ROOT / "build/native-console/provenance.json", package / "usr/share/doc/farloom/desktop/provenance.json")
        input_docs = package / "usr/share/doc/farloom/inputmethod"
        install(input_root / "provenance.json", input_docs / "provenance.json")
        install(input_archive, input_docs / input_archive.name)
        for source in input_sources.iterdir():
            if source.is_file() and source.suffix in (".py", ".json", ".md", ".cpp", ".pro"):
                install(source, input_docs / source.name)
        for license_record in input_record["licenses"]:
            source = input_root / license_record["path"]
            if not source.resolve().is_relative_to(input_root.resolve()) or digest(source) != license_record["sha256"]:
                raise ValueError("Input method license differs from provenance")
            install(source, input_docs / "licenses" / source.name)
        for name in ("PAIR-AND-CONNECT.md",):
            if (ROOT / "docs" / name).is_file():
                install(ROOT / "docs" / name, package / "usr/share/doc/farloom" / name)
        install(ROOT / "desktop/native/dependencies.json", package / "usr/share/doc/farloom/runtime-dependencies.json")
        install(ROOT / "packaging/bundle-dependencies.json", package / "usr/share/doc/farloom/qml-dependencies.json")
        install(ROOT / "packaging/build-tools.json", package / "usr/share/doc/farloom/build-tools.json")
        license_root = ROOT / "build/native-deps/sysroot/usr/share/doc"
        for source in license_root.glob("*/copyright"):
            install(source, package / "usr/share/doc/farloom/libraries" / source.parent.name / "copyright")
        for source in (qml_root / "usr/share/doc").glob("*/copyright"):
            install(source, package / "usr/share/doc/farloom/libraries" / source.parent.name / "copyright")
        rules = package / "usr/lib/udev/rules.d/60-farloom.rules"
        rules.parent.mkdir(parents=True, exist_ok=True)
        rules.write_text('KERNEL=="uinput", SUBSYSTEM=="misc", OPTIONS+="static_node=uinput", TAG+="uaccess"\n')
        modules = package / "usr/lib/modules-load.d/farloom.conf"
        modules.parent.mkdir(parents=True)
        modules.write_text("uinput\n")
        control = package / "DEBIAN"
        control.mkdir()
        deps = ("util-linux, iproute2, x11-xserver-utils, "
                "avahi-daemon, avahi-utils, libc6 (>= 2.35), libstdc++6, libgcc-s1, libcurl4, libcap2, "
                "libminiupnpc17, libnuma1, libdrm2, libevdev2, libvulkan1, libgbm1, libva2, libva-drm2, "
                "libva-x11-2, libva-wayland2, libvdpau1, libwayland-client0, libpipewire-0.3-0, libpulse0, "
                "libx11-6, libxtst6, libxss1, libgl1, libegl1, libopengl0, libglib2.0-0, libicu70, "
                "libfontconfig1, libfreetype6, libharfbuzz0b, libmd4c0, libpcre2-16-0, libxkbcommon-x11-0, "
                "libqt6gui6, libqt6quickcontrols2-6, libsdl2-ttf-2.0-0, libavcodec58, libswscale5")
        (control / "control").write_text(
            f"Package: farloom\nVersion: {VERSION}\nArchitecture: amd64\nSection: net\nPriority: optional\n"
            "Maintainer: FarLoom project <maintainers@farloom.invalid>\n"
            "Conflicts: sunshine\nReplaces: sunshine\n"
            f"Depends: {deps}\n"
            "Description: FarLoom integrated desktop with native host and client\n"
            " Bundled media components, automatic local initialization and device pairing.\n")
        (control / "postinst").write_text(
            "#!/bin/sh\nset -e\n"
            'if [ "$1" = configure ]; then\n'
            "  modprobe uinput || true\n"
            "  udevadm control --reload-rules || true\n"
            "  udevadm trigger --action=change --subsystem-match=misc --sysname-match=uinput || true\n"
            "fi\n")
        (control / "postinst").chmod(0o755)
        epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "1795046400"))
        for path in sorted(package.rglob("*"), reverse=True):
            os.utime(path, (epoch, epoch), follow_symlinks=False)
        os.utime(package, (epoch, epoch))
        subprocess.run(["dpkg-deb", "--root-owner-group", "-Zxz", "-z6", "--build", package, destination / NAME],
                       env=dict(os.environ, SOURCE_DATE_EPOCH=str(epoch)), check=True)
        (destination / (NAME + ".sha256")).write_text(digest(destination / NAME) + "  " + NAME + "\n")
        print(destination / NAME)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, nargs="?", default=ROOT / "dist")
    build(parser.parse_args().destination.resolve())
