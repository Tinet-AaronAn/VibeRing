# VibeRing · M5Stack StopWatch 首次烧录

适用于 **M5Stack StopWatch（ESP32-S3、16 MB Flash、8 MB PSRAM、466 × 466 圆屏）**。电脑需要一根支持数据传输的 USB-C 线和 [uv](https://docs.astral.sh/uv/getting-started/installation/)。烧录不需要安装 PlatformIO 或自行编译。

**先核对机身型号和板型，不能只看圆屏、串口或 USB VID/PID。** 微雪 ESP32-S3-Touch-AMOLED-1.75C（32 MB）请停止，改用[微雪 USB 独立指南](https://github.com/Tinet-AaronAn/VibeRing/blob/HEAD/firmware/waveshare-175c.md)及对应包。两款包内都叫 `factory.bin`，不要解压到同一目录。

- 原厂系统或从未安装过 VibeRing：按下文用 USB 首刷。首刷会覆盖引导程序、分区表、启动记录和 NVS，原有配置会丢失。
- 已能进入 VibeRing：长按首页中心约 0.8 秒（旧版可按 A+B）进入「设置 → 系统」，选中首行后短按 B 检查，核对版本后长按 B 约 0.8 秒安装。正常 OTA 保留配置。旧版无型号 OTA 通道仅兼容 StopWatch，2.4.0 起改用 `m5stack-stopwatch` 通道。**2.1.0 及更早版本即使显示「USB 初始化」，也表示固件已经在运行**，请按对应版本说明处理。
- 已初始化但无法 OTA：不要用首刷包。先检查网络和 Harness 是否已发布更高版本，再按[开发调试说明](https://github.com/Tinet-AaronAn/VibeRing/blob/HEAD/firmware/README.md#首次烧录与开发调试)核对活动分区。OTA 后启动地址不一定是 `0x10000`。

## 1. 下载并校验首刷包

本分支面向 v2.4.0（未发布）。打开 [GitHub Releases](https://github.com/Tinet-AaronAn/VibeRing/releases)，在已发布版本的 **Assets** 里下载 `VibeRing-vX.Y.Z-factory.zip`。如果没有正式版或缺少首刷包，先停止，向维护者确认。不要把 `Source code`、`*-ota.bin` 或 ZIP 本身写进手表。

解压到一个新目录，在该目录打开终端或 PowerShell。应能看到 `factory.bin`、`SHA256SUMS` 和 `README.md`。以下命令均在这个目录执行，直到第 4 步。

**macOS（终端）**：

```sh
shasum -a 256 -c SHA256SUMS
```

**Windows（PowerShell）**：

```powershell
$expected = ((Get-Content .\SHA256SUMS -Raw) -split '\s+')[0]
if ((Get-FileHash .\factory.bin -Algorithm SHA256).Hash -ne $expected) { throw "校验失败，请重新下载" }
Write-Host "factory.bin: OK"
```

只在看到 `factory.bin: OK` 后继续。包内的 `SHA256SUMS` 校验解压后的镜像，Release 页面单独提供的同名文件校验下载包等发布附件。

## 2. 确认串口和设备，备份原厂系统

先拔掉手表，执行一次下面的命令，再接上手表重复一次。新增的 USB 串口就是候选端口。为避免刷错，请拔掉其他 ESP 开发板，关闭串口监视器和桌面配网工具。

```sh
uvx --from pyserial==3.5 python -m serial.tools.list_ports -v
```

设置当前窗口的端口变量，**替换成实际值**。macOS 和 Windows 只执行各自的一条：

- macOS：`PORT=/dev/cu.usbmodem2101`
- Windows PowerShell：`$PORT = "COM3"`

下面的命令两种系统通用：

```sh
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" flash-id
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" get-security-info
```

确认设备确实是 StopWatch，显示 `ESP32-S3`、`16MB`，且 `Secure Boot` 和 `Flash Encryption` 都是 `Disabled`。型号不符、安全保护已启用或无法确认时，请停止，不要强制写入。

在没有同名文件的目录备份原机 16 MB Flash：

```sh
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" read-flash 0x0 0x1000000 original-stopwatch.bin
```

确认读取成功，备份大小为 **16,777,216 字节**。请把备份移到安全位置单独保存，可能包含设备凭据，不要上传到 GitHub、Harness 或发给他人。

## 3. 写入并重启

确认可以覆盖原系统后，在同一个窗口执行：

```sh
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" write-flash 0x0 factory.bin
```

`factory.bin` 已包含引导程序、分区表、OTA 启动记录和应用，起始地址是 **`0x0`**。无需另行擦除 Flash。写入和校验期间不要断电、拔线或按键。看到 `Hash of data verified` 并自动重启后，确认能进入 VibeRing。设置首页底部的版本号应与下载版本一致。

## 4. 联网和绑定

从 2.1.2 起，新表首次开机会自行生成管理密钥，联网和绑定都在表上完成，不需要电脑。

1. 长按表盘中心或按住 A+B 约 0.8 秒，进入「连接 → Wi-Fi 管理」，连接能访问 Zenava Harness 的 2.4 GHz 网络。
2. 在「连接」页申请配对码，在工作台「设置 → Zenava → 伴随设备 → 添加设备」输入短码。表上显示「已绑定」「Zenava 在线」后即可拔线使用。

想用电脑整理网络或设置照片时，可使用 [USB 桌面工具](https://github.com/Tinet-AaronAn/VibeRing/blob/HEAD/docs/desktop-install.md)。2.1.6 起在表上自行初始化后可直接使用，无需解绑。

## 遇到问题

- **没有新增端口或连接超时**：换一根数据线，直连电脑 USB 口，关闭占用串口的程序，重新插拔后再确认端口。仍无法连接时，按 [M5Stack StopWatch 官方说明](https://docs.m5stack.com/zh_CN/core/StopWatch)进入下载模式。
- **写入中断或校验失败**：保持供电，重新校验文件并确认端口，再从第 3 步重试，可在 `write-flash` 前加 `-b 115200` 降速。不要使用 `--force`。
- **GitHub 有新版，表上仍显示已是最新**：GitHub 发布和 Harness OTA 上架是两步。StopWatch 只会安装 Harness 提供的、版本号严格更高的镜像，不会直接下载 GitHub 附件。核对方法见[发布与上架](https://github.com/Tinet-AaronAn/VibeRing/blob/HEAD/docs/INTERNAL_README.md#发布与上架)。
