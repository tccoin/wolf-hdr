#!/usr/bin/env python3
"""Reversible DLSS-only compatibility fix for Witcher 3 DX12 5.0.0.1041720.

Upstream analysis and offsets:
https://github.com/ValveSoftware/Proton/issues/607#issuecomment-5892186859
https://gist.github.com/gabrielmaialva33/33ebb2542f0513d55100b22aa2149ff5

Close the game before applying. This deliberately leaves the separate ray
tracing/platform flag untouched: exposing it needs additional vkd3d fixes.
No game binary is distributed. Unknown builds are rejected without writing.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import tempfile


ORIGINAL_SHA256 = 'c272b2c2e61f84c758e28fab69ab2915944dd1e539dbb435fae9fc67494c7e25'
PATCHES = (
    (0x1B709CB, b'\x75\x42', b'\x90\x90'),
    (0x1B759A0, b'\x74', b'\xEB'),
)


def images(data):
    original = bytearray(data)
    for offset, before, after in PATCHES:
        if data[offset:offset + len(before)] not in (before, after):
            raise ValueError('Unsupported or modified executable; nothing changed')
        original[offset:offset + len(before)] = before
    if hashlib.sha256(original).hexdigest() != ORIGINAL_SHA256:
        raise ValueError('Unsupported executable hash; nothing changed')
    patched = bytearray(original)
    for offset, _, after in PATCHES:
        patched[offset:offset + len(after)] = after
    return bytes(original), bytes(patched)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exe', type=Path, help='Path to bin/x64_dx12/witcher3.exe')
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--restore', action='store_true')
    args = parser.parse_args()
    path = args.exe.resolve(strict=True)
    data = path.read_bytes()
    original, patched = images(data)
    target = original if args.restore else patched
    if data == target:
        print('Already restored' if args.restore else 'DLSS fix already applied')
        return
    if args.dry_run:
        print('Supported build; would restore' if args.restore else 'Supported build; would apply DLSS-only fix')
        return
    backup = path.with_name(path.name + '.before-wolf-dlss-5.0.0.1041720')
    if backup.exists():
        if hashlib.sha256(backup.read_bytes()).hexdigest() != ORIGINAL_SHA256:
            raise ValueError('Existing backup does not match original; nothing changed')
    else:
        with backup.open('xb') as stream:
            stream.write(original)
            stream.flush()
            os.fsync(stream.fileno())
        shutil.copystat(path, backup)
    fd, temp_name = tempfile.mkstemp(prefix=path.name + '.wolf-', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(target)
            stream.flush()
            os.fsync(stream.fileno())
        shutil.copystat(path, temp_name)
        os.replace(temp_name, path)
    finally:
        if os.path.exists(temp_name):
            os.unlink(temp_name)
    print('Original restored' if args.restore else 'Applied DLSS-only fix; RT flag unchanged')
    print(f'Original backup: {backup}')


if __name__ == '__main__':
    main()
