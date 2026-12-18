"""USB key storage tests confined to temporary directories."""
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from bridge import local


class LocalFiles(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory())) / "本机 & USB"
        self.path = self.home / "config.json"

    def test_only_initialization_creates_a_private_key(self):
        with self.assertRaisesRegex(ValueError, "缺少"):
            local.usb_token(self.home)
        self.assertFalse(self.home.exists())
        token = local.usb_token(self.home, create=True)
        self.assertRegex(token, r"^[0-9a-f]{64}$")
        self.assertEqual(local.usb_token(self.home), token)
        self.assertEqual(local.usb_token(self.home, create=True), token)
        self.assertEqual(list(self.home.iterdir()), [self.path])
        self.assertEqual(json.loads(self.path.read_bytes()), {"token": token})
        if os.name != "nt":
            self.assertEqual(stat.S_IMODE(self.home.stat().st_mode), 0o700)
            self.assertEqual(stat.S_IMODE(self.path.stat().st_mode), 0o600)

    def test_old_configuration_is_never_rewritten_or_normalized(self):
        self.home.mkdir()
        token = "Aa" * 32
        original = json.dumps(dict(host="unused", port=None, token=token)).encode()
        self.path.write_bytes(original)
        for create in (False, True):
            self.assertEqual(local.usb_token(self.home, create=create), token)
            self.assertEqual(self.path.read_bytes(), original)

    def test_invalid_key_is_not_replaced(self):
        self.home.mkdir()
        for raw in (b"bad", b"[]", b"{}", b'{"token":123}', b'{"token":"abcd"}',
                    json.dumps(dict(token="x" * 64)).encode()):
            self.path.write_bytes(raw)
            with self.assertRaises(ValueError):
                local.usb_token(self.home, create=True)
            self.assertEqual(self.path.read_bytes(), raw)

    def test_concurrent_initialization_keeps_first_complete_key(self):
        def concurrent_write(source, target):
            target.write_text(json.dumps({"token": "F" * 64}))
            raise FileExistsError

        with patch.object(local.os, "link", side_effect=concurrent_write):
            self.assertEqual(local.usb_token(self.home, create=True), "F" * 64)
        self.assertEqual(list(self.home.iterdir()), [self.path])

    @unittest.skipIf(os.name == "nt", "POSIX 目录权限")
    def test_shared_directory_and_link_are_rejected(self):
        self.home.mkdir()
        self.home.chmod(0o755)
        with self.assertRaises(ValueError):
            local.usb_token(self.home, create=True)
        self.home.chmod(0o700)
        self.path.symlink_to(self.home / "missing")
        with self.assertRaises(ValueError):
            local.usb_token(self.home, create=True)
        self.assertTrue(self.path.is_symlink())

    @unittest.skipUnless(os.name == "nt", "Windows ACL")
    def test_key_inherits_only_current_user(self):
        local.usb_token(self.home, create=True)
        check = """
$ErrorActionPreference = 'Stop'
$sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User
$acl = [IO.File]::GetAccessControl($env:CONFIG_PATH)
$rules = $acl.GetAccessRules($true, $true, $sid.GetType())
if ($rules.Count -ne 1 -or -not $rules[0].IsInherited -or
    -not $rules[0].IdentityReference.Equals($sid)) { exit 1 }
"""
        subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", check],
                       env={**os.environ, "CONFIG_PATH": str(self.path)}, check=True, timeout=10)
