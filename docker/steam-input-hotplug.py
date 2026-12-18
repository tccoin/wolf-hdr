#!/usr/bin/env python3
"""Publish only uinput gamepads proven to belong to this runner's Steam.

Host udev cannot create nodes in Docker's private /dev. Duplicate Steam's
uinput fd with pidfd_getfd and query UI_GET_SYSNAME: never admit every host
joystick, or match a global VID/PID shared by other lobbies.
"""
import argparse
import base64
import ctypes
import fcntl
import os
from pathlib import Path
import re
import signal
import stat
import subprocess
import sys
import time

SYS_PIDFD_GETFD = 438  # Linux x86_64 and aarch64
UI_GET_SYSNAME = 0x8080552C  # _IOC(READ, 'U', 44, 128)
LIBC = ctypes.CDLL(None, use_errno=True)


def input_for_fd(pid, number):
    pidfd = os.pidfd_open(pid)
    try:
        duplicate = LIBC.syscall(SYS_PIDFD_GETFD, pidfd, number, 0)
        if duplicate < 0:
            error = ctypes.get_errno()
            raise OSError(error, os.strerror(error))
        try:
            name = bytearray(128)
            fcntl.ioctl(duplicate, UI_GET_SYSNAME, name, True)
            value = name.split(b'\0', 1)[0].decode('ascii')
            if not re.fullmatch(r'input[0-9]+', value):
                raise ValueError('invalid uinput sysname')
            return value
        finally:
            os.close(duplicate)
    finally:
        os.close(pidfd)


def owned_inputs(proc=Path('/proc')):
    result = set()
    for process in proc.glob('[0-9]*'):
        try:
            if (process / 'comm').read_text().strip() != 'steam':
                continue
            for descriptor in (process / 'fd').iterdir():
                try:
                    if os.readlink(descriptor) != '/dev/uinput':
                        continue
                    result.add(input_for_fd(int(process.name), int(descriptor.name)))
                except (FileNotFoundError, ProcessLookupError, ValueError):
                    continue
        except (FileNotFoundError, ProcessLookupError):
            continue
    return result


def gamepad_nodes(parent):
    # UI_GET_SYSNAME identifies an exact device owned by a Steam fd. Restrict
    # it further to virtual input gamepads (never keyboards or host HID).
    if not parent.is_dir() or not list(parent.glob('js[0-9]*')):
        return []
    return [node for node in parent.iterdir()
            if re.fullmatch(r'(event|js)[0-9]+', node.name) and (node / 'dev').is_file()]


class Publisher:
    def __init__(self, sys_input=Path('/sys/devices/virtual/input'),
                 dev_input=Path('/dev/input'), database=Path('/run/udev/data'),
                 notify=None, uid=1000, gid=1000):
        self.sys_input, self.dev_input, self.database = sys_input, dev_input, database
        self.notify = notify or self.send
        self.uid, self.gid = uid, gid
        self.tracked = {}

    @staticmethod
    def send(properties):
        message = '\0'.join(f'{key}={value}' for key, value in properties.items()) + '\0'
        subprocess.run(['/usr/bin/fake-udev', '-m', base64.b64encode(message.encode()).decode()],
                       check=True, stdout=subprocess.DEVNULL)

    def reconcile(self, owners):
        wanted = {}
        for owner in owners:
            if not re.fullmatch(r'input[0-9]+', owner):
                continue
            for node in gamepad_nodes(self.sys_input / owner):
                major, minor = map(int, (node / 'dev').read_text().strip().split(':'))
                if major == 13:
                    wanted[node.name] = (owner, major, minor)
        for name, (identity, inode, properties, db_created) in list(self.tracked.items()):
            path = self.dev_input / name
            if wanted.get(name) == identity:
                try:
                    if path.lstat().st_ino == inode:
                        continue
                except FileNotFoundError:
                    pass  # Repair a node removed by a sandbox /dev refresh.
            try:
                if path.lstat().st_ino == inode:
                    self.notify(dict(properties, ACTION='remove'))
                    path.unlink()
                    if db_created:
                        (self.database / f'c{identity[1]}:{identity[2]}').unlink(missing_ok=True)
            except FileNotFoundError:
                pass
            del self.tracked[name]
        for name, identity in wanted.items():
            if name in self.tracked:
                continue
            owner, major, minor = identity
            path = self.dev_input / name
            db_path = self.database / f'c{major}:{minor}'
            # Never overwrite a node supplied by Wolf or another manager.
            if path.exists() or path.is_symlink():
                if not path.is_symlink() and db_path.is_file():
                    existing = path.lstat()
                    marker = f'E:WOLF_STEAM_UINPUT_OWNER={owner}\n'
                    if (stat.S_ISCHR(existing.st_mode) and existing.st_rdev == os.makedev(major, minor)
                            and marker in db_path.read_text()):
                        # A publisher restart must retain hot-unplug cleanup.
                        properties = dict(ACTION='add', DEVNAME=str(path),
                                          DEVPATH=f'/devices/virtual/input/{owner}/{name}',
                                          SUBSYSTEM='input', MAJOR=str(major), MINOR=str(minor),
                                          ID_INPUT='1', ID_INPUT_JOYSTICK='1',
                                          WOLF_STEAM_UINPUT_OWNER=owner)
                        self.tracked[name] = (identity, existing.st_ino, properties, True)
                        print(f'[steam-input-hotplug] adopted Steam-owned {owner}/{name}', flush=True)
                continue
            self.dev_input.mkdir(parents=True, exist_ok=True)
            os.mknod(path, stat.S_IFCHR | 0o660, os.makedev(major, minor))
            os.chmod(path, 0o660)
            os.chown(path, self.uid, self.gid)
            properties = dict(ACTION='add', DEVNAME=str(path),
                              DEVPATH=f'/devices/virtual/input/{owner}/{name}',
                              SUBSYSTEM='input', MAJOR=str(major), MINOR=str(minor),
                              ID_INPUT='1', ID_INPUT_JOYSTICK='1',
                              WOLF_STEAM_UINPUT_OWNER=owner)
            self.database.mkdir(parents=True, exist_ok=True)
            db_created = not db_path.exists()
            if db_created:
                db_path.write_text('I:1\n' + ''.join(f'E:{k}={v}\n' for k, v in properties.items()))
            try:
                self.notify(properties)
            except (OSError, subprocess.CalledProcessError):
                path.unlink(missing_ok=True)
                if db_created:
                    db_path.unlink(missing_ok=True)
                raise  # Retry discovery/notification on the next pass.
            self.tracked[name] = (identity, path.lstat().st_ino, properties, db_created)
            print(f'[steam-input-hotplug] published Steam-owned {owner}/{name}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--once', action='store_true')
    parser.add_argument('--uid', type=int, default=1000)
    parser.add_argument('--gid', type=int, default=1000)
    args = parser.parse_args()
    lock = open('/run/wolf-steam-input-hotplug.lock', 'a')
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        return
    publisher = Publisher(uid=args.uid, gid=args.gid)
    running = True

    def stop(*_):
        nonlocal running
        running = False

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    last_error = None
    while running:
        try:
            publisher.reconcile(owned_inputs())
            last_error = None
        except (OSError, subprocess.CalledProcessError) as error:
            if str(error) != last_error:
                print(f'[steam-input-hotplug] {error}', file=sys.stderr, flush=True)
                last_error = str(error)
        if args.once:
            break
        time.sleep(1)


if __name__ == '__main__':
    main()
