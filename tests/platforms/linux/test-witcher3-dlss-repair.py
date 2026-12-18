#!/usr/bin/env python3
"""Test repair safety without needing or redistributing the game executable."""
import hashlib
import importlib.util
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('repair', ROOT / 'scripts/repair-witcher3-dlss.py')
repair = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(repair)


class RepairTests(unittest.TestCase):
    def setUp(self):
        self.original = b'original\x75\x42abcdefgh\x74tail'
        self.patches = ((8, b'\x75\x42', b'\x90\x90'), (18, b'\x74', b'\xeb'))
        self.hash_patch = patch.object(repair, 'ORIGINAL_SHA256', hashlib.sha256(self.original).hexdigest())
        self.offset_patch = patch.object(repair, 'PATCHES', self.patches)
        self.hash_patch.start()
        self.offset_patch.start()
        self.addCleanup(self.hash_patch.stop)
        self.addCleanup(self.offset_patch.stop)

    def test_only_selected_bytes_change_and_patched_image_is_accepted(self):
        original, patched = repair.images(self.original)
        self.assertEqual(original, self.original)
        self.assertEqual(patched, b'original\x90\x90abcdefgh\xebtail')
        self.assertEqual(repair.images(patched), (original, patched))

    def test_unknown_build_or_site_rejected(self):
        for data in (b'bad', b'X' + self.original[1:], self.original.replace(b'\x75\x42', b'\x00\x00')):
            with self.assertRaises(ValueError):
                repair.images(data)

    def test_backup_dry_run_idempotence_and_restore(self):
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / 'witcher3.exe'
            exe.write_bytes(self.original)
            exe.chmod(0o755)
            def run(*options):
                with patch.object(sys, 'argv', ['repair', str(exe), *options]):
                    repair.main()
            run('--dry-run')
            self.assertEqual(list(Path(directory).iterdir()), [exe])
            run()
            backup = exe.with_name(exe.name + '.before-wolf-dlss-5.0.0.1041720')
            self.assertEqual(backup.read_bytes(), self.original)
            self.assertEqual(exe.stat().st_mode & 0o777, 0o755)
            run()
            run('--restore')
            self.assertEqual(exe.read_bytes(), self.original)
            self.assertEqual(backup.read_bytes(), self.original)
            backup.write_bytes(b'invalid backup')
            with self.assertRaises(ValueError):
                run()
            self.assertEqual(exe.read_bytes(), self.original)


if __name__ == '__main__':
    unittest.main()
