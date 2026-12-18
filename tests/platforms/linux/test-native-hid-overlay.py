#!/usr/bin/env python3
"""Verify game-wrapper defaults without a running Steam or controller."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]


class NativeHIDOverlay(unittest.TestCase):
    def test_all_titles_and_opt_out(self):
        with tempfile.TemporaryDirectory(prefix="wolf-hid-test-") as directory:
            root = Path(directory)
            library = root / "gate.so"
            library.touch()
            wrapper = root / "wrapper.sh"
            source = (ROOT / "docker/wolf-steam-game.sh").read_text()
            wrapper.write_text(source.replace("/usr/local/lib/wolf-native-hid-overlay.so", str(library)))
            for app_id in ("3669870", "1091500", "10"):
                for setting in (None, "0"):
                    env = dict(os.environ, WOLF_KDE_STEAM_MODE="big-picture")
                    env.pop("LD_PRELOAD", None)
                    env.pop("WOLF_NATIVE_HID_OVERLAY_GATE", None)
                    if setting is not None:
                        env["WOLF_NATIVE_HID_OVERLAY_GATE"] = setting
                    result = subprocess.run(
                        ["bash", str(wrapper), "--appid", app_id, "--", "/usr/bin/env"],
                        env=env, check=True, capture_output=True, text=True)
                    values = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)
                    self.assertEqual(values["PROTON_USE_PIPEWIRE"], "0")
                    self.assertEqual(values["WINE_AUDIO_DRIVER"], "pulse")
                    if app_id == "3669870":
                        self.assertNotIn("DXVK_NVAPI_DRS_NGX_DLSS_RR_OVERRIDE_RENDER_PRESET_SELECTION", values)
                        self.assertEqual(values["DXVK_NVAPI_DRS_NGX_DLSS_RR_OVERRIDE"], "on")
                        self.assertEqual(values["DXVK_NVAPI_DRS_NGX_DLSS_SR_OVERRIDE_RENDER_PRESET_SELECTION"],
                                         "render_preset_latest")
                    if setting == "0":
                        self.assertNotIn("LD_PRELOAD", values)
                    else:
                        self.assertEqual(values["LD_PRELOAD"], str(library))
                        self.assertEqual(values["WOLF_NATIVE_HID_OVERLAY_GATE"], "1")

    def test_build_install_and_input_only_scope(self):
        dockerfile = (ROOT / "docker/kde-hdr.Dockerfile").read_text()
        self.assertIn("docker/native-hid-overlay.c", dockerfile)
        self.assertIn("/work/steam-ui/wolf-native-hid-overlay.so /usr/local/lib/", dockerfile)
        source = (ROOT / "docker/native-hid-overlay.c").read_text()
        self.assertNotIn("ssize_t write(", source)
        self.assertIn("HIDIOCGRAWINFO", source)
        self.assertIn("0x054c", source)
        self.assertIn("0x0ce6", source)


if __name__ == "__main__":
    unittest.main()
