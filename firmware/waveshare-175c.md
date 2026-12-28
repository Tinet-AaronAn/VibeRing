# VibeRing · 微雪 1.75C 的 USB 首刷、旧版迁移与 OTA

仅适用于 **Waveshare ESP32-S3-Touch-AMOLED-1.75C**（32 MB Flash、8 MB OPI PSRAM、466 × 466 圆屏）。先核对机身、板上丝印和购买型号。不要用于微雪 1.75、1.8 或 M5Stack StopWatch。USB 端口名、VID/PID 和圆屏外观都不能证明板型。

**本指南面向 v2.4.3。** 微雪 2.3.x 及更早版本只支持 USB，需先用 USB 迁移一次到 2.4.0 或更高版本。已迁移的设备直接看[表端 OTA](#4-表端-ota)。**OTA 后不能假定活动槽仍是 `app0`，不要照搬第 2B 步。**

首刷或迁移请从 [GitHub Releases](https://github.com/Tinet-AaronAn/VibeRing/releases) 下载 `VibeRing-vX.Y.Z-waveshare-175c-usb.zip`，单独解压到新目录。不要使用 StopWatch 的 `*-factory.zip`，也不要用 `*-ota.bin` 首刷。

包内有 `README.md`、`SHA256SUMS` 和两个镜像。完成下面的检查和备份后，**只选一种写法**：

- **首次安装**：`factory.bin` 从 `0x0` 写入，替换引导程序、分区表、启动记录和应用，**清除 NVS 配置**，需重新配网和绑定。
- **保留配置迁移**：`application.bin` 只写 `0x10000`。仅限运行 USB 专用旧版 VibeRing 的 1.75C，且确认沿用原 16 MiB 布局、当前从 `app0` 启动。不能确认时停止，不要试写或改刷首刷包。

## 1. 校验与备份（两种方式都要做）

以下命令在 macOS 终端、解压目录中执行，只需 [uv](https://docs.astral.sh/uv/getting-started/installation/) 和 USB 数据线，不需要项目源码。只接目标板，关闭串口监视器和桌面工具。逐步执行，任何一步报错都请停止。

```sh
shasum -a 256 -c SHA256SUMS
uvx --from pyserial==3.5 python -m serial.tools.list_ports -v
```

确认两个镜像都显示 `OK`。用拔插前后新增的端口替换示例值，后续保持同一个终端窗口；如端口变化，重新核对并设置 `PORT`。

```sh
PORT=/dev/cu.usbmodem1101
esp() { uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" "$@"; }
esp flash-id
esp get-security-info
```

只在芯片为 ESP32-S3、物理 Flash 为 **32 MB**、安全启动和 Flash 加密均未开启时继续。VibeRing 只用前 16 MiB，不能因此把 16 MB 设备当成微雪。不要使用 `--force`。

完整备份原机 32 MiB。设备会重启；备份可能含凭据，仅在本机私密保存，不要覆盖旧备份或分享。

```sh
umask 077
mkdir ws-original &&
  esp --after no-reset read-flash 0 0x2000000 ws-original/flash.bin &&
  esp verify-flash 0 ws-original/flash.bin &&
  shasum -a 256 ws-original/flash.bin > ws-original/flash.sha256
```

## 2A. 首次安装（清配置）

确认备份校验成功且同意替换原系统后，松开 BOOT，保持供电。无需整片擦除。成功后直接跳到第 3 步。

```sh
esp write-flash 0x0 factory.bin
```

## 2B. 从 USB 专用旧版迁移（保留 NVS）

先确认本机能正常启动旧版 VibeRing，且确为 1.75C。用第 1 步从本机读出的备份，对比包内首刷镜像的分区表（`0x8000`）和初始 `app0` 启动记录（`otadata`，`0xe000`）。本布局只有两个应用槽：`app0` 在 `0x10000`，`app1` 在 `0x650000`，各 `0x640000` 字节。

```sh
uv run --no-project python - <<'PY'
from pathlib import Path
old = Path("ws-original/flash.bin").read_bytes()
new = Path("factory.bin").read_bytes()
if len(old) != 0x2000000:
    raise SystemExit("备份大小异常，停止")
for label, start, end in [("分区表", 0x8000, 0x9000), ("app0 启动记录", 0xe000, 0x10000)]:
    if old[start:end] != new[start:end]:
        raise SystemExit(label + " 不一致，停止")
    print(label, "一致")
if old[0x10000] != 0xe9 or b'"boardId":"waveshare-175c"' not in old[0x10000:0x650000]:
    raise SystemExit("无法识别 app0 中的微雪固件，停止")
if old[:0x8000] == new[:0x8000] and old[0x650000:0xc90000] == b'\xff' * 0x640000:
    print("引导程序一致，app1 为空，唯一应用槽为 app0")
else:
    print("需另查本机实际启动日志，暂勿写入")
PY
```

**启动记录一致不代表实际从该槽启动。** 只有本机能正常启动、上述检查通过，且输出「唯一应用槽为 app0」，才可直接继续。若提示另查日志，须从本机当前引导日志确认实际加载地址为 `0x10000`（如 `Loaded app from partition at offset 0x10000`）。可用 `uvx --from pyserial==3.5 python -m serial.tools.miniterm "$PORT" 115200` 查看，退出用 `Ctrl+]`。USB 不一定输出引导日志；需查但读不到、显示 `app1` 或仍不确定时停止，找维护者核实。不要改写启动记录。

仅在以上检查全部通过后，关闭监视器，重新确认端口，执行：

```sh
esp write-flash 0x10000 application.bin
```

## 3. 重启与使用

写入和校验期间不要断电、拔线或按键。校验通过并重启后，长按表盘中心约 0.8 秒，在设置首页核对版本。首刷后进入「连接 → Wi-Fi 管理」，连上能访问 Zenava Harness 的 2.4 GHz 网络，在「连接」申请配对码，在工作台「设置 → Zenava → 伴随设备 → 添加设备」完成绑定。升级后先核对原网络和绑定状态。

微雪没有 A 键和震动，PWR 相当于 B，BOOT 只管屏幕。短按 BOOT 在任何界面立即熄屏，再短按亮屏（录音/转写中及更新安装时不息屏）。首页左右翻页，子页右滑返回；普通详情可拖动阅读。录音固定为长按启动：长按 PWR 约 0.8 秒启动录音，松开后继续录音，短按 PWR 结束。审批和答题核对后需重新长按 PWR 约 0.8 秒确认。

设置首页点中心圆看「昨日统计」，圆外五区是「连接、显示、提醒、语音、系统」。设置行与「语音」页同尺寸，超过三行可上下拖动，边缘有阻尼，松手对齐整行。「系统」向上滑可查看电池、点「熄屏」，选「关机」后长按 PWR 约 0.8 秒确认；也可直接长按 PWR 约 2 秒拉满圆环后松手关机，提前松开取消，继续按住则由 PMU 硬件强制关机。接 USB 时关机表现可能不同。

## 4. 表端 OTA

已运行 2.4.3 的设备下载中断可自动重试，最多 3 次。不要在重试中断电。重启后 2.4.3 需从头下载。若升级失败，请记录系统页显示的错误及进度再重新检查。

2.4.0 起只从 Harness 的 `waveshare-175c` 通道更新。GitHub 发布不代表 Harness 已上架。在「设置 → 系统」点首行「检查更新」，核对新版本后选中首行，**长按 PWR 约 0.8 秒确认安装**。开机联网校时后也会自动检查并安装更高版本。安装时保持供电和联网，自动重启后核对版本、网络和绑定。不要使用旧版 StopWatch 的无型号镜像。

## 恢复原系统

仅在原设备上恢复第 1 步验证过的备份，会覆盖备份之后的改动。先处理工作台上不再使用的绑定。若串口不可用，按微雪 [FAQ](https://docs.waveshare.net/ESP32-S3-Touch-AMOLED-1.75C/FAQ/) 进入下载模式。有电池时仅拔 USB 不一定断电。重新设置第 1 步的端口和 `esp` 函数，确认设备后执行：

```sh
shasum -a 256 -c ws-original/flash.sha256 &&
  esp write-flash 0x0 ws-original/flash.bin
```
