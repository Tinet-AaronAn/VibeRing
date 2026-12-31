# VibeRing v2.6.6 固件

每次交付新的固件改动（包括本地真机测试）都要先递增版本号，默认升补丁位，同步 `pyproject.toml` 和 `uv.lock` 后重新构建。刷写后通过 USB 回读 `version`，确认与本次构建一致。

两款设备均为 ESP32-S3、8 MB OPI PSRAM、466 × 466 圆屏。先核对机身、板型和物理 Flash 容量，再选镜像。**不要混刷或将两个包解压到同一目录。**

- `m5stack-stopwatch`：M5Stack StopWatch，16 MB Flash。[首次烧录](../docs/first-flash.md)用 `VibeRing-vX.Y.Z-factory.zip`，已有 OTA 的旧版可通过 Harness 兼容通道升级。
- `waveshare-175c`：Waveshare ESP32-S3-Touch-AMOLED-1.75C，32 MB Flash。[首刷和旧版迁移](waveshare-175c.md)用 `VibeRing-vX.Y.Z-waveshare-175c-usb.zip`。2.3.x 需用 USB 迁移；2.4.x 可走微雪独立 OTA，但只有 USB 更新引导程序和分区表后才能启用新增分区。

微雪从 v2.5.0 起的引导程序和应用镜像头均为 32 MB。[分区表](waveshare-175c.csv)原位保留 `default_16MB.csv` 的 NVS、`otadata`、`app0`、`app1`、`spiffs` 和 `coredump`。后 16 MiB 依次为 `ota_cache`（6 MiB）、`voice_cache`（4 MiB）、`history`（3 MiB）、`resources`（2 MiB）和 `diagnostics`（1 MiB）。两板 OTA 槽均仍为 `0x640000` 字节，应用发布上限仍为 6 MiB。旧布局接收新版微雪应用后按实际分区降级运行，不会自动迁移或占用未知高区。

固件直接连接 Zenava Harness。当前信任域名和根证书分别见 `include/zenava_auth_logic.h` 和 `include/zenava_ca.h`。变更部署时需要核对受信任的工作台域名和完整证书链后重新构建。不要用关闭验证的方式排查校时或证书问题。

## 构建

在项目根目录安装 `uv` 后运行：

```sh
make firmware
make test
```

`make firmware` 构建两款固件，不连接串口。PlatformIO 工具链和依赖在 `firmware/.pio/`，`firmware/.pio/build/<板型>/firmware.bin` 仅为对应板型的应用镜像，不可从地址 0 首刷。`make test` 运行全量测试；主机测试需要 C++11，安装 `pkg-config`、`mbedcrypto` 和 SDL2 以覆盖绑定记录兼容性与原生绘制测试，跳过的项目不算通过。界面字库随仓库分发，普通构建不需要重建。

## GitHub Actions 打包与发布

[VibeRing firmware](../.github/workflows/firmware.yml) 在分支推送或手动运行时构建两款固件、运行 `make test` 并保存 `vibering-firmware` 产物 14 天，不创建正式版。**仅推送匹配 `pyproject.toml` 的 `vX.Y.Z` 标签才创建 GitHub Release**。标签不匹配、应用版本错误、镜像校验失败、分区布局不符或 OTA 文件超过 6 MiB 都会阻止发布。

准备正式版时同步 `pyproject.toml` 的 `project.version`（不带 `v`）和 `uv.lock`。先部署兼容新旧协议的 Harness 后台，确认目标环境、分支构建和两板真机验收通过，再在验收过的提交上打标签。不要复用或移动已发布的标签。

[打包脚本](tools/package_release.py)与标签工作流约定共 **8 个附件**（`X.Y.Z` 为项目版本）：

