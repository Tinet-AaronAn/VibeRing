# VibeRing · 微雪 1.75C 的 USB 首刷、旧版迁移与 OTA

仅适用于 **Waveshare ESP32-S3-Touch-AMOLED-1.75C**（32 MB Flash、8 MB OPI PSRAM、466 × 466 圆屏）。先核对机身、板上丝印和购买型号。不要用于微雪 1.75、1.8 或 M5Stack StopWatch。USB 端口名、VID/PID 和圆屏外观都不能证明板型。

**本指南面向 v2.7.0。** 新版引导程序和应用均使用 32 MB 镜像头。原 16 MiB 内的所有分区保持原位，后 16 MiB 分给 OTA 缓存、语音缓存、历史、资源和诊断。**只想升级应用的 2.4.x 用户可直接走[表端 OTA](#4-表端-ota)**，原分区表不会改变，新应用在旧布局上停用依赖新分区的能力。要启用完整布局，或从 USB 专用的 2.3.x 迁移，请按下文操作。

首刷或迁移请从 [GitHub Releases](https://github.com/Tinet-AaronAn/VibeRing/releases) 下载 `VibeRing-vX.Y.Z-waveshare-175c-usb.zip`，单独解压到新目录。不要使用 StopWatch 的 `*-factory.zip`，也不要用 `*-ota.bin` 首刷。

包内有 `README.md`、`SHA256SUMS`、`migrate_waveshare.py` 和两个镜像。完成下面的检查和备份后，**只选一种写法**：

- **首次安装**：`factory.bin` 从 `0x0` 写入，替换引导程序、分区表、启动记录和应用，**清除 NVS 配置**，需重新配网和绑定。
- **保留配置迁移**：仅限正常运行 VibeRing、仍用原 16 MiB 布局的 1.75C。离线工具生成两段镜像：引导程序和分区表，以及实际运行的 `app0` 或 `app1`。**不要直接刷 `factory.bin`，不要假定活动槽是 `app0`。**

写引导程序和当前应用有风险，**不是原子升级，也没有可靠的自动回滚**。保持电池充足、USB 直连和电脑不休眠；中途断电、掉线或误写可能导致无法启动，需要进入 ROM 下载模式从整片备份恢复。无法接受这个风险时，不要迁移。

## 1. 校验与备份（两种方式都要做）

以下命令在 macOS 终端、解压目录中执行，只需 [uv](https://docs.astral.sh/uv/getting-started/installation/) 和 USB 数据线，不需要项目源码。先用可信发布页的 `SHA256SUMS` 核对 ZIP 的 SHA-256，再核对包内文件。只接目标板，逐步执行，任何一步报错都请停止。

```sh
shasum -a 256 -c SHA256SUMS
uv run --no-project --with pyserial==3.5 python -m serial.tools.list_ports -v
```

确认两个镜像及脚本均显示 `OK`。用拔插前后新增的端口替换示例值，后续保持同一个终端窗口；如端口或连接设备变化，停止并重新核对。

```sh
PORT=/dev/cu.usbmodem1101
esp() { uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" "$@"; }
ws() { uv run --no-project --python 3.11 python migrate_waveshare.py --board waveshare-175c "$@"; }
```

**保留配置迁移必须先独立确认实际启动地址。** 暂停原机联网，避免自动 OTA 切换槽位；记录当前版本、配网、绑定及唤醒照片状态。确认 USB `status` 的 `boardId` 为 `waveshare-175c`。用 `uv run --no-project --with pyserial==3.5 python -m serial.tools.miniterm "$PORT" 115200` 观察原机最近一次正常启动日志（`Ctrl+]` 退出），核对 `Loaded app from partition at offset ...`：只接受 `0x10000`（app0）或 `0x650000`（app1）。该地址是**最终成功加载的应用**，不是候选槽、分区列表或某个程序段地址。若 USB 无此日志，需通过可靠的调试输出独立核实实际运行分区；读不到、冲突或有回退迹象就停止，不能靠序号或试两个参数猜测。

如果已在旧布局 OTA 到 v2.5.0，可在源码目录运行 `make status PORT=/dev/cu.usbmodem1101`（替换端口）直接读取正在执行的应用分区 `runningOffset`，作为独立确认来源。仅在 `boardId=waveshare-175c`、`extendedStorage=false` 且地址为 `0x10000` 或 `0x650000` 时考虑迁移；如有启动日志，两者必须一致。已显示 `extendedStorage=true` 的设备无需重复迁移。迁移成功后应仍从原地址启动，且 `extendedStorage=true`。

关闭串口监视器和桌面工具：

```sh
esp flash-id
esp get-security-info
```

只在芯片为 ESP32-S3、物理 Flash 为 **32 MB**、安全启动和 Flash 加密均未开启时继续。记录芯片 MAC，后续每次连接核对同一台设备。不要使用 `--force`、`erase-flash` 或自动上传。

完整备份原机 32 MiB，核对原机 Flash 和本地 SHA-256。备份及回读可能含凭据、绑定和照片，仅在本机私密保存，另留一份只读副本。不要覆盖旧备份或分享。自备份起至回读完成都保持下载模式，勿重启进应用。

```sh
umask 077
mkdir ws-original &&
  esp --after no-reset read-flash 0 0x2000000 ws-original/flash.bin &&
  esp --after no-reset verify-flash 0 ws-original/flash.bin &&
  shasum -a 256 ws-original/flash.bin > ws-original/flash.sha256 &&
  shasum -a 256 -c ws-original/flash.sha256 &&
  ws check
```

`ws` 只处理本地文件，无法代替硬件型号、安全状态、启动日志及 `verify-flash` 核验。**后 16 MiB 任何字节不是 `0xff` 都会拒绝**，因为即使刷写时未触碰高区，新系统启用分区后也可能覆盖旧数据。首刷和迁移均须停止，先确认数据归属、导出和恢复方案；不要擦除后重试。

## 2A. 首次安装（清配置）

确认备份校验成功且同意清除原配置、替换原系统后，松开 BOOT，保持供电。无需整片擦除。成功后直接跳到第 3 步。

```sh
esp --after no-reset verify-flash 0 ws-original/flash.bin &&
  esp write-flash --flash-size keep 0x0 factory.bin
```

## 2B. 从旧布局迁移（保留配置）

仅在第 1 步全部通过后执行。提示输入时，填写已独立核实的实际启动地址：

```sh
printf '已确认的启动地址：' && read -r RUNNING && ws prepare --running-offset "$RUNNING"
```

工具检查原版 `default_16MB` 完整分区表、已知引导程序、实际活动槽内镜像的长度、校验和、板型和版本，以及新包的镜像、容量和分区表。`otadata` 的 `0xe000`、`0xf000` 两个扇区都要检查：接受原版 Arduino 初始记录，或 CRC 正确、状态为 VALID/UNDEFINED 的有效序号（另一扇区可全空；两条记录须连续），取最大序号，奇数为 app0、偶数为 app1。未确认、无效、冲突或与实际运行地址不符都停止。已在旧布局通过 OTA 装上同版新应用的设备也可迁移，不支持降级。

核对 `ws-migrate/` 内的文件和终端输出：第一段仅覆盖 `0x0` 至 `0x8fff`，第二段从实际运行地址开始，按 4 KiB 扇区补齐，应用不超过 6 MiB，槽容量 `0x640000`。不会改写 `0x9000` 起的 NVS、`otadata`、另一应用槽、`spiffs` 中的照片、崩溃记录或高区。**手动执行工具输出的完整 `&&` 命令链**，先验拆分镜像 SHA-256 和原机整片备份，再写两段。不要改地址、合并补空或跳过核验。失败时停止，不要试另一槽。

写入成功后先不要启动，立即回读全片，与备份叠加两段镜像后的预期内容逐字节比较：

```sh
esp --after no-reset read-flash 0 0x2000000 ws-migrate/readback.bin &&
  ws verify --running-offset "$RUNNING"
```

只有核验通过才松开 BOOT 并复位。核验失败请保持下载模式，按下文恢复。引导程序和分区表不能靠应用 OTA 修复。

## 3. 重启与使用

写入和校验期间不要断电、拔线或按键。校验通过并重启后，长按表盘中心约 0.8 秒，在设置首页核对版本。首刷后进入「连接 → Wi-Fi 管理」，连上能访问 Zenava Harness 的 2.4 GHz 网络，在「连接」申请配对码，在工作台「设置 → Zenava → 伴随设备 → 添加设备」完成绑定。迁移后先核对实际启动地址、板型、版本、原网络、持久绑定和唤醒照片，再次重启确认；异常时不要解绑、清配置或继续 OTA。

微雪没有 A 键和震动。触摸负责选择和执行；PWR 短按只移动焦点、切换选择或滚动阅读；PWR 长按约 0.8 秒只做当前页主操作，包括提交、录音、发送草稿，以及安装、删除、解绑和关机确认。BOOT 短按只负责息屏和亮屏。短按 BOOT 在任何界面立即熄屏，再短按亮屏（录音/转写中及更新安装时不息屏）。首页短按 PWR 打开当前会话，左右翻页，子页右滑返回；普通详情可拖动阅读，短按 PWR 下滚。录音固定为长按启动：长按 PWR 约 0.8 秒启动录音，松开后继续录音，短按 PWR 结束。审批和答题先全屏阅读（与任务结果阅读同版式），读到底后上滑或短按 PWR 才进入大卡片选择页（不会自动跳转）；短按 PWR 切换选择，本题答完且还有下一题时直接进入下一题并保留已选答案，点按执行跳过或勾选，长按约 0.8 秒或按住选中卡片确认。有选项的题目不能语音自填。答题没有单独复核页，全部答完后焦点停在已选答案处，按住约 0.8 秒直接发送。

设置首页点中心圆看「昨日统计」，圆外五区是「连接、显示、提醒、语音、系统」。短按 PWR 只切换分区和列表行，进入和修改都靠点按。设置行与「语音」页同尺寸，超过三行可上下拖动，边缘有阻尼，松手对齐整行。「系统」向上滑可查看电池、点「熄屏」；短按关机行只提示「请长按 PWR 关机」，确认需长按 PWR 约 0.8 秒。也可在首页或设置长按 PWR 约 2 秒拉满圆环后松手关机，提前松开取消，继续按住则由 PMU 硬件强制关机。任务详情、答题和录音里长按 PWR 不进入关机。接 USB 时关机表现可能不同。

## 4. 表端 OTA

OTA 只更新应用和启动记录，不会写入新引导程序或分区表。2.4.3 的设备下载中断可自动重试，最多 3 次。不要在重试中断电。重启后 2.4.3 需从头下载。若升级失败，请记录系统页显示的错误及进度再重新检查。

2.4.0 起只从 Harness 的 `waveshare-175c` 通道更新。GitHub 发布不代表 Harness 已上架。在「设置 → 系统」点首行「检查更新」，核对新版本后选中首行，**长按 PWR 约 0.8 秒确认安装**。开机联网校时后也会自动检查并安装更高版本。安装时保持供电和联网，自动重启后核对版本、网络和绑定。不要使用旧版 StopWatch 的无型号镜像。

## 恢复原系统

仅在原设备上恢复第 1 步验证过的完整备份，会覆盖备份之后的所有改动，包含两槽、配置、照片和高区。不要解绑；恢复 Flash 不能撤销服务端的解绑操作。若无法启动，按微雪 [FAQ](https://docs.waveshare.net/ESP32-S3-Touch-AMOLED-1.75C/FAQ/) 进入 ROM 下载模式。有电池时仅拔 USB 不一定断电。重新设置第 1 步的端口和 `esp` 函数，再核对 MAC、容量与安全状态。确认备份为 33,554,432 字节且同意恢复后执行：

```sh
shasum -a 256 -c ws-original/flash.sha256 &&
  esp --after no-reset write-flash --flash-size keep 0x0 ws-original/flash.bin &&
  esp --after no-reset verify-flash 0x0 ws-original/flash.bin
```

整片核验通过才复位。先保持离线核对原系统和配置，以免自动 OTA 立即覆盖已恢复的版本。
