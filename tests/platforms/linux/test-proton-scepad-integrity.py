#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('integrity', ROOT / 'docker/proton-scepad-integrity.py')
integrity = importlib.util.module_from_spec(spec)
spec.loader.exec_module(integrity)


class IntegrityTests(unittest.TestCase):
    def test_unsealed_proton_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.assertEqual(integrity.restore(root), 0)
            self.assertEqual(list(root.iterdir()), [])

    def test_restores_both_architectures_and_keeps_backup(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for arch in ('x86_64', 'i386'):
                golden = root / 'files/share/wolf-scepad/winebus' / arch / 'winebus.sys'
                live = root / 'files/lib/wine' / (arch + '-windows') / 'winebus.sys'
                golden.parent.mkdir(parents=True)
                live.parent.mkdir(parents=True)
                golden.write_bytes(integrity.MARKER + arch.encode())
                live.write_bytes(b'unpatched')
            self.assertEqual(integrity.restore(root, busy=lambda _: False), 2)
            self.assertEqual(integrity.restore(root, busy=lambda _: True), 0)
            for arch in ('x86_64', 'i386'):
                live = root / 'files/lib/wine' / (arch + '-windows') / 'winebus.sys'
                self.assertIn(integrity.MARKER, live.read_bytes())
                self.assertEqual(live.with_name(live.name + '.before-wolf-integrity-repair').read_bytes(), b'unpatched')

    def test_busy_or_invalid_seal_never_overwrites(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            golden = root / 'files/share/wolf-scepad/winebus/x86_64/winebus.sys'
            live = root / 'files/lib/wine/x86_64-windows/winebus.sys'
            golden.parent.mkdir(parents=True)
            live.parent.mkdir(parents=True)
            live.write_bytes(b'keep')
            golden.write_bytes(integrity.MARKER)
            with self.assertRaisesRegex(RuntimeError, 'in use'):
                integrity.restore(root, busy=lambda _: True)
            self.assertEqual(live.read_bytes(), b'keep')
            golden.write_bytes(b'bad seal')
            with self.assertRaisesRegex(RuntimeError, 'invalid sealed'):
                integrity.restore(root, busy=lambda _: False)
            self.assertEqual(live.read_bytes(), b'keep')


if __name__ == '__main__':
    unittest.main()
