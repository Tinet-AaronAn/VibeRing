import contextlib
import gc
import io
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import unittest
from unittest.mock import patch

from bridge import wifi_gui as gui


ROOT = Path(__file__).resolve().parents[1]
HOME = Path("unused test directory")
SECRET = "fake password"


class FakeWatch:
    def __init__(self):
        self.devices = ["TEST1"]
        self.names = ["办公室", "手机热点"]
        self.configured = True
        self.current = self.preferred = 1
        self.calls = []
        self.threads = []
        self.join_error = self.scan_error = self.read_error = None

    def record(self, *args):
        self.calls.append(args)
        self.threads.append(threading.get_ident())

    def ports(self):
        self.record("ports")
        return self.devices

    def saved(self, home, port):
        self.record("saved", home, port)
        if self.read_error:
            raise self.read_error
        return dict(configured=self.configured, names=self.names.copy(),
                    current=self.current, preferred=self.preferred)

    def scan(self, home, port):
        self.record("scan", home, port)
        if self.scan_error:
            raise self.scan_error
        return [
            dict(ssid="开放", secure=False, supported=False, rssi=-81),
            dict(ssid=" 手机 ", secure=True, supported=True, rssi=-50),
            dict(ssid="办公室", secure=True, supported=True, rssi=-68),
        ]

    def pair(self, home, port):
        self.record("pair", home, port)
        if self.configured:
            raise ValueError("手表已经初始化")
        self.configured = True

    def join(self, home, port, ssid, password=None):
        if password is None:
            self.record("join", home, port, ssid)
        else:
            self.record("join", home, port, ssid, password)
        if self.join_error:
            raise self.join_error
        if ssid not in self.names:
            self.names.append(ssid)
        self.current = self.names.index(ssid) + 1
        return self.current

    def manage(self, home, port, action, index, expected_name):
        if self.names[index-1] != expected_name:
            raise ValueError("网络已变更")
        self.record(action, home, port, index)
        if action == "prefer":
            self.preferred = index
        else:
            del self.names[index - 1]
            self.preferred = 1


class LauncherTests(unittest.TestCase):
    def test_no_tk_guidance(self):
        with patch.object(gui, "tk", None), self.assertRaisesRegex(ValueError, "Tcl/Tk"):
            gui.run(HOME)

    @unittest.skipUnless(os.name == "posix", "需要 POSIX shell")
    def test_finder_uses_project_venv_in_path_with_spaces(self):
        source = ROOT / "macos" / "WiFi.command"
        self.assertTrue(os.access(source, os.X_OK))
        with tempfile.TemporaryDirectory(prefix="Vibe Ring ") as directory:
            project = Path(directory).resolve()
            (project / "macos").mkdir()
            script = shutil.copy2(source, project / "macos")
            python = project / ".venv" / "bin" / "python3"
            python.parent.mkdir(parents=True)
            python.write_text('#!/bin/sh\npwd\nprintf "%s\\n" "$@"\n')
            python.chmod(0o700)
            result = subprocess.run([script, "ignored"], cwd="/", check=True, text=True,
                                    capture_output=True)
            self.assertEqual(result.stdout.splitlines(), [str(project), "-Es", "-m", "bridge", "wifi-gui"])

    def test_windows_uses_local_venv_without_forwarding_arguments(self):
        script = (ROOT / "windows" / "WiFi.cmd").read_text(encoding="utf-8")
        self.assertIn('pushd "%~dp0.."', script)
        self.assertIn(r'".venv\Scripts\python.exe" -Es -m bridge wifi-gui', script.splitlines())
        self.assertNotIn("%*", script)
        self.assertIn("Tcl/Tk", script)


