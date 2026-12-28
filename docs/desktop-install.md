# USB 初始化与桌面管理工具

从 2.1.2 起，联网和绑定不再需要 USB 初始化。从 2.1.6 起，表上自行初始化的手表也能直接用电脑窗口或命令行管理 Wi-Fi 和设置唤醒照片（USB 明文通道，电脑无需持有密钥）。本页的 USB 初始化适用于希望电脑持有管理密钥、使用加密 USB 管理通道的情况；在表上配过网的手表也可以再初始化，已保存的网络会保留；手表已绑定账号时需先在表上解除绑定。

需要 [uv](https://docs.astral.sh/uv/)、Python 3.11 或更高版本和 USB 数据线。图形界面还需要 Tkinter。安装脚本仅在项目目录准备 Python 环境，不注册登录项、后台进程或系统权限。日常使用无需启动电脑工具。

## 安装桌面工具

在项目根目录运行对应系统的安装脚本，核对目录后输入 `YES`：

- macOS：`bash macos/install.sh`
- Windows：用普通用户 PowerShell 运行 `.\windows\Install.ps1`

安装后可任选窗口或命令行完成初始化，不必两种方式都做一遍。

## 用窗口初始化手表

双击 Mac 的 `macos/WiFi.command` 或 Windows 的 `windows/WiFi.cmd`，选中手表端口，点击「读取手表」。

- 新表显示「USB 初始化」时，点击「初始化手表」，核对端口后确认。此步骤只写入 USB 管理密钥，电脑不会要求填写 Wi-Fi 名称或密码。请使用可信电脑和数据线。
- 读取手表后会直接显示网络列表，包括在表上自行初始化的手表（2.1.6 及以上固件）。电脑可以查看扫描结果、加入附近网络、切换已保存的网络、设置首选项或删除网络。新网络的名称和密码也可以在窗口里输入。

<p align="center">
  <img src="images/v2.0.4/nearby.png" width="300" alt="初始化后的下一步在手表上进行：打开 Wi-Fi 管理，选择附近的网络">
</p>

上图沿用 StopWatch v2.0.4 示例。两款设备都可在首页长按表盘中心约 0.8 秒（StopWatch 也可按 A+B），进入「连接 → Wi-Fi 管理」，[选择网络并输入密码](wifi.md#加入新网络)。联网后回到「连接」页，[绑定 Zenava 账号](介绍.md#首次连接)。USB 初始化成功不表示账号已绑定。

## 用命令行初始化手表

若已用窗口完成初始化，无需再执行 `pair`。使用命令行时先运行 `status`，仅在 `configured=False` 时执行 `pair`。

### macOS

用 `uv run --locked python -m serial.tools.list_ports -v` 查看端口，将下面的示例替换为实际端口。

```sh
make status PORT=/dev/cu.usbmodem2101
make pair PORT=/dev/cu.usbmodem2101
```

### Windows

以设备管理器中的实际端口替换 `COM3`。

```powershell
.\.venv\Scripts\python.exe -m bridge status COM3
.\.venv\Scripts\python.exe -m bridge pair COM3
```

## 核对状态和移交设备

电脑端密钥保存在当前用户的 `~/.vibering/config.json`，不要共享或提交。`bridge` 是 USB 工具的 Python 包名，不提供网络监听服务。通过 `status` 依次检查：

- `boardId`、`ota`：v2.4.1的 `m5stack-stopwatch` 和 `waveshare-175c` 均报告 `ota=true`。微雪 2.3.x 的 `ota=false` 表示需先[用 USB 迁移一次](../firmware/waveshare-175c.md)。这些字段仅描述运行中的固件，刷写前仍需核对机身和实际板型。
- `configured`：手表已完成 USB 初始化。未初始化的手表为 `false`，同时 `local` 为 `true`，表示使用自己生成的管理密钥，可以正常联网、绑定，并在 2.1.4 及以上固件通过 USB 设置唤醒照片、在 2.1.6 及以上固件通过 USB 查看和整理 Wi-Fi。
- `wifi`：手表已获取无线网络地址。
- `bound`：手表持有或正在恢复云端绑定。
- `online`：已在当前连接收到 Zenava 会话快照。

要移交设备，请先在工作台确认解绑，再从原配网电脑执行 `uv run --locked python -m bridge unpair PORT`。这会清除手表上的 USB 管理密钥和全部已保存网络。**v2.5.0 起还会清除本地唤醒照片、轮换相册和自定义时钟**，请先保留原图。擦除照片失败时固件保留管理密钥供重试；旧版未确认照片清除时，请核对后再移交。切换网络无需解除配对。
