#!/usr/bin/python3
"""Exercise only directory migration in private user/mount/PID namespaces."""
import argparse
import json
import os
from pathlib import Path
import stat
import subprocess


def mode(path):
    return stat.S_IMODE(path.stat().st_mode)


def main(args):
    args.output.mkdir(parents=True, exist_ok=False)
    subprocess.run(["sh", "-n", args.postinst], check=True)
    results = []
    for case in ("configure", "non-configure", "symlink-runtime", "symlink-bin", "missing-bin"):
        root = args.output / case
        opt = root / "opt"
        runtime = opt / "farloom"
        binary = runtime / "bin"
        binary.mkdir(parents=True)
        opt.chmod(0o755)
        runtime.chmod(0o775)
        binary.chmod(0o775)
        marker = runtime / "private-data-marker"
        marker.write_bytes(b"unchanged fixture content\n")
        marker.chmod(0o600)
        outside = opt / "unrelated"
        outside.mkdir(mode=0o777)
        outside.chmod(0o777)
        if case == "symlink-runtime":
            runtime.rename(opt / "saved-runtime")
            runtime.symlink_to("unrelated")
        elif case == "symlink-bin":
            binary.rmdir()
            binary.symlink_to("../unrelated")
        elif case == "missing-bin":
            binary.rmdir()
        command = ["bwrap", "--die-with-parent", "--unshare-user", "--uid", "0", "--gid", "0",
                   "--unshare-pid", "--unshare-net", "--ro-bind", "/", "/", "--proc", "/proc", "--tmpfs", "/tmp",
                   "--bind", str(opt.resolve()), "/opt", "--ro-bind", str(args.postinst.resolve()), "/tmp/farloom-postinst",
                   "--", "/bin/sh", "/tmp/farloom-postinst", "abort-upgrade" if case == "non-configure" else "configure"]
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        expected_success = case in ("configure", "non-configure")
        assert (result.returncode == 0) == expected_success, (case, result.stderr.decode())
        assert mode(outside) == 0o777 and mode(opt) == 0o755
        observed = {"case": case, "exit": result.returncode, "stderr": result.stderr.decode()}
        if case == "configure":
            assert mode(runtime) == mode(binary) == 0o755
            assert marker.read_bytes() == b"unchanged fixture content\n" and mode(marker) == 0o600
            again = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
            assert again.returncode == 0 and mode(runtime) == mode(binary) == 0o755
            observed["second_configure_exit"] = again.returncode
        elif case != "symlink-runtime":
            assert mode(runtime) == 0o775
            assert marker.read_bytes() == b"unchanged fixture content\n" and mode(marker) == 0o600
        else:
            assert mode(opt / "saved-runtime") == 0o775
        results.append(observed)
    record = {"cases": results, "only_private_fixture_directories_changed": True,
              "product_executed": False, "system_package_database_changed": False}
    (args.output / "result.json").write_text(json.dumps(record, indent=2) + "\n")
    print(json.dumps(record, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--postinst", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    main(parser.parse_args())
