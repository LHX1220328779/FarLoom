"""Check standalone release APKs against the universal APK from the same Gradle invocation."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile


ABIS = {'arm64-v8a', 'armeabi-v7a', 'x86', 'x86_64'}


def payload(path):
    shared, libraries = {}, {}
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        if len(names) != len(set(names)) or 'classes.dex' not in names:
            raise ValueError(f'invalid APK entries: {path.name}')
        for name in names:
            if name.endswith('/'):
                continue
            if name.startswith('lib/'):
                _, abi, library = name.split('/')
                info = archive.getinfo(name)
                libraries.setdefault(abi, {})[library] = {
                    'bytes': info.file_size, 'zip_bytes': info.compress_size,
                    'sha256': hashlib.sha256(archive.read(name)).hexdigest()}
            elif name != 'AndroidManifest.xml':
                shared[name] = hashlib.sha256(archive.read(name)).hexdigest()
    return shared, libraries


def workbench_payload(shared, expected_html='', expected_notices=''):
    html = shared.get('assets/workbench/index.html')
    notices = shared.get('assets/workbench/THIRD-PARTY-NOTICES.txt')
    if expected_html or expected_notices:
        if not all(re.fullmatch('[0-9a-f]{64}', digest) for digest in (expected_html, expected_notices)):
            raise ValueError('Both workbench input digests are required')
        if html != expected_html or notices != expected_notices:
            raise ValueError('Workbench payload differs from reviewed build inputs')
        return dict(workbench_sha256=html, workbench_notices_sha256=notices)
    if any(name.startswith('assets/workbench/') for name in shared):
        raise ValueError('Unexpected workbench payload in native compatibility build')
    return {}


def verify(directory, tools, destination, source_hash, patch_hash, workbench_hash='', notices_hash=''):
    metadata = json.loads((directory / 'output-metadata.json').read_text())
    paths = {}
    for item in metadata['elements']:
        filters = item['filters']
        if filters and (len(filters) != 1 or filters[0]['filterType'] != 'ABI' or filters[0]['value'] not in ABIS):
            raise ValueError('unexpected output filter')
        abi = filters[0]['value'] if filters else 'universal'
        filename = item['outputFile']
        if Path(filename).name != filename or not filename.endswith('-unsigned.apk') or abi in paths:
            raise ValueError('unexpected APK output')
        paths[abi] = directory / filename
    if set(paths) != ABIS | {'universal'}:
        raise ValueError('incomplete ABI release set')
    universal = paths['universal']
    common, native = payload(universal)
    workbench = workbench_payload(common, workbench_hash, notices_hash)
    if set(native) != ABIS or any('libmoonlight-core.so' not in libs for libs in native.values()):
        raise ValueError('universal native payload incomplete')
    report = {}
    package = None
    for abi, path in sorted(paths.items()):
        shared, libs = (common, native) if abi == 'universal' else payload(path)
        if shared != common or libs != (native if abi == 'universal' else {abi: native[abi]}):
            raise ValueError(f'non-matching shared or native payload in {abi}')
        subprocess.run([tools / 'zipalign', '-c', '-P', '16', '4', path], check=True)
        badging = subprocess.check_output([tools / 'aapt', 'dump', 'badging', path], text=True).splitlines()
        identity, = [line for line in badging if line.startswith('package:')]
        identity = re.search(r"^package: name='dev\.farloom\.android\.unofficial' versionCode='(\d+)' versionName='([^']+)'", identity)
        if not identity or (package is not None and identity.groups() != package) or 'application-debuggable' in badging:
            raise ValueError(f'wrong release identity in {abi}')
        package = identity.groups()
        if subprocess.run([tools / 'apksigner', 'verify', path], capture_output=True).returncode == 0:
            raise ValueError(f'unexpected signed release in {abi}')
        if abi != 'universal' and path.stat().st_size > universal.stat().st_size * .65:
            raise ValueError(f'single-ABI APK exceeds 65% of universal size: {abi}')
        report[abi] = dict(file=path.name, bytes=path.stat().st_size, sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                           libraries=libs)
    destination.mkdir(parents=True, exist_ok=False)
    for path in paths.values():
        shutil.copyfile(path, destination / path.name)
    (destination / 'provenance.json').write_text(json.dumps(dict(
        variant='nonRootRelease', signed=False, source_tree_sha256=source_hash, patch_sha256=patch_hash,
        version_code=package[0], version_name=package[1], outputs=report, **workbench), indent=2) + '\n')
    for abi, row in report.items():
        print(f"{abi}: {row['bytes']:,} bytes")


if __name__ == '__main__':
    if len(sys.argv) not in (6, 8):
        sys.exit('Usage: abi_apks.py APK_DIRECTORY BUILD_TOOLS NEW_OUTPUT SOURCE_SHA256 PATCH_SHA256 [WORKBENCH_SHA256 NOTICES_SHA256]')
    verify(*(Path(value) for value in sys.argv[1:4]), *sys.argv[4:])
