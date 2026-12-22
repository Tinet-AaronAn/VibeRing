"""Only use stubs and static checks; never install or touch a real device."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import tomllib
import unittest


ROOT = Path(__file__).resolve().parents[1]
WINDOWS = ROOT / "windows/Install.ps1"
MAC = ROOT / "macos/install.sh"


class InstallerTests(unittest.TestCase):
    def test_only_usb_dependencies_and_entry_points(self):
        project = tomllib.loads((ROOT / "pyproject.toml").read_text())["project"]
        lock = tomllib.loads((ROOT / "uv.lock").read_text(encoding="utf-8"))
        locked = next(p for p in lock["package"] if p["name"] == project["name"])
        self.assertEqual(project["version"], locked["version"])
        self.assertEqual(project["dependencies"], ["cryptography>=45,<49", "pyserial==3.5", "pillow>=11,<13"])
        for script, launcher, port in ((MAC, "WiFi.command", "/dev/cu.usbmodem101"),
                                       (WINDOWS, "WiFi.cmd", "COM3")):
            text = script.read_text(encoding="utf-8-sig")
            self.assertIn(launcher, text)
            self.assertIn(f"-m bridge pair {port}", text)
            self.assertIn(f"-m bridge wifi {port} list", text)
            self.assertNotRegex(text.lower(), r"config\.json|registry|launchctl|start-process|\.pem|"
                                r"install-hooks|serve\b|relay|voice|login|--host|lanip")
        install = WINDOWS.read_text(encoding="utf-8-sig")
        self.assertTrue(install.startswith("#Requires -Version 7.0"))
        self.assertLess(install.index("-cne 'YES'"), install.index("& $uv sync --locked"))

    @unittest.skipUnless(shutil.which("pwsh") or shutil.which("powershell.exe"), "PowerShell 未安装")
    def test_powershell_parser_only(self):
        command = """
        $errors = $null
        $null = [Management.Automation.Language.Parser]::ParseFile(
            $env:SCRIPT_TO_PARSE, [ref]$null, [ref]$errors)
        if ($errors) { $errors; exit 1 }
        """
        subprocess.run([shutil.which("pwsh") or "powershell.exe", "-NoProfile", "-NonInteractive",
                        "-Command", command], env={**os.environ, "SCRIPT_TO_PARSE": str(WINDOWS)}, check=True)


@unittest.skipUnless(os.name == "posix" and os.geteuid() != 0 and shutil.which("bash"),
                     "需要普通用户的 bash")
class MacInstallerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.repo = self.tmp / "Vibe Ring"
        self.script = self.repo / "macos/install.sh"
        self.script.parent.mkdir(parents=True)
        shutil.copyfile(MAC, self.script)
        self.bin = self.repo / ".venv/bin"
        self.bin.mkdir(parents=True)
        self.log = self.tmp / "calls"
        self.home = self.tmp / "User Name"
        self.home.mkdir()
        (self.bin / "dirname").symlink_to(shutil.which("dirname"))
        for tool in ("uname", "uv", "python3", "make"):
            stub = self.bin / tool
            stub.write_text(
                "#!/bin/sh\n"
                'if [ "${0##*/}" = uname ]; then echo Darwin; exit 0; fi\n'
                'echo "${0##*/} $*" >> "$LOG"\n'
                'if [ "$FAIL" = "${0##*/}" ]; then exit 1; fi\n'
            )
            stub.chmod(0o700)

    def invoke(self, *args, answer="YES", fail="", success=True):
        self.log.write_text("")
        result = subprocess.run(
            [shutil.which("bash"), self.script, *args], cwd=self.tmp,
            env={"HOME": str(self.home), "PATH": str(self.bin), "LOG": str(self.log), "FAIL": fail},
            input=answer + "\n", text=True, capture_output=True, timeout=5,
        )
        self.assertEqual(result.returncode == 0, success, result.stderr)
        return self.log.read_text().splitlines()

    def test_consent_and_only_sync(self):
        self.assertEqual(self.invoke(answer="no"), [])
        self.assertEqual(self.invoke("--host", "localhost", success=False), [])
        self.assertEqual(self.invoke(fail="uv", success=False), ["uv sync --locked"])
        self.assertEqual(self.invoke(), ["uv sync --locked"])
        self.assertEqual(list(self.home.iterdir()), [])

    def test_existing_configuration_is_untouched(self):
        config = self.home / ".vibering/config.json"
        config.parent.mkdir()
        config.write_text("existing")
        self.assertEqual(self.invoke(), ["uv sync --locked"])
        self.assertEqual(config.read_text(), "existing")
