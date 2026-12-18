#!/usr/bin/env python3
"""Compile and exercise the HDR-overlay patch's actual composition policy.

This source-only check does not replace visual validation in a nested session.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
PATCH = ROOT / 'docker/patches/gamescope-wayland-hdr-overlay-composite.patch'


class HdrOverlayPolicy(unittest.TestCase):
    def test_composition_policy(self):
        compiler = shutil.which('c++')
        if not compiler:
            self.skipTest('C++ compiler unavailable')
        additions = '\n'.join(line[1:] for line in PATCH.read_text().splitlines()
                              if line.startswith('+') and not line.startswith('+++'))
        program = r'''
#include <cassert>
struct Layers { unsigned n; unsigned count() const { return n; } };
struct Frame { Layers layers; };
bool policy(bool g_bOutputHDREnabled, unsigned count, bool bNeedsFullComposite) {
    Frame frame{{count}};
    const Frame *pFrameInfo = &frame;
''' + additions + r'''
    return bNeedsFullComposite;
}
int main() {
    assert(!policy(false, 1, false));
    assert(!policy(false, 4, false));
    assert(!policy(true, 1, false));
    assert(policy(true, 2, false));
    assert(policy(true, 4, false));
    assert(policy(false, 1, true));
    assert(policy(true, 1, true));
}
'''
        with tempfile.TemporaryDirectory(prefix='wolf-hdr-overlay-test-') as folder:
            source = Path(folder) / 'policy.cpp'
            binary = Path(folder) / 'policy'
            source.write_text(program)
            subprocess.run([compiler, '-Wall', '-Wextra', '-Werror',
                            str(source), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_patch_is_in_image_build(self):
        dockerfile = (ROOT / 'docker/kde-hdr.Dockerfile').read_text()
        self.assertIn('wayland-hdr-overlay-composite', dockerfile)


if __name__ == '__main__':
    unittest.main()
