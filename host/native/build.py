#!/usr/bin/python3
"""Build the pinned host with local dependencies and optional static CUDA conversion."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile
from urllib.request import Request, urlopen


RECIPE = Path(__file__).resolve().parent
ROOT = RECIPE.parents[1]


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(argv, *, cwd=None, env=None, log=None):
    subprocess.run([str(value) for value in argv], cwd=cwd, env=env, check=True,
                   stdout=log, stderr=subprocess.STDOUT if log else None)


def prepare(tools, manifest):
    archives = tools / "archives"
    archives.mkdir(parents=True, exist_ok=True)
    for record in manifest["archives"]:
        archive = archives / record["file"]
        if not archive.exists():
            partial = archive.with_name(archive.name + ".part")
            request = Request(record["url"], headers={"User-Agent": "FarLoom-native-build"})
            with urlopen(request, timeout=120) as response, partial.open("xb") as output:
                while chunk := response.read(1024 * 1024):
                    output.write(chunk)
            if sha256(partial) != record["sha256"]:
                raise ValueError("Downloaded dependency checksum mismatch: " + archive.name)
            partial.rename(archive)
        if sha256(archive) != record["sha256"]:
            raise ValueError("Dependency checksum mismatch: " + archive.name)
        destination = tools / record["destination"]
        destination.mkdir(parents=True, exist_ok=True)
        if record["extract"] == "deb":
            run(["dpkg-deb", "--extract", archive, destination])
        else:
            with tarfile.open(archive) as stream:
                for member in stream.getmembers():
                    if member.name.startswith("/") or ".." in Path(member.name).parts:
                        raise ValueError("Invalid archive member")
                stream.extractall(destination)


def relocate_pkgconfig(tools, existing):
    directory = tools / "pkgconfig"
    directory.mkdir(parents=True, exist_ok=True)
    for prefix in (existing / "sysroot/usr", tools / "sysroot/usr"):
        for source in prefix.rglob("*.pc"):
            text = source.read_text()
            text = text.replace("prefix=/usr", f"prefix={prefix}")
            text = text.replace("prefix=${pcfiledir}/../..", f"prefix={prefix}")
            text = text.replace("=/usr/", f"={prefix}/")
            text = text.replace(" -I/usr/", f" -I{prefix}/").replace(" -L/usr/", f" -L{prefix}/")
            (directory / source.name).write_text(text)
    return directory


def source_state(checkout, revisions):
    """Bind the build to each repository's diff and any newly added source files."""
    result = {}
    for directory in revisions:
        current = checkout / directory
        diff = subprocess.run(["git", "diff", "--binary", "HEAD"], cwd=current,
                              check=True, capture_output=True).stdout
        untracked = subprocess.run(["git", "ls-files", "--others", "--exclude-standard", "-z"],
                                   cwd=current, check=True, capture_output=True).stdout
        result[directory] = {
            "diff_sha256": hashlib.sha256(diff).hexdigest(),
            "new_files": {name.decode(): sha256(current / os.fsdecode(name))
                          for name in untracked.split(b"\0") if name},
        }
    return result