@unittest.skipIf(gui.tk is None, "没有安装 Tk")
class WindowTests(unittest.TestCase):
    def setUp(self):
        try:
            self.root = gui.tk.Tk()
        except gui.tk.TclError as error:
            self.skipTest(str(error))
        self.root.withdraw()
        self.watch = FakeWatch()
        self.errors = []
        self.root.report_callback_exception = lambda _, error, tb: self.errors.append(error)
        self.ui = gui.Window(self.root, HOME, self.watch)
        self.addCleanup(self.cleanup)

    def cleanup(self):
        if self.root:
            self.root.destroy()
        self.ui = self.root = None
        gc.collect()
        self.assertEqual(self.errors, [])
        self.assertNotIn(threading.get_ident(), self.watch.threads)

    def wait(self):
        def check():
            if self.ui.busy and not self.errors:
                self.root.after(10, check)
            else:
                self.root.quit()

        timeout = self.root.after(3000, self.root.quit)
        check()
        if self.ui.busy:
            self.root.mainloop()
        self.root.after_cancel(timeout)
        self.root.update()
        self.assertEqual(self.errors, [])
        self.assertFalse(self.ui.busy)

    def load(self):
        self.ui.refresh()
        self.wait()
        self.assertEqual(self.watch.calls, [("ports",)])
        self.ui.read_button.invoke()
        self.wait()

    def select(self, table, row):
        table.selection_set(str(row))
        self.root.update()

    def test_initial_setup_requires_confirmation_and_does_not_claim_connection(self):
        self.watch.names.clear()
        self.watch.configured = False
        self.load()
        ui = self.ui
        self.assertTrue(ui.scan_button.instate(["disabled"]))
        self.assertEqual(ui.connect.cget("text"), "初始化手表")
        self.assertFalse(any(c[0] == "scan" for c in self.watch.calls))
        with patch.object(gui.messagebox, "askyesno", side_effect=[False, True]) as ask:
            ui.connect.invoke()
            self.assertFalse(ui.busy)
            self.assertIn("不发送", ask.call_args.args[1])
            ui.connect.invoke()
        self.wait()
        self.assertEqual([c for c in self.watch.calls if c[0] == "pair"],
                         [("pair", HOME, "TEST1")])
        self.assertIn("初始化", ui.status.cget("text"))
        self.assertIn("尚未保存", ui.connection.cget("text"))
        self.assertFalse(ui.saved.get_children())
        self.assertFalse(ui.scan_button.instate(["disabled"]))

    def test_changed_port_in_initial_setup_dialog_never_receives_secrets(self):
        self.watch.names.clear()
        self.watch.configured = False
        self.load()
        ui = self.ui

        def change_port(*args, **kwargs):
            ui.port.set("TEST2")
            ui.select_port()
            return True

        with patch.object(gui.messagebox, "askyesno", side_effect=change_port):
            ui.connect.invoke()
        self.assertFalse(ui.busy)
        self.assertFalse(any(c[0] == "pair" for c in self.watch.calls))

    def test_scan_join_masking_and_exclusive_submission(self):
        self.load()
        ui = self.ui
        self.assertEqual(ui.near.set("0", "name"), " 手机 ")
        self.assertIn("-50", ui.near.set("0", "detail"))
        self.assertIn("不支持", ui.near.set("2", "state"))
        self.select(ui.near, 2)
        self.assertTrue(ui.connect.instate(["disabled"]))
        self.select(ui.near, 0)
        self.assertFalse(ui.connect.instate(["disabled"]))
        self.assertFalse(ui.entry.instate(["disabled"]))
        self.select(ui.saved, 1)
        self.assertTrue(ui.entry.instate(["disabled"]))
        ui.connect.invoke()
        self.assertTrue(ui.busy)
        self.assertTrue(ui.port.instate(["disabled"]))
        ui.join()
        ui.refresh()
        ui.port.set("TEST2")
        ui.select_port()
        ui.close()
        self.wait()
        self.assertEqual(self.watch.calls.count(("ports",)), 1)
        self.assertEqual([c for c in self.watch.calls if c[0] == "join"],
                         [("join", HOME, "TEST1", "手机热点")])
        self.assertIn("切换", ui.status.cget("text"))
        self.assertIn("已连接", ui.saved.set("1", "detail"))

    def test_saved_switch_replace_prefer_and_confirm_removal(self):
        self.load()
        ui = self.ui
        self.select(ui.saved, 1)
        ui.connect.invoke()
        self.wait()
        self.assertIn(("join", HOME, "TEST1", "手机热点"), self.watch.calls)
        self.select(ui.saved, 1)
        ui.prefer.invoke()
        self.wait()
        self.assertIn(("prefer", HOME, "TEST1", 2), self.watch.calls)
        self.assertEqual(ui.saved.set("1", "state"), "首选")
        self.select(ui.saved, 1)
        with patch.object(gui.messagebox, "askyesno", side_effect=[False, True]) as ask:
            ui.remove.invoke()
            self.assertFalse(ui.busy)
            self.assertIn("手机热点", ask.call_args.args[1])
            ui.remove.invoke()
        self.wait()
        self.assertEqual(self.watch.calls.count(("remove", HOME, "TEST1", 2)), 1)
        self.select(ui.saved, 0)
        self.assertFalse(ui.remove.instate(["disabled"]))

    def test_new_network_join_accepts_password_and_clears_field(self):
        self.load()
        ui = self.ui
        self.select(ui.near, 0)
        self.assertFalse(ui.entry.instate(["disabled"]))
        self.assertEqual(ui.connect.cget("text"), "连接到该网络")
        ui.password.set("example-pass")
        ui.connect.invoke()
        self.wait()
        self.assertIn(("join", HOME, "TEST1", " 手机 ", "example-pass"), self.watch.calls)
        self.assertEqual(ui.password.get(), "")

    def test_new_network_join_rejects_short_password_before_write(self):
        self.load()
        ui = self.ui
        self.select(ui.near, 0)
        ui.password.set("short")
        ui.connect.invoke()
        self.assertFalse(ui.busy)
        self.assertEqual(ui.password.get(), "short")
        self.assertIn("8–63", ui.status.cget("text"))
        self.assertFalse(any(c[0] == "join" for c in self.watch.calls))

    def test_manual_validation_and_error_privacy(self):
        self.watch.scan_error = ValueError("扫描失败")
        self.load()
        ui = self.ui
        self.assertIn("扫描失败", ui.status.cget("text"))

    def test_changed_indices_do_not_delete_wrong_network(self):
        self.load()
        self.select(self.ui.saved, 0)
        self.watch.names.reverse()
        with patch.object(gui.messagebox, "askyesno", return_value=True):
            self.ui.remove.invoke()
        self.wait()
        self.assertFalse(any(c[0] == "remove" for c in self.watch.calls))
        self.assertIn("已改变", self.ui.status.cget("text"))
        self.assertEqual(self.ui.saved.set("0", "name"), "手机热点")

    def test_pending_selection_and_stale_confirmation_cannot_write(self):
        self.load()
        ui = self.ui
        self.select(ui.saved, 1)
        ui.saved.selection_set("0")
        ui.join()  # queued selection event has not updated the form yet
        self.assertFalse(ui.busy)
        self.root.update()

        def changed_while_confirming(*args, **kwargs):
            ui.port.set("TEST2")
            ui.select_port()
            return True

        with patch.object(gui.messagebox, "askyesno", side_effect=changed_while_confirming):
            ui.remove.invoke()
        self.assertFalse(ui.busy)
        self.assertFalse(any(c[0] in ("join", "remove") for c in self.watch.calls))

    def test_successful_write_is_not_retried_if_reread_fails(self):
        self.load()
        ui = self.ui
        self.select(ui.saved, 1)
        original = self.watch.join

        def disconnect_after_join(*args):
            self.watch.read_error = OSError()
            return original(*args)

        with patch.object(self.watch, "join", side_effect=disconnect_after_join) as join:
            ui.connect.invoke()
            self.wait()
            join.assert_called_once()
        self.assertIn("切换", ui.status.cget("text"))
        self.assertIn("重新读取", ui.status.cget("text"))
        self.assertFalse(ui.saved.get_children())
        self.assertTrue(ui.connect.instate(["disabled"]))

    def test_port_change_clears_credentials_and_disables_stale_actions(self):
        self.watch.devices.append("TEST2")
        ui = self.ui
        ui.refresh()
        self.wait()
        self.assertTrue(ui.read_button.instate(["disabled"]))
        ui.port.current(1)
        ui.select_port()
        ui.read_button.invoke()
        self.wait()
        self.assertIn(("scan", HOME, "TEST2"), self.watch.calls)
        self.select(ui.near, 0)
        ui.port.current(0)
        ui.select_port()
        self.assertEqual(ui.name.get(), "")
        self.assertFalse(ui.saved.get_children())
        self.assertFalse(ui.near.get_children())
        self.assertTrue(ui.connect.instate(["disabled"]))
        self.watch.read_error = OSError()
        ui.read_button.invoke()
        self.wait()
        self.assertIn("USB", ui.status.cget("text"))
        self.assertTrue(ui.scan_button.instate(["disabled"]))
        self.watch.devices.clear()
        ui.refresh()
        self.wait()
        self.assertEqual(ui.port.get(), "")
        self.assertTrue(ui.read_button.instate(["disabled"]))

    def test_close_during_discovery_cancels_main_thread_poll(self):
        self.ui.refresh()
        self.assertIsNotNone(self.ui.poll_id)
        self.ui.close()
        self.root = None
