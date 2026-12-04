"""Verify a signed FarLoom APK against independently supplied release-input and certificate pins."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import zipfile


def sha(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for chunk in iter(lambda: source.read(1 << 20), b''):
            digest.update(chunk)
    return digest.hexdigest()


def entries(archive):
    names = set()
    for info in archive.infolist():
        if info.filename != info.orig_filename or info.filename in names:
            raise ValueError('Ambiguous ZIP entry: ' + info.orig_filename)
        names.add(info.filename)
    return names


def compare_payload(unsigned, signed):
    with zipfile.ZipFile(unsigned) as original, zipfile.ZipFile(signed) as candidate:
        before, after = entries(original), entries(candidate)
        added = after - before
        signatures = [name for name in added if re.fullmatch(r'META-INF/[A-Z0-9_-]{1,8}\.SF', name)]
        if not before <= after or len(signatures) != 1:
            raise ValueError('Missing payload or ambiguous v1 signature metadata')
        signature = signatures[0]
        prefix = signature[:-2]
        if not any(added == {'META-INF/MANIFEST.MF', signature, prefix + extension}
                   for extension in ('RSA', 'DSA', 'EC')):
            raise ValueError('Unexpected signed APK additions')
        result = {}
        for name in sorted(before):
            if original.getinfo(name).file_size != candidate.getinfo(name).file_size:
                raise ValueError('Changed ZIP entry size: ' + name)
            digest = hashlib.sha256()
            with original.open(name) as source, candidate.open(name) as output:
                while True:
                    chunk = source.read(1 << 18)
                    if output.read(1 << 18) != chunk:
                        raise ValueError('Changed ZIP entry bytes: ' + name)
                    if not chunk:
                        break
                    digest.update(chunk)
            result[name] = digest.hexdigest()
    return {'original_entries_sha256': result, 'v1_added': sorted(added)}


def signature_result(text, expected, schemes):
    lines = text.splitlines()
    required = {'v1': 'Verified using v1 scheme (JAR signing): true',
                'v2': 'Verified using v2 scheme (APK Signature Scheme v2): true'}
    if (lines.count('Verifies') != 1 or [line for line in lines if line.startswith('Number of signers:')] != ['Number of signers: 1']
            or re.findall(r'^Signer #\d+ certificate SHA-256 digest: (.+)$', text, re.M) != [expected]
            or any(lines.count(required[scheme]) != 1 for scheme in schemes)):
        raise ValueError('Signature scheme, signer count or certificate differs from policy')
    return {'certificate_sha256': expected,
            'verified_schemes': [scheme for scheme, line in required.items() if lines.count(line) == 1],
            'warnings': sorted(line for line in lines if line.startswith('WARNING:'))}


def verify(unsigned, signed, unsigned_sha, certificate_sha, tools, java):
    if not all(re.fullmatch('[0-9a-f]{64}', digest) for digest in (unsigned_sha, certificate_sha)):
        raise ValueError('Two external lowercase SHA-256 pins are required')
    if sha(unsigned) != unsigned_sha:
        raise ValueError('Reviewed unsigned APK digest mismatch')
    signed_sha = sha(signed)
    payload = compare_payload(unsigned, signed)
    jar = tools / 'lib/apksigner.jar'
    signatures = {}
    # Verify the declared SDK range, then test both signing schemes independently.
    # The Tauri variant starts at API 24, so its default check does not use v1.
    for label, options, schemes in (('manifest_sdk_range', [], ()),
                                     ('api23_v1', ['--min-sdk-version', '23', '--max-sdk-version', '23'], ('v1',)),
                                     ('api24_v2', ['--min-sdk-version', '24', '--max-sdk-version', '24'], ('v2',))):
        verified = subprocess.run([java, '-jar', jar, 'verify', '--verbose', '--print-certs', *options, signed],
                                  capture_output=True, check=True, text=True, timeout=60)
        signatures[label] = signature_result(verified.stdout + '\n' + verified.stderr, certificate_sha, schemes)
    subprocess.run([tools / 'zipalign', '-c', '-P', '16', '4', signed], check=True, timeout=30)
    manifest = subprocess.check_output([tools / 'aapt', 'dump', 'badging', signed], text=True, timeout=30).splitlines()
    identity, = [line for line in manifest if line.startswith('package:')]
    if not identity.startswith("package: name='dev.farloom.android.unofficial' ") or 'application-debuggable' in manifest:
        raise ValueError('Not the non-debuggable FarLoom release variant')
    if sha(signed) != signed_sha or sha(unsigned) != unsigned_sha:
        raise ValueError('Inputs changed during verification')
    workbench = {}
    original_entries = payload['original_entries_sha256']
    html = original_entries.get('assets/workbench/index.html')
    notices = original_entries.get('assets/workbench/THIRD-PARTY-NOTICES.txt')
    if html is not None or notices is not None:
        if html is None or notices is None:
            raise ValueError('Incomplete workbench payload or notices')
        workbench = dict(workbench_sha256=html, workbench_notices_sha256=notices)
    return {'unsigned_sha256': unsigned_sha, 'signed_sha256': signed_sha, 'signed_bytes': signed.stat().st_size,
            'signatures': signatures, 'package': identity, 'debuggable': False, 'zipalign_page_kib': 16,
            'tools_sha256': {path.name: sha(path) for path in (jar, tools / 'aapt', tools / 'zipalign')}, **workbench, **payload}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('unsigned', type=Path)
    parser.add_argument('signed', type=Path)
    parser.add_argument('--unsigned-sha256', required=True)
    parser.add_argument('--certificate-sha256', required=True)
    parser.add_argument('--build-tools', type=Path, required=True)
    parser.add_argument('--java', default='java')
    args = parser.parse_args()
    try:
        print(json.dumps(verify(args.unsigned, args.signed, args.unsigned_sha256, args.certificate_sha256,
                                args.build_tools, args.java), indent=2))
    except (ValueError, OSError, subprocess.SubprocessError, zipfile.BadZipFile) as error:
        sys.exit('Verification failed: ' + str(error))
