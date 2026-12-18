#!/usr/bin/env python3
"""Restore only a selected Proton's sealed WineBus driver before Wine starts.

The source build installs its matching driver under files/share/wolf-scepad.
Never download binaries, change a different Proton, or replace a tool in use.
"""
import os
from pathlib import Path
import shutil
import sys
import tempfile

MARKER = b'Sony controller input is now active on container'


def in_use(proton, proc=Path('/proc')):
    for process in proc.iterdir():
        if not process.name.isdigit():
            continue
        try:
            executable = (process / 'exe').resolve(strict=True)
            if executable.is_relative_to(proton / 'files') and 'wineserver' in executable.name:
                return True
        except (OSError, RuntimeError):
            continue
    return False


def restore(proton, busy=in_use):
    proton = proton.resolve()
    changes = []
    for arch in ('x86_64', 'i386'):
        golden = proton / 'files/share/wolf-scepad/winebus' / arch / 'winebus.sys'
        live = proton / 'files/lib/wine' / (arch + '-windows') / 'winebus.sys'
        if not golden.is_file():
            continue  # An unmodified Proton has no Wolf seal: leave it alone.
        expected = golden.read_bytes()
        if MARKER not in expected:
            raise RuntimeError(f'invalid sealed WineBus driver: {golden}')
        if live.is_file() and live.read_bytes() == expected:
            continue
        changes.append((golden, live))
    if changes and busy(proton):
        raise RuntimeError('patched WineBus differs, but this Proton is in use; close its games before repair')
    for golden, live in changes:
        if live.is_file():
            backup = live.with_name(live.name + '.before-wolf-integrity-repair')
            if not backup.exists():
                shutil.copy2(live, backup)
        with tempfile.NamedTemporaryFile(dir=live.parent, prefix='.wolf-winebus-', delete=False) as temp:
            staged = Path(temp.name)
        try:
            shutil.copy2(golden, staged)
            os.replace(staged, live)  # Do not truncate a binary through a prefix symlink.
        finally:
            staged.unlink(missing_ok=True)
        print(f'[wolf-scepad] restored patched WineBus: {live}', file=sys.stderr)
    return len(changes)


def main(args):
    for arg in args:
        candidate = Path(arg)
        if candidate.name == 'proton' and candidate.is_file():
            restore(candidate.resolve().parent)
            break


if __name__ == '__main__':
    try:
        main(sys.argv[1:])
    except (OSError, RuntimeError) as error:
        print(f'[wolf-scepad] {error}', file=sys.stderr)
        sys.exit(1)
