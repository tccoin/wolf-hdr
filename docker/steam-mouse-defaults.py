#!/usr/bin/env python3
"""Set fullscreen mouse capture before Proton starts, including new prefixes."""
import os
from pathlib import Path
import re
import shutil
import sys

SECTION = r'[Software\\Wine\\X11 Driver]'


def enable_capture(path: Path) -> bool:
    if not path.is_file():
        return False
    text = path.read_text()
    start = text.find(SECTION)
    if start < 0:
        updated = text.rstrip() + '\n\n' + SECTION + '\n"GrabFullscreen"="Y"\n'
    else:
        end = text.find('\n[', start + len(SECTION))
        end = len(text) if end < 0 else end
        block = text[start:end]
        entry = re.compile(r'^"GrabFullscreen"=.*$', re.M)
        if entry.search(block):
            block = entry.sub('"GrabFullscreen"="Y"', block)
        else:
            line_end = block.find('\n')
            block = block[:line_end + 1] + '"GrabFullscreen"="Y"\n' + block[line_end + 1:]
        updated = text[:start] + block + text[end:]
    if updated == text:
        return False
    backup = path.with_name(path.name + '.before-wolf-mouse-capture')
    if not backup.exists():
        shutil.copy2(path, backup)
    # Preserve the inode and permissions of Wine's prefix/template registry.
    path.write_text(updated)
    return True


def main():
    if os.environ.get('WOLF_STEAM_GRAB_FULLSCREEN', '1') == '0':
        return
    paths = set()
    compat = os.environ.get('STEAM_COMPAT_DATA_PATH')
    if compat:
        paths.add(Path(compat) / 'pfx/user.reg')
    # Steam's launch command includes the selected Proton script, including
    # when it is nested inside a Steam Linux Runtime entry point.
    for arg in sys.argv[1:]:
        tool = Path(arg)
        if tool.name == 'proton' and tool.is_file():
            for root in (tool.parent / 'files', tool.parent / 'dist'):
                paths.add(root / 'share/default_pfx/user.reg')
    # Wine owns registry persistence while a prefix is live. Never edit its
    # on-disk registry behind a running wineserver (including duplicate Play).
    active = set()
    for process in Path('/proc').glob('[0-9]*/comm'):
        try:
            if not process.read_text().strip().startswith('wineserver'):
                continue
            env = (process.parent / 'environ').read_bytes().split(b'\0')
            for item in env:
                if item.startswith(b'WINEPREFIX='):
                    active.add(Path(os.fsdecode(item.split(b'=', 1)[1])).resolve())
        except (OSError, ValueError):
            continue
    for path in paths:
        try:
            if path.parent.resolve() not in active:
                enable_capture(path)
        except (OSError, UnicodeError) as error:
            print(f'Wolf mouse default: could not update {path}: {error}', file=sys.stderr)


if __name__ == '__main__':
    main()