def verify_replay(checkout, revisions, patches):
    """Apply the exported patches to pinned archives without changing the checkout."""
    with tempfile.TemporaryDirectory(prefix="host-source-check.", dir=ROOT / "build") as temporary:
        replay = Path(temporary)
        for directory in revisions:
            destination = replay / directory
            destination.mkdir(parents=True, exist_ok=True)
            process = subprocess.Popen(["git", "archive", "HEAD"], cwd=checkout / directory,
                                       stdout=subprocess.PIPE)
            with tarfile.open(fileobj=process.stdout, mode="r|") as stream:
                stream.extractall(destination)
            if process.wait():
                raise ValueError("Could not export pinned host source")
        run(["git", "init", "--quiet", replay])
        # The authoritative dev414 export omits two upstream test-key fixtures.
        # Verify their digests before omission, preserving the recorded source set.
        omission_file = RECIPE / "source-omissions.json"
        if omission_file.exists():
            for name, record in json.loads(omission_file.read_text()).items():
                path = replay / name
                if sha256(path) != record["sha256"]:
                    raise ValueError("Source omission changed: " + name)
                path.unlink()
        for patch in patches:
            run(["git", "apply", "--check", patch], cwd=replay)
            run(["git", "apply", patch], cwd=replay)
        expected_files = set()
        for path in replay.rglob("*"):
            relative = path.relative_to(replay)
            if ".git" in relative.parts or not path.is_file():
                continue
            expected_files.add(str(relative))
            actual = checkout / relative
            if not actual.is_file() or sha256(path) != sha256(actual):
                raise ValueError("Exported host patches do not reproduce " + str(relative))
        for directory in revisions:
            changed = subprocess.run(["git", "ls-files", "--others", "--exclude-standard", "-z"],
                                     cwd=checkout / directory, check=True, capture_output=True).stdout
            for name in changed.split(b"\0"):
                if name and str(Path(directory) / os.fsdecode(name)) not in expected_files:
                    raise ValueError("Unexported host source file: " + os.fsdecode(name))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--checkout", type=Path, default=ROOT / "build/sunshine-host-native")
    parser.add_argument("--tools", type=Path, default=ROOT / "build/sunshine-host-tools")
    parser.add_argument("--existing-deps", type=Path, default=ROOT / "build/native-deps")
    parser.add_argument("--output", type=Path, default=ROOT / "build/sunshine-host-build")
    parser.add_argument("--report", type=Path, default=ROOT / "reports/host-build.json")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--prepare", action="store_true", help="Fetch/extract locked local build dependencies")
    parser.add_argument("--apply-patches", action="store_true")
    parser.add_argument("--configure-only", action="store_true")
    parser.add_argument("--bitrate-overlay", type=Path, help="Verified local NVENC SDK confirmation overlay receipt")
    parser.add_argument("--cuda-toolkit", type=Path, help="Local CUDA Toolkit prefix; build dependency only")
    parser.add_argument("--cuda-host-compiler", type=Path, default=Path("/usr/bin/g++-12"))
    parser.add_argument("--assets-dir", choices=("/usr/share/sunshine", "/usr/share/farloom/sunshine"),
                        default="/usr/share/sunshine", help="Installed assets; FarLoom packages use their own directory")
    options = parser.parse_args()
    if not 1 <= options.jobs <= 8:
        parser.error("jobs must be 1..8")
    checkout, tools = options.checkout.resolve(), options.tools.resolve()
    existing, output = options.existing_deps.resolve(), options.output.resolve()
    overlay = None
    if options.bitrate_overlay:
        overlay = json.loads(options.bitrate_overlay.read_text())
        for name, digest in overlay["installed_files"].items():
            if sha256(tools / "ffmpeg" / name) != digest:
                raise ValueError("Bitrate dependency overlay changed: " + name)
    elif (tools / "ffmpeg/include/libavcodec/farloom_bitrate.h").exists():
        raise ValueError("Confirmation header requires a verified matching dependency overlay")
    cuda = options.cuda_toolkit.resolve() if options.cuda_toolkit else None
    if cuda and not all((cuda / name).is_file() for name in
                        ("bin/nvcc", "include/cuda_runtime.h", "lib/libcudart_static.a")):
        parser.error("cuda-toolkit must contain nvcc, headers and static cudart")
    manifest = json.loads((RECIPE / "dependencies.json").read_text())
    if options.prepare:
        prepare(tools, manifest)
    for record in manifest["archives"]:
        if sha256(tools / "archives" / record["file"]) != record["sha256"]:
            raise ValueError("Dependency checksum mismatch: " + record["file"])
    if sha256(existing / "dependencies.json") != manifest["existing_development_dependencies_sha256"]:
        raise ValueError("Existing development dependency manifest changed")
    for record in json.loads((existing / "dependencies.json").read_text())["packages"]:
        if sha256(existing / "archives" / record["filename"]) != record["sha256"]:
            raise ValueError("Existing development dependency checksum mismatch")
    revisions = {"": manifest["upstream"]["commit"], **manifest["upstream"]["submodules"]}
    for directory, expected in revisions.items():
        actual = subprocess.run(["git", "-C", str(checkout / directory), "rev-parse", "HEAD"],
                                capture_output=True, text=True, check=True).stdout.strip()
        if actual != expected:
            raise ValueError("Unexpected source revision: " + directory)
    patches = sorted(RECIPE.glob("*.patch"))
    try:
        # Later patches may touch context from earlier patches, so checking each
        # patch in reverse independently cannot establish the final tree.
        verify_replay(checkout, revisions, patches)
    except ValueError:
        if not options.apply_patches:
            raise
        for patch in patches:
            reverse = subprocess.run(["git", "apply", "--reverse", "--check", str(patch)],
                                     cwd=checkout, capture_output=True)
            if reverse.returncode:
                run(["git", "apply", "--check", patch], cwd=checkout)
                run(["git", "apply", patch], cwd=checkout)
        verify_replay(checkout, revisions, patches)
    pc = relocate_pkgconfig(tools, existing)
    env = dict(os.environ, PYTHONPATH=str(tools / "sysroot/usr/lib/python3/dist-packages"),
               PKG_CONFIG_PATH=str(pc), BRANCH="farloom-development",
               BUILD_VERSION="2026.914.233613", COMMIT=manifest["upstream"]["commit"])
    cmake = tools / "cmake-3.31.6-linux-x86_64/bin/cmake"
    compiler = tools / "sysroot/usr/bin"
    prefix = str(tools / "sysroot/usr") + ";" + str(existing / "sysroot/usr")
    libraries = str(tools / "sysroot/usr/lib/x86_64-linux-gnu") + ";" + str(existing / "sysroot/usr/lib/x86_64-linux-gnu")
    arguments = [
        cmake, "-S", checkout, "-B", output, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_INSTALL_PREFIX=/usr",
        # Runtime libraries are selected by the private launcher environment.
        # Never retain build directories or empty (current-directory) entries.
        "-DCMAKE_SKIP_RPATH=ON",
        "-DCMAKE_C_COMPILER=" + str(compiler / "x86_64-linux-gnu-gcc-13"),
        "-DCMAKE_CXX_COMPILER=" + str(compiler / "x86_64-linux-gnu-g++-13"),
        "-DCMAKE_CXX_FLAGS=-isystem " + str(tools / "sysroot/usr/include/x86_64-linux-gnu"),
        # CUDA's GCC 12 host compiler contributes an implicit -L directory. Keep
        # the C++ runtime aligned with the GCC 13 compiler used for host sources.
        "-DCMAKE_EXE_LINKER_FLAGS=-L" + str(tools / "sysroot/usr/lib/gcc/x86_64-linux-gnu/13") +
        " -L" + str(tools / "sysroot/usr/lib/x86_64-linux-gnu") +
        " -L" + str(existing / "sysroot/usr/lib/x86_64-linux-gnu"),
        "-DCMAKE_PREFIX_PATH=" + prefix, "-DCMAKE_LIBRARY_PATH=" + libraries,
        "-DBUILD_DOCS=OFF", "-DBUILD_TESTS=OFF", "-DSUNSHINE_ENABLE_TRAY=OFF",
        "-DSUNSHINE_ENABLE_CUDA=" + ("ON" if cuda else "OFF"), "-DSUNSHINE_ENABLE_DRM=OFF",
        "-DSUNSHINE_ENABLE_VAAPI=ON", "-DSUNSHINE_ENABLE_VULKAN=OFF",
        "-DSUNSHINE_ENABLE_WAYLAND=OFF", "-DSUNSHINE_ENABLE_KWIN=OFF",
        "-DSUNSHINE_ENABLE_PORTAL=OFF", "-DSUNSHINE_ENABLE_X11=ON",
        "-DSUNSHINE_ASSETS_DIR=" + options.assets_dir,
        "-DSUNSHINE_PUBLISHER_NAME=FarLoom development",
        "-DGLAD_SKIP_PIP_INSTALL=ON", "-DPython_EXECUTABLE=/usr/bin/python3",
        "-DFETCHCONTENT_SOURCE_DIR_BOOST=" + str(tools / "boost-1.89.0"),
        "-DFETCHCONTENT_SOURCE_DIR_JSON=" + str(tools / "json"),
        "-DFFMPEG_PREPARED_BINARIES=" + str(tools / "ffmpeg"),
    ]
    if cuda:
        arguments += ["-DCMAKE_CUDA_COMPILER=" + str(cuda / "bin/nvcc"),
                      "-DCMAKE_CUDA_HOST_COMPILER=" + str(options.cuda_host_compiler.resolve()),
                      "-DCMAKE_CUDA_RUNTIME_LIBRARY=Static", "-DCUDA_FAIL_ON_MISSING=ON"]
    output.mkdir(parents=True, exist_ok=True)
    with (output / "configure.log").open("w") as log:
        run(arguments, cwd=checkout, env=env, log=log)
    if options.configure_only:
        print("Configured native host:", output)
        return
    before = source_state(checkout, revisions)
    with (output / "build.log").open("w") as log:
        run([cmake, "--build", output, "--parallel", options.jobs, "--target", "sunshine"],
            cwd=checkout, env=env, log=log)
    if source_state(checkout, revisions) != before:
        raise ValueError("Native sources changed during compilation; rebuild before publishing")
    commands = json.loads((output / "compile_commands.json").read_text())
    has_cuda = any(row["file"].endswith("/cuda.cu") for row in commands)
    if has_cuda != bool(cuda):
        raise ValueError("CUDA compilation does not match the requested build")
    binary = output / "sunshine"
    binary.chmod(0o755)
    if binary.stat().st_mode & 0o777 != 0o755:
        raise ValueError("Host ELF must have mode 0755")
    dynamic = subprocess.run(["readelf", "--dynamic", "--wide", str(binary)],
                             check=True, capture_output=True, text=True,
                             env=dict(os.environ, LC_ALL="C")).stdout
    needed = re.findall(r"\(NEEDED\).*Shared library: \[([^]]+)\]", dynamic)
    if not needed or any("Qt" in name for name in needed):
        raise ValueError("Empty NEEDED list or forbidden Qt dependency")
    if re.search(r"\((?:RPATH|RUNPATH)\)", dynamic):
        raise ValueError("Native host contains a forbidden RPATH or RUNPATH")
    if re.search(r"Shared library: \[libcudart", dynamic):
        raise ValueError("CUDA runtime must be linked statically")
    changed = subprocess.run(["git", "diff", "--binary", "HEAD"], cwd=checkout,
                             check=True, capture_output=True).stdout
    provenance = {
        "status": "development build; physical-device performance not implied",
        "upstream": manifest["upstream"],
        "dependencies_sha256": sha256(RECIPE / "dependencies.json"),
        "build_recipe_sha256": sha256(Path(__file__)),
        "patches": {patch.name: sha256(patch) for patch in patches},
        "source_diff_sha256": hashlib.sha256(changed).hexdigest(),
        "source_state": before,
        "sunshine_sha256": sha256(binary),
        "sunshine_mode": "0755",
        "needed": needed,
        "bitrate_dependency_overlay": overlay,
        "elf_runtime_search_path": "absent; verified with readelf --dynamic --wide",
        "cuda_compute": has_cuda,
        "cuda_runtime": "static" if has_cuda else "absent",
        "cuda_toolchain": {name: sha256(cuda / name) for name in
                           ("bin/nvcc", "include/cuda_runtime.h", "lib/libcudart_static.a")} if cuda else None,
        "capture": "X11",
        "optional_encoders": "NVENC and VAAPI detected at runtime; software fallback",
        "assets": options.assets_dir + " (same pinned upstream package)",
        "assets_dir": options.assets_dir,
        "compiler": subprocess.run([compiler / "x86_64-linux-gnu-g++-13", "--version"],
                                   check=True, capture_output=True, text=True).stdout.splitlines()[0],
        "configure_log_sha256": sha256(output / "configure.log"),
        "build_log_sha256": sha256(output / "build.log"),
    }
    serialized = json.dumps(provenance, indent=2) + "\n"
    (output / "provenance.json").write_text(serialized)
    options.report.parent.mkdir(parents=True, exist_ok=True)
    options.report.write_text(serialized)
    print("Verified native host:", binary)
    print("SHA-256:", provenance["sunshine_sha256"])


if __name__ == "__main__":
    main()
