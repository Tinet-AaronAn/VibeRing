# USB 配网工具

需要 [uv](https://docs.astral.sh/uv/)、Python 3.11 或更高版本和 USB 数据线。图形界面还需要 Tkinter。安装脚本仅在项目目录准备 Python 环境，不注册登录项、后台进程或系统权限。日常使用无需启动电脑工具。

## 用窗口配网

完成下方对应系统的安装后，双击 Mac 的 `macos/WiFi.command` 或 Windows 的 `windows/WiFi.cmd`，选中手表端口，点击「读取手表」。使用窗口时无需再运行 `pair` 命令。

- 新表显示「首次配网」时，手动填写第一个 2.4 GHz 网络的名称和密码，点击「初始化手表」，核对端口后确认。首次配置通过 USB 明文发送密码和管理密钥，只能连接可信设备。
- 已初始化的手表会直接显示网络列表。此时可以使用[Wi-Fi 管理](wifi.md)扫描附近网络、试连和切换，不需要重新初始化。

## macOS

在项目根目录运行 `bash macos/install.sh`，核对目录后输入 `YES`。用 `uv run --locked python -m serial.tools.list_ports -v` 查看端口，将下面的示例替换为实际端口。

```sh
make status PORT=/dev/cu.usbmodem2101
make pair PORT=/dev/cu.usbmodem2101
```

## Windows

在项目根目录用普通用户 PowerShell 运行 `.\windows\Install.ps1`，核对目录后输入 `YES`。以设备管理器中的端口替换 `COM3`。

```powershell
.\.venv\Scripts\python.exe -m bridge status COM3
.\.venv\Scripts\python.exe -m bridge pair COM3
```

## 首次配网与后续管理

`status` 中 `configured` 为假时才需要 `pair`。初始化只写入一把本地 USB 管理密钥，不询问、不发送 Wi-Fi 名称或密码。密钥保存在当前用户的 `~/.vibering/config.json`，不要共享或提交。配好后在手表的「连接 → Wi-Fi 管理」里选择网络并输入密码，表上会完整显示。`bridge` 是 USB 工具的 Python 包名，不提供网络监听服务。

- `wifi`：手表已获取无线网络地址。
- `bound`：手表持有或正在恢复云端绑定。
- `online`：已在当前连接收到 Zenava 会话快照。

要移交设备，请先在工作台确认解绑，再从原配网电脑执行 `uv run --locked python -m bridge unpair PORT`。这会清除手表上的 USB 管理密钥和全部已保存网络，不是普通的网络切换操作。
