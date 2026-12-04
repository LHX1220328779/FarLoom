"""Restore only the nine pinned upstream Android build inputs, never signing material."""
import argparse
import hashlib
from pathlib import Path
import re
import tempfile
import urllib.request


BASE = Path(__file__).resolve().parent
UPSTREAM = 'https://raw.githubusercontent.com/moonlight-stream/moonlight-android/b48494cb96bff23d8886c4775cc4f39a1075495d/'
CORE = 'app/src/main/jni/moonlight-core'
REQUIRED = {'gradle/wrapper/gradle-wrapper.jar'} | {
    f'{CORE}/{library}/{abi}/{filename}'
    for library, filename in (('openssl', 'libcrypto.a'), ('opus', 'libopus.a'))
    for abi in ('arm64-v8a', 'armeabi-v7a', 'x86', 'x86_64')
}
LIMIT = 32 * 1024 * 1024


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--from-tree', type=Path, help='read the same files from an existing upstream checkout')
    parser.add_argument('--check', action='store_true', help='verify restored files without downloading')
    args = parser.parse_args()
    lock = {}
    for line in (BASE / 'dependencies.sha256').read_text().splitlines():
        digest, name = line.split('  ', 1)
        if name not in REQUIRED or name in lock or not re.fullmatch('[a-f0-9]{64}', digest):
            parser.error('unexpected dependency lock entry')
        lock[name] = digest
    if lock.keys() != REQUIRED:
        parser.error('incomplete dependency lock')
    root = BASE / 'source'
    for name, digest in lock.items():
        destination = root / name
        if destination.is_symlink() or root not in destination.resolve().parents:
            parser.error(f'unexpected link: {name}')
        if destination.exists():
            if destination.is_file() and destination.stat().st_size <= LIMIT and hashlib.sha256(destination.read_bytes()).hexdigest() == digest:
                continue
            parser.error(f'existing file does not match the lock: {name}')
        if args.check:
            parser.error(f'missing build dependency: {name}')
        destination.parent.mkdir(parents=True, exist_ok=True)
        stream = (args.from_tree / name).open('rb') if args.from_tree else urllib.request.urlopen(UPSTREAM + name, timeout=45)
        with stream:
            data = stream.read(LIMIT + 1)
        if len(data) > LIMIT or hashlib.sha256(data).hexdigest() != digest:
            parser.error(f'upstream SHA-256 mismatch: {name}')
        with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as temporary:
            temporary.write(data)
        Path(temporary.name).chmod(0o644)
        Path(temporary.name).replace(destination)
    print('Verified all nine pinned Android build dependencies.')


if __name__ == '__main__':
    main()
