#!/usr/bin/python3
"""Validate published source bytes and tool syntax; does not run the product."""
import ast
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
record = json.loads((ROOT / "packaging/release/source-selection.json").read_text())
for name, expected in record["candidate_sources"].items():
    path = ROOT / name
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != expected:
        raise SystemExit(f"Source differs from release selection: {name}")
for script in ("packaging/fetch-release.sh", "packaging/build-desktop-source.sh", "packaging/release/deploy-dev411.sh"):
    subprocess.run(["bash", "-n", ROOT / script], check=True)
ast.parse((ROOT / "packaging/release/release.py").read_text())
public = ROOT / "packaging/release/desktop-update.pub.pem"
der = subprocess.check_output(["openssl", "pkey", "-pubin", "-in", public, "-outform", "DER"])
if hashlib.sha256(der).hexdigest() != "d8181b87131c082bd83e1c3e893dfc7da80fbf9913b23e93d45b1a1991b826a6":
    raise SystemExit("Release public key differs")
print(f"Verified {len(record['candidate_sources'])} published source files, signing public key, and script syntax; no product or binary package executed.")
