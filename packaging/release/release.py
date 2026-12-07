#!/usr/bin/python3
"""Prepare, validate and publish the same signed FarLoom development assets."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess as sp
import tempfile
import urllib.request

REPO = "LHX1220328779/FarLoom"
HERE = Path(__file__).resolve().parent
FIELDS = {"schema", "package", "version", "architecture", "channel", "url", "bytes", "sha256", "notes"}


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def sha(path):
    value = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def run(argv, *, data=None):
    result = sp.run(list(map(str, argv)), input=data, stdout=sp.PIPE, stderr=sp.PIPE)
    require(result.returncode == 0, f"Command failed: {argv[0]} {argv[1]}: {result.stderr.decode(errors='replace')[:2000]}")
    return result.stdout


def js(path, value):
    Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2, sort_keys=True) + "\n")


def signature(message, destination, public):
    config = Path(os.environ.get("XDG_CONFIG_HOME", str(Path.home() / ".config")))
    key = config / "farloom-release/desktop-ed25519.pem"
    info = key.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_uid == os.getuid() and info.st_nlink == 1 and
            stat.S_IMODE(info.st_mode) == 0o600, "Signing key must be a private regular 0600 user file")
    require(stat.S_IMODE(key.parent.lstat().st_mode) == 0o700 and not key.parent.is_symlink(), "Signing directory must be private")
    exported = run(["openssl", "pkey", "-in", key, "-pubout"])
    require(exported == Path(public).read_bytes(), "Signing identity differs from embedded public key")
    run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", message, "-out", destination])
    verify_signature(message, destination, public)


def verify_signature(message, sig, public):
    require(Path(sig).stat().st_size == 64, "Ed25519 signature must have 64 raw bytes")
    run(["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-inkey", public, "-in", message, "-sigfile", sig])


def package_fields(path):
    fields = {}
    for name in ("Package", "Version", "Architecture"):
        fields[name.lower()] = run(["dpkg-deb", "--field", path, name]).decode().strip()
    return fields


def verify(directory, trusted_public=None):
    directory = Path(directory).resolve()
    public = Path(trusted_public) if trusted_public else directory / "desktop-update.pub.pem"
    verify_signature(directory / "desktop-update.json", directory / "desktop-update.json.sig", public)
    verify_signature(directory / "SHA256SUMS", directory / "SHA256SUMS.sig", public)
    manifest = json.loads((directory / "desktop-update.json").read_bytes())
    require(set(manifest) == FIELDS, "Unexpected signed manifest fields")
    require(manifest["schema"] == 1 and manifest["package"] == "farloom" and manifest["architecture"] == "amd64" and
            manifest["channel"] == "development", "Unexpected target or channel")
    version = manifest["version"]
    match = re.fullmatch(r"0\.1\.0-4~dev([0-9]+)", version)
    require(match, "Unsupported development version")
    tag = "desktop-dev" + match[1]
    filename = f"farloom_{version.replace('~', '.')}_amd64.deb"
    require(manifest["url"] == f"https://github.com/{REPO}/releases/download/{tag}/{filename}", "Release URL does not match version/tag")
    expected = {}
    for line in (directory / "SHA256SUMS").read_text().splitlines():
        digest, name = line.split("  ", 1)
        require(re.fullmatch(r"[0-9a-f]{64}", digest) and Path(name).name == name and not name.startswith("."), "Invalid asset checksum entry")
        path = directory / name
        require(path.is_file() and not path.is_symlink() and sha(path) == digest, f"Asset checksum mismatch: {name}")
        require(name not in expected, "Duplicate asset checksum")
        expected[name] = digest
    mandatory = {filename, "desktop-update.json", "desktop-update.json.sig", "desktop-update.pub.pem",
                 "RELEASE-NOTES.md", "deploy.sh", "fetch-release.sh", f"farloom-{tag}-source.tar.xz", f"farloom-{tag}-licenses.tar.xz"}
    require(mandatory <= expected.keys(), "Missing release assets")
    fields = package_fields(directory / filename)
    require(fields == {"package": "farloom", "version": version, "architecture": "amd64"}, "Debian metadata mismatch")
    require(sha(directory / filename) == manifest["sha256"] and (directory / filename).stat().st_size == manifest["bytes"], "Signed package identity mismatch")
    assets = {name: {"sha256": digest, "bytes": (directory / name).stat().st_size} for name, digest in expected.items()}
    for name in ("SHA256SUMS", "SHA256SUMS.sig"):
        assets[name] = {"sha256": sha(directory / name), "bytes": (directory / name).stat().st_size}
    return {"repository": REPO, "tag": tag, "version": version, "prerelease": True, "make_latest": False,
            "assets": assets, "manifest": manifest}


def prepare(args):
    require(not args.output.exists(), "Use a new immutable release asset directory")
    fields = package_fields(args.deb)
    require(fields == {"package": "farloom", "version": args.version, "architecture": "amd64"}, "Input package identity mismatch")
    match = re.fullmatch(r"0\.1\.0-4~dev([0-9]+)", args.version)
    require(match, "Unsupported release version")
    tag = "desktop-dev" + match[1]
    args.output.mkdir(parents=True)
    filename = f"farloom_{args.version.replace('~', '.')}_amd64.deb"
    shutil.copyfile(args.deb, args.output / filename)
    inputs = {"desktop-update.pub.pem": args.public_key, "RELEASE-NOTES.md": args.notes,
              "deploy.sh": args.deploy, "fetch-release.sh": args.fetch,
              f"farloom-{tag}-source.tar.xz": args.sources, f"farloom-{tag}-licenses.tar.xz": args.licenses}
    if args.first_install:
        inputs["first-install.sh"] = args.first_install
    inputs["release-tool.py"] = Path(__file__).resolve()
    for name, source in inputs.items():
        shutil.copyfile(source, args.output / name)
        (args.output / name).chmod(0o755 if name.endswith(".sh") else 0o644)
    manifest = {"schema": 1, "package": "farloom", "version": args.version, "architecture": "amd64",
                "channel": "development", "url": f"https://github.com/{REPO}/releases/download/{tag}/{filename}",
                "bytes": args.deb.stat().st_size, "sha256": sha(args.deb), "notes": args.summary}
    js(args.output / "desktop-update.json", manifest)
    signature(args.output / "desktop-update.json", args.output / "desktop-update.json.sig", args.public_key)
    assets = sorted(p for p in args.output.iterdir() if p.is_file())
    (args.output / "SHA256SUMS").write_text("".join(f"{sha(p)}  {p.name}\n" for p in assets))
    signature(args.output / "SHA256SUMS", args.output / "SHA256SUMS.sig", args.public_key)
    result = verify(args.output, args.public_key)
    print(json.dumps({"prepared": True, "directory": str(args.output), **result}, ensure_ascii=False, indent=2))


def gh_json(*args):
    return json.loads(run(["gh", *args]))


def download(url, target):
    require(url.startswith("https://github.com/" + REPO + "/releases/download/"), "Unexpected public asset URL")
    request = urllib.request.Request(url, headers={"User-Agent": "FarLoom-release-verification"})
    with urllib.request.urlopen(request, timeout=60) as response, target.open("xb") as out:
        require(response.url.startswith("https://"), "Insecure download redirect")
        shutil.copyfileobj(response, out, 1024 * 1024)


def publish(args):
    record = verify(args.assets, args.public_key)
    require(re.fullmatch(r"[0-9a-f]{40}", args.commit), "Use the full published source commit")
    remote_commit = gh_json("api", f"repos/{REPO}/commits/{args.commit}")["sha"]
    require(remote_commit == args.commit, "Source commit is not public")
    tag = record["tag"]
    ref = gh_json("api", f"repos/{REPO}/git/ref/tags/{tag}")
    obj = ref["object"]
    if obj["type"] == "tag":
        obj = gh_json("api", f"repos/{REPO}/git/tags/{obj['sha']}")["object"]
    require(obj["type"] == "commit" and obj["sha"] == args.commit, "Existing tag is not the reviewed commit")
    plan = {**record, "source_commit": args.commit,
            "order": ["validate local signatures and payload", "create or resume draft", "upload absent assets without replacement",
                      "download and verify every draft asset", "publish prerelease", "anonymously download and verify every public asset"]}
    if not args.execute:
        print(json.dumps({"dry_run": True, **plan}, ensure_ascii=False, indent=2))
        return
    releases = gh_json("api", f"repos/{REPO}/releases?per_page=100")
    matches = [r for r in releases if r["tag_name"] == tag]
    require(len(matches) <= 1, "Duplicate release tag")
    if not matches:
        run(["gh", "release", "create", tag, "--repo", REPO, "--verify-tag", "--target", args.commit,
             "--draft", "--prerelease", "--title", f"FarLoom {args.version or record['version']} development trial",
             "--notes-file", args.assets / "RELEASE-NOTES.md"])
    # GitHub's by-tag endpoint may return 404 for drafts even to their owner.
    # The authenticated list includes drafts and provides their stable ID.
    matches = [r for r in gh_json("api", f"repos/{REPO}/releases?per_page=100") if r["tag_name"] == tag]
    require(len(matches) == 1, "Expected one existing draft/release")
    release = gh_json("api", f"repos/{REPO}/releases/{matches[0]['id']}")
    require(release["prerelease"] is True, "Development release is not marked prerelease")
    remote_assets = {a["name"]: a for a in release["assets"]}
    require(set(remote_assets) <= record["assets"].keys(), "Existing release has unreviewed assets; nothing overwritten")
    missing = [name for name in record["assets"] if name not in remote_assets]
    require(release["draft"] or not missing, "Published release is incomplete; do not mutate it")
    if missing:
        run(["gh", "release", "upload", tag, "--repo", REPO, *[args.assets / name for name in missing]])
    with tempfile.TemporaryDirectory(prefix="draft-verify-", dir=args.verification_dir) as temporary:
        root = Path(temporary)
        run(["gh", "release", "download", tag, "--repo", REPO, "--dir", root])
        require({p.name for p in root.iterdir()} == record["assets"].keys(), "Uploaded asset set differs")
        for name, expected in record["assets"].items():
            require((root / name).stat().st_size == expected["bytes"] and sha(root / name) == expected["sha256"], f"Draft asset mismatch: {name}")
    if release["draft"]:
        request = args.verification_dir / "publish-request.json"
        js(request, {"draft": False, "prerelease": True, "make_latest": "false",
                     "body": (args.assets / "RELEASE-NOTES.md").read_text()})
        run(["gh", "api", "--method", "PATCH", f"repos/{REPO}/releases/{release['id']}", "--input", request])
    published = gh_json("api", f"repos/{REPO}/releases/tags/{tag}")
    require(not published["draft"] and published["prerelease"] and published["published_at"], "Release is not publicly published")
    downloaded = args.verification_dir / "public-downloads"
    downloaded.mkdir(exist_ok=True)
    checks = {}
    for name, expected in record["assets"].items():
        url = f"https://github.com/{REPO}/releases/download/{tag}/{name}"
        destination = downloaded / name
        if destination.exists():
            require(destination.stat().st_size == expected["bytes"] and sha(destination) == expected["sha256"],
                    f"Previous public download is incomplete or differs: {name}; preserve it before retry")
        else:
            download(url, destination)
        require(sha(downloaded / name) == expected["sha256"] and (downloaded / name).stat().st_size == expected["bytes"], f"Public asset mismatch: {name}")
        checks[name] = {**expected, "url": url, "anonymous_download_verified": True}
    verify(downloaded, args.public_key)
    receipt = {"repository": REPO, "tag": tag, "source_commit": args.commit, "release_id": published["id"],
               "published_at": published["published_at"], "prerelease": True, "assets": checks}
    js(args.verification_dir / "published.json", receipt)
    print(json.dumps(receipt, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("prepare")
    for option in ("deb", "sources", "licenses", "notes", "deploy", "fetch", "public-key", "output"):
        p.add_argument("--" + option, type=Path, required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--summary", required=True)
    p.add_argument("--first-install", type=Path)
    p = commands.add_parser("verify")
    p.add_argument("assets", type=Path)
    p.add_argument("--public-key", type=Path)
    p = commands.add_parser("publish")
    p.add_argument("assets", type=Path)
    p.add_argument("--public-key", type=Path, required=True)
    p.add_argument("--commit", required=True)
    p.add_argument("--version")
    p.add_argument("--verification-dir", type=Path, required=True)
    p.add_argument("--execute", action="store_true", help="Without this flag only inspect and print the plan")
    args = parser.parse_args()
    if args.command == "prepare":
        prepare(args)
    elif args.command == "verify":
        print(json.dumps(verify(args.assets, args.public_key), ensure_ascii=False, indent=2))
    else:
        args.verification_dir.mkdir(parents=True, exist_ok=True)
        publish(args)