- 两个 USB 包：`VibeRing-vX.Y.Z-factory.zip`、`VibeRing-vX.Y.Z-waveshare-175c-usb.zip`。均含各自的 `factory.bin`、`SHA256SUMS`、`README.md`，仅微雪另含 `application.bin` 和离线工具 `migrate_waveshare.py`。包内 SHA-256 覆盖所有镜像及迁移工具。
- 两个独立应用镜像：`VibeRing-vX.Y.Z-m5stack-stopwatch-ota.bin`、`VibeRing-vX.Y.Z-waveshare-175c-ota.bin`，各自内嵌 `VIBERING_TARGET:<boardId>:<version>:END`。
- 双板索引 `ota-boards.json`：`schemaVersion: 1`，`boards` 每项含 `boardId`、`version`、`file`、`size`（字节）和 `sha256`。
- 旧版兼容对：`ota.json` 和 `VibeRing-vX.Y.Z-ota.bin`，**只对应 StopWatch**，无型号镜像与 StopWatch 板型镜像内容相同。
- `SHA256SUMS`：校验以上七个文件。

**GitHub 发布和 Harness 上架是两步。** 本仓工作流只发布到 GitHub。Harness 的外部流水线需核对校验和，按索引分板托管镜像，将 `file` 转为严格同源的 `url` 后提供[设备清单](../docs/harness-integration-spec.md#固件-ota-更新)，不可直接返回索引或跳转 GitHub。核对每个板型的清单和镜像后再分批放量，错板不得回退。两板开机联网后都可能自动升级。

本地复现：在仓库根目录依次运行 `make firmware`、`make test`、`uv run --locked python firmware/tools/package_release.py`。输出在 `firmware/.build/release/`；可加 `--tag vX.Y.Z` 模拟标签校验。该流程不连接手表。

## 从表上更新

2.4.3 起，系统页显示下载速度及重试次数。遇到失败请先记录百分比，使用 `make status PORT=...` 读取[升级错误字段](../docs/harness-integration-spec.md#固件-ota-更新)。`range` 表示续传响应不匹配，`timeout` 为连接空闲超时，`deadline` 为总预算用尽；`flash-begin`、`flash-write`、`flash-end`、`boot-slot` 可结合 `otaCode` 定位 ESP-IDF 错误。升级旧固件时仍使用旧版下载器。

<p align="center">
  <img src="../docs/images/v2.0.4/settings.png" width="290" alt="设置首页：点击左侧系统或底部的 v2.0.4">
  <img src="../docs/images/v2.0.4/system.png" width="290" alt="更新与诊断：首行检查更新，下面显示 Wi-Fi、原因码和链路">
</p>

上图为 StopWatch v2.0.4 示例。新版两板都从设置圆外的「系统」进入，点首行检查更新；StopWatch 也可选中后短按 B。微雪短按 PWR 只切换行。核对新版本后在首行长按 B（微雪长按 PWR）约 0.8 秒确认安装。微雪下方仍有电池、熄屏和关机项。开机联网校时后还会自动检查并安装更高版本。显示「服务未授权」时核对更新接口的访问策略，不要清除设备绑定。

## 首次烧录与开发调试

先用 `uv run --locked python -m serial.tools.list_ports -v` 确认目标端口。两款设备首刷都从 `0x0` 写入各自的 `factory.bin`，会清除配置。先按对应指南验证型号、安全状态并完整备份。

- **微雪旧版迁移**：严格按[包内说明](waveshare-175c.md)操作。离线工具要求已核对的 32 MiB 完整备份、空白高区、原版低区布局和独立确认的实际运行地址。核对启动记录两扇区和活动镜像后，只写引导程序、分区表和当前 `app0`（`0x10000`）或 `app1`（`0x650000`），全片回读确认 NVS、绑定、照片和另一槽未被覆盖。断电可能导致无法启动，须用原机备份恢复。不能确认时停止。
- **StopWatch 开发调试**：仅当已经使用本项目默认 16 MB 分区、确认从 `0x10000` 启动，且未启用安全启动或 Flash 加密时，可用 `uvx --from esptool==5.7.0 esptool --chip esp32s3 -p /dev/cu.usbmodem2101 write-flash 0x10000 firmware/.pio/build/m5stack-stopwatch/firmware.bin` 仅写应用。替换示例端口。

**OTA 之后不要假定活动分区仍在 `0x10000`。** 先核对分区表、当前启动槽和镜像大小。不能确定时优先使用表端更新。保留配置需要保留原 NVS 分区和 USB 管理身份，不要整片擦除。

首次从旧架构迁移时，只保留原配网记录中的 Wi-Fi 列表、首选项和 USB 管理密钥，清除旧首页标签、旧服务地址与选路。此迁移单向执行，刷回旧应用不能恢复旧配置。

## 唤醒照片

`photo.h` 定义 466×466 RGB565 小端格式、64 字节头、CRC32 和双槽存储；`photo.cpp` 使用现有 `spiffs` 数据分区（3.375 MiB，槽位各 512 KiB），不修改分区表。屏幕绘制须以 `rgb565_t` 传给 M5GFX，不能直接传 `uint16_t*`，否则通道字节序会被颠倒。`make test` 运行 `tests/photo.cpp` 验证 CRC、损坏回退和 2 秒状态机，`tests/face.cpp` 校验照片绘制后的颜色。桌面工具 `uv run --locked python -m bridge photo <PORT> set <图片>` 支持 JPEG/PNG/WebP、≤8 MiB、边长 256–4096，自动裁切缩放后分块上传。2.1.4 起 USB 照片编辑接受电脑管理的身份和表上自建的管理身份（`configured=false`、`local=true`），仅拒绝没有任何管理身份的手表；照片命令没有密钥校验，任何连接 USB 的电脑都能修改照片。2.1.6 起表上自建身份的手表也接受明文 `wifiLocal` 管理命令（扫描、列表、带密码加入新网络、切换、设首选、删除），电脑写入过密钥的手表仍使用加密的 `wifiChallenge`/`wifi` 通道。绑定 VibeRing 时工作台也要求上传同规格照片，并通过 WSS 的 `welcome.photoRev` 与 `photo.get` 同步。

## 刷写后验证

运行 `make status PORT=/dev/cu.usbmodem2101`，替换为实际串口。先核对 `version`、`boardId` 和 `ota`：本分支的 `m5stack-stopwatch` 和 `waveshare-175c` 均应为 `ota=true`。这些字段表示当前固件目标，不替代机身核对。已绑定设备应先恢复 `bound=true`，在工作台可达且首份快照到达后变为 `online=true`。首次使用见[账号绑定](../docs/介绍.md#首次连接)，异常见[诊断顺序](../docs/INTERNAL_README.md#usb-诊断顺序)。

两款设备都可在重启前运行 `make diagnostics PORT=/dev/cu.usbmodem2101`，读取 RAM 中最近 56 条事件。不含音频或用户文本，重启即丢失。

首页长按表盘中心约 0.8 秒进入「设置 → 连接」。确认授权状态是「已绑定」，而非「已绑定·仅本次」。首次从未持久化授权的旧版升级需重新配对一次。验证恢复时不要点击「解除绑定」；主动解绑需要再次确认，以工作台返回 HTTP 204 为准。

## 原生界面验证

安装 SDL2、`pkg-config` 并构建过一次固件后，在仓库根目录执行以下命令。测试数据不访问真实设备或工作台，输出保存在 `firmware/.build/`。

```sh
make -C firmware -f tests/face.mk wifi-panel
make -C firmware -f tests/face.mk swim
```

第一项检验键盘焦点、试连请求、信号图标和圆弧像素；第二项生成 `track-swim.gif`。桌面渲染可验证布局，真机帧率、触控手感和网络恢复需另行验证。参见[交互设计](../docs/interaction-design.md)与[真机验收](../docs/harness-integration-spec.md#开发环境验收清单)。
