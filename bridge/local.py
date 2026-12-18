"""Private storage for the USB management key. Wi-Fi credentials stay on the watch."""
import json
import os
from pathlib import Path
import re
import secrets
import stat
import subprocess
import tempfile


HOME = Path(os.environ.get("VIBERING_HOME", Path.home() / ".vibering"))

# Use Windows' built-in ACL API. Only initialize an empty directory, never
# change permissions on an existing data tree selected via VIBERING_HOME.
_PRIVATE_ACL = r"""
$ErrorActionPreference = 'Stop'
$path = $env:VIBERING_ACL_PATH
$sid = [System.Security.Principal.WindowsIdentity]::GetCurrent().User
$acl = [IO.Directory]::GetAccessControl($path)
if (-not $acl.GetOwner($sid.GetType()).Equals($sid)) { throw 'Unexpected owner' }
if ([IO.Directory]::GetFileSystemEntries($path).Length -eq 0) {
    $private = New-Object System.Security.AccessControl.DirectorySecurity
    $private.SetAccessRuleProtection($true, $false)
    $private.AddAccessRule([System.Security.AccessControl.FileSystemAccessRule]::new(
        $sid, 'FullControl', 'ContainerInherit,ObjectInherit', 'None', 'Allow'))
    [IO.Directory]::SetAccessControl($path, $private)
    $acl = [IO.Directory]::GetAccessControl($path)
}
$rules = $acl.GetAccessRules($true, $true, $sid.GetType())
if (-not $acl.AreAccessRulesProtected -or $rules.Count -ne 1 -or
    -not $rules[0].IdentityReference.Equals($sid) -or
    $rules[0].AccessControlType -ne 'Allow' -or [int]$rules[0].InheritanceFlags -ne 3 -or
    [int]$rules[0].PropagationFlags -ne 0 -or $rules[0].FileSystemRights -ne 'FullControl') {
    throw 'Private ACL required'
}
"""


def secure_directory(directory):
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = directory.lstat()
    if not stat.S_ISDIR(info.st_mode):
        raise ValueError("配对目录不可使用符号链接")
    if os.name != "nt":
        if info.st_uid != os.getuid() or info.st_mode & 0o077:
            raise ValueError("配对目录不可共享，请检查目录权限 (0700)")
        return
    path = directory.resolve()
    if (info.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT or path.drive.startswith("\\\\")
            or path == path.parent or path == Path.home().resolve()):
        raise ValueError("请使用独立的本机配对目录")
    powershell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
    try:
        subprocess.run([powershell, "-NoProfile", "-NonInteractive", "-Command", _PRIVATE_ACL],
                       env={**os.environ, "VIBERING_ACL_PATH": str(path)},
                       check=True, timeout=10, creationflags=subprocess.CREATE_NO_WINDOW)
    except subprocess.SubprocessError as error:
        raise ValueError("无法设置当前用户专用 ACL，请检查目录归属和 Windows PowerShell") from error


def usb_token(directory: Path, *, create=False) -> str:
    path = directory / "config.json"
    if directory.is_symlink() or path.is_symlink():
        raise ValueError("配对目录和配置文件不可使用符号链接")
    if not path.exists():
        if not create:
            raise ValueError("本机缺少 USB 管理密钥，请使用首次配网的电脑或恢复原 config.json")
        secure_directory(directory)
        # Publish a complete key before sending it over USB. Never replace a
        # file created by another window, even if the device reply gets lost.
        temp = tempfile.NamedTemporaryFile(dir=directory, delete=False)
        try:
            with temp:
                temp.write(json.dumps({"token": secrets.token_hex(32)}).encode())
            try:
                os.link(temp.name, path)
            except FileExistsError:
                pass
        finally:
            Path(temp.name).unlink(missing_ok=True)
    try:
        config = json.loads(path.read_bytes())
    except ValueError:
        raise ValueError("无法读取本机 config.json，请检查原配对配置") from None
    token = config.get("token") if isinstance(config, dict) else None
    if not isinstance(token, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", token):
        raise ValueError("本机 USB 管理密钥无效，请检查原 config.json")
    return token
