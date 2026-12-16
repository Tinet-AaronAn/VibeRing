"""Exercise launchd management with an isolated home and no real login item."""
import fcntl
from pathlib import Path
import plistlib
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from bridge import launchagent as agent


class LaunchAgentTests(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.plist = self.home / "LaunchAgents" / f"{agent.LABEL}.plist"
        self.enterContext(patch.object(agent, "PLIST", self.plist))
        self.enterContext(patch.object(agent.hook, "HOME", self.home))
        self.enterContext(patch.object(agent, "preflight"))
        self.enterContext(patch("builtins.print"))
        self.ctl = self.enterContext(patch.object(agent, "launchctl"))
        self.ctl.return_value = subprocess.CompletedProcess([], 113, stdout="")

    def test_install_reinstall_restart_and_remove(self):
        agent.manage("install")
        config = plistlib.loads(self.plist.read_bytes())
        self.assertEqual(self.plist.stat().st_mode & 0o777, 0o600)
        self.assertEqual(config["ProgramArguments"], [
            str(agent.ROOT / ".venv/bin/python3"), "-Es", "-m", "bridge", "serve", "--relay", "--voice"])
        self.assertEqual(config["WorkingDirectory"], str(agent.ROOT))
        self.assertEqual(set(config["EnvironmentVariables"]), {"PATH", "VIBERING_HOME"})
        self.assertTrue(config["RunAtLoad"] and config["KeepAlive"])
        self.ctl.assert_called_with("bootstrap", agent.DOMAIN, str(self.plist))
        self.ctl.return_value = subprocess.CompletedProcess([], 0, stdout=f"\tpath = {self.plist}\n")
        self.ctl.reset_mock()
        agent.manage("install")
        self.ctl.assert_called_once_with("print", agent.SERVICE, check=False)
        agent.manage("restart")
        self.ctl.assert_called_with("kill", "SIGINT", agent.SERVICE)
        agent.manage("uninstall")
        self.ctl.assert_called_with("bootout", agent.SERVICE)
        self.assertFalse(self.plist.exists())

    def test_foreground_lock_prevents_duplicate(self):
        with (self.home / "lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            with self.assertRaisesRegex(ValueError, "前台"):
                agent.manage("install")
        self.assertFalse(self.plist.exists())

    def test_unrelated_file_not_replaced_or_removed(self):
        self.plist.parent.mkdir()
        self.plist.write_bytes(plistlib.dumps({"Label": "other"}))
        for action in ("install", "uninstall"):
            with self.assertRaises(ValueError):
                agent.manage(action)
        self.assertTrue(self.plist.exists())
        self.ctl.assert_not_called()

    def test_bootstrap_failure_removes_only_new_file(self):
        self.ctl.side_effect = [self.ctl.return_value, subprocess.CalledProcessError(5, "bootstrap")]
        with self.assertRaises(subprocess.CalledProcessError):
            agent.manage("install")
        self.assertFalse(self.plist.exists())
