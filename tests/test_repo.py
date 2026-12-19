# -*- coding: utf-8 -*-
"""Python unit tests for repository hygiene, installers, and native MIT compliance."""

from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

import verify_repo  # noqa: E402


class RepoQualityAndSafetyTests(unittest.TestCase):
    def test_verify_repo_passes(self) -> None:
        errors = verify_repo.run_all_checks()
        self.assertEqual(errors, [], f"verify_repo errors: {errors}")

    def test_installers_expose_suite_urls_and_preserve_data(self) -> None:
        ps1 = (ROOT / "install.ps1").read_text(encoding="utf-8")
        sh = (ROOT / "install.sh").read_text(encoding="utf-8")
        bat = (ROOT / "start-suite.bat").read_text(encoding="utf-8")

        for content in (ps1, sh, bat):
            self.assertIn("/?obs=1", content)
            self.assertIn("/cam?obs=1", content)
            self.assertIn("/input?obs=1", content)

        self.assertIn("data-backup", ps1)
        self.assertIn("data-backup", sh)

    def test_native_agent_uses_rawinput_without_low_level_hooks(self) -> None:
        main_cpp = (ROOT / "native" / "rawinput-agent" / "src" / "main.cpp").read_text(encoding="utf-8")
        self.assertIn("RegisterRawInputDevices", main_cpp)
        self.assertIn("RIDEV_INPUTSINK", main_cpp)
        self.assertNotIn("WH_KEYBOARD_LL", main_cpp)
        self.assertNotIn("WH_MOUSE_LL", main_cpp)
        self.assertNotIn("SetWindowsHookEx", main_cpp)

    def test_windows_native_binary_self_test_when_present(self) -> None:
        exe = ROOT / "overlay" / "bin" / "rawinput-agent.exe"
        if not exe.is_file():
            self.skipTest("rawinput-agent.exe not built yet")
        proc = subprocess.run([str(exe), "--self-test"], capture_output=True, text=True, timeout=10)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        payload = json.loads(proc.stdout.strip())
        self.assertTrue(payload.get("ok"))
        self.assertEqual(payload.get("selfTest"), "passed")

    def test_windows_native_overlay_self_test_when_present(self) -> None:
        exe = ROOT / "overlay" / "bin" / "suite-overlay.exe"
        if not exe.is_file():
            self.skipTest("suite-overlay.exe not built yet")
        proc = subprocess.run([str(exe), "--self-test"], capture_output=True, text=True, timeout=15)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        payload = json.loads(proc.stdout.strip())
        self.assertTrue(payload.get("ok"))
        self.assertEqual(payload.get("selfTest"), "passed")
        self.assertIn("composite", payload.get("modules", []))

    def test_windows_native_overlay_spout_verify_when_present(self) -> None:
        exe = ROOT / "overlay" / "bin" / "suite-overlay.exe"
        if not exe.is_file():
            self.skipTest("suite-overlay.exe not built yet")
        proc = subprocess.run(
            [str(exe), "--module", "composite", "--width", "1920", "--height", "1080", "--verify-spout"],
            capture_output=True,
            text=True,
            timeout=15,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        payload = json.loads(proc.stdout.strip())
        self.assertTrue(payload.get("ok"))
        self.assertTrue(payload.get("crossDeviceOpened"))
        self.assertTrue(payload.get("cleanedUp"))

    def test_rust_server_uses_rawinput_without_hooks_and_self_tests(self) -> None:
        raw_rs = (ROOT / "native" / "suite-server" / "src" / "rawinput.rs").read_text(encoding="utf-8")
        self.assertIn("RegisterRawInputDevices", raw_rs)
        self.assertIn("RIDEV_INPUTSINK", raw_rs)
        self.assertNotIn("WH_KEYBOARD_LL", raw_rs)
        self.assertNotIn("WH_MOUSE_LL", raw_rs)
        self.assertNotIn("SetWindowsHookEx", raw_rs)
        exe = ROOT / "overlay" / "bin" / "obs-suite-server.exe"
        if not exe.is_file():
            self.skipTest("obs-suite-server.exe not built yet")
        proc = subprocess.run([str(exe), "--self-test"], capture_output=True, text=True, timeout=10)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        payload = json.loads(proc.stdout.strip())
        self.assertTrue(payload.get("ok"))
        self.assertEqual(payload.get("selfTest"), "passed")
        self.assertEqual(payload.get("engine"), "rust-native")


if __name__ == "__main__":
    unittest.main()
