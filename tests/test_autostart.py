import pathlib
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]


class AutoStartScriptsTests(unittest.TestCase):
    def test_hidden_vbs_launcher_exists_and_hides_console(self) -> None:
        vbs = ROOT / "scripts" / "start-suite-hidden.vbs"
        self.assertTrue(vbs.is_file(), "scripts/start-suite-hidden.vbs must exist")
        txt = vbs.read_text(encoding="utf-8")
        self.assertIn("overlay\\server.mjs", txt)
        self.assertIn("node.exe", txt)
        self.assertIn(", 0, True", txt)
        self.assertNotIn("cmd.exe", txt.lower())

    def test_install_autostart_ps1_registers_interactive_unlimited_task(self) -> None:
        ps1 = ROOT / "scripts" / "install-autostart.ps1"
        self.assertTrue(ps1.is_file(), "scripts/install-autostart.ps1 must exist")
        txt = ps1.read_text(encoding="utf-8")
        for token in (
            "[switch]$Uninstall",
            "[switch]$NoStart",
            "[switch]$StartNow",
            "OBS-Streamer-Suite",
            "New-ScheduledTaskTrigger -AtLogOn",
            "-LogonType Interactive",
            "[TimeSpan]::Zero",
            "IgnoreNew",
            "start-suite-hidden.vbs",
            "//B //Nologo",
        ):
            self.assertIn(token, txt)

    def test_installer_documents_autostart_script(self) -> None:
        install_ps1 = ROOT / "install.ps1"
        txt = install_ps1.read_text(encoding="utf-8")
        self.assertIn("scripts\\install-autostart.ps1", txt)


if __name__ == "__main__":
    unittest.main()
