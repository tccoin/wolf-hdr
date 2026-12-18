#!/usr/bin/env python3
"""Portable Steam UI bootstrap tests; no running Steam/profile required."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
ENTRY = ROOT / 'docker/wolf-steam-ui-runtime-entry.sh'


class SteamUIBootstrap(unittest.TestCase):
    def test_shell_syntax(self):
        for name in ('wolf-steam-ui-runtime-entry.sh', 'wolf-steam-ui-env.sh', 'wolf-kde-steam.sh'):
            subprocess.run(['bash', '-n', str(ROOT / 'docker' / name)], check=True)

    def test_stock_wrapper_is_forwarded_after_runtime(self):
        with tempfile.TemporaryDirectory(prefix='wolf-ui-test-') as directory:
            root = Path(directory)
            client = root / 'ubuntu12_64'
            runtime = root / 'steamrt64/pv-runtime/steam-runtime-steamrt'
            client.mkdir()
            runtime.mkdir(parents=True)
            real_entry = runtime / '_v2-entry-point'
            real_entry.write_text('#!/bin/bash\nprintf "%s\\n" "$STEAM_RUNTIME_STEAMRT" "$@"\n')
            real_entry.chmod(0o755)
            wrapper = client / 'steamwebhelper_sniper_wrap.sh'
            for enabled in ('0', '1'):
                env = dict(os.environ, WOLF_STEAM_UI_ALPHA_WORKAROUND=enabled)
                result = subprocess.run(['bash', str(ENTRY), '--', str(wrapper), '-argument',
                                         'argument with spaces'], env=env,
                                        check=True, capture_output=True, text=True)
                lines = result.stdout.splitlines()
                self.assertEqual(Path(lines[0]).resolve(), runtime)
                expected = ['--']
                if enabled == '1':
                    expected.append('/run/host/usr/local/bin/wolf-steam-ui-env')
                self.assertEqual(lines[1:], expected + [str(wrapper), '-argument', 'argument with spaces'])

    def test_unexpected_command_is_not_run(self):
        for args in ([], ['--'], ['/bin/false']):
            result = subprocess.run(['bash', str(ENTRY), *args], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)

    def test_scoped_driver_and_no_generic_dlsym_hook(self):
        launcher = (ROOT / 'docker/wolf-kde-steam.sh').read_text()
        self.assertNotIn('export GALLIUM_DRIVER=zink', launcher)
        shim = (ROOT / 'docker/steam-ui-glx.c').read_text()
        self.assertIn('SDL_GL_GetProcAddress', shim)
        self.assertNotIn('void *dlsym(', shim)
        self.assertIn('xcb_shm_create_segment', shim)
        self.assertIn('"--type="', shim)
        self.assertIn('glTexSubImage2D', shim)
        dockerfile = (ROOT / 'docker/kde-hdr.Dockerfile').read_text()
        self.assertIn('FROM ${KDE_BASE} AS steam-ui-build', dockerfile)
        self.assertIn('COPY --from=steam-ui-build', dockerfile)
        self.assertNotIn('remote-debugging-port', (ROOT / 'docker/wolf-steam-ui-env.sh').read_text())


if __name__ == '__main__':
    unittest.main()
