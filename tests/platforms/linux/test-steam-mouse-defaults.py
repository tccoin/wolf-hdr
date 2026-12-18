import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('mouse_defaults', ROOT / 'docker/steam-mouse-defaults.py')
mouse = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mouse)


class MouseDefaults(unittest.TestCase):
    def test_missing_section_and_idempotence(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'user.reg'
            original = 'WINE REGISTRY Version 2\n\n[Software\\\\Other]\n"Keep"="yes"\n'
            path.write_text(original)
            self.assertTrue(mouse.enable_capture(path))
            self.assertIn('"GrabFullscreen"="Y"', path.read_text())
            self.assertFalse(mouse.enable_capture(path))
            self.assertEqual(path.with_name('user.reg.before-wolf-mouse-capture').read_text(), original)

    def test_existing_section_preserves_other_keys_and_app_settings(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'user.reg'
            path.write_text(mouse.SECTION + ' 123\n#time=123\n"GrabFullscreen"="N"\n"Keep"="yes"\n'
                            '\n[Software\\\\Wine\\\\AppDefaults\\\\game.exe\\\\X11 Driver]\n"GrabFullscreen"="N"\n')
            mouse.enable_capture(path)
            result = path.read_text()
            self.assertEqual(result.count('"GrabFullscreen"="Y"'), 1)
            self.assertEqual(result.count('"GrabFullscreen"="N"'), 1)
            self.assertIn('"Keep"="yes"', result)

    def test_missing_prefix_not_created(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'pfx/user.reg'
            self.assertFalse(mouse.enable_capture(path))
            self.assertFalse(path.exists())


if __name__ == '__main__':
    unittest.main()
