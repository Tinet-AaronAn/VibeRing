# VibeRing v2.3.0 固件

每次交付新的固件改动（包括本地真机测试）都要先递增版本号，默认升补丁位，同步 `pyproject.toml` 和 `uv.lock` 后重新构建。刷写后通过 USB 回读 `version`，确认与本次构建一致。

两款设备均为 ESP32-S3、8 MB OPI PSRAM、466 × 466 圆屏。先核对机身、板型和物理 Flash 容量，再选镜像。**不要混刷或将两个包解压到同一目录。**

- `m5stack-stopwatch`：M5Stack StopWatch，16 MB Flash。[首次烧录](../docs/first-flash.md)用 `VibeRing-v2.3.0-factory.zip`，已装 VibeRing 优先使用 Harness OTA。
- `waveshare-175c`：Waveshare ESP32-S3-Touch-AMOLED-1.75C，32 MB Flash，使用前 16 MiB。[首刷和升级](waveshare-175c.md)只用 `VibeRing-v2.3.0-waveshare-175c-usb.zip`，不接入 OTA。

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

1. 准备正式版时修改 `pyproject.toml` 的 `project.version`（不带 `v`），运行 `uv lock` 同步 `uv.lock`，提交并推送，确认分支构建和真机验收通过。已经发过的版本不要复用；只有更高版本才能触发 OTA。
2. 在两款设备均验收过的提交上打标签并推送。例：项目版本为 `2.3.0` 时，执行 `git tag -a v2.3.0 -m "VibeRing v2.3.0"`，再执行 `git push origin v2.3.0`。不要重推或移动已发布的标签。
3. 从 [Releases](https://github.com/Tinet-AaronAn/VibeRing/releases) 下载附件并核对 `SHA256SUMS`。两个 ZIP 均含各自的 `factory.bin`、`SHA256SUMS` 和 `README.md`；只有微雪包另含 `application.bin`。仅 StopWatch 的 `VibeRing-v2.3.0-ota.bin` 和 `ota.json` 供 Harness 分发。

`ota.json` 记录应用的 `version`、`file`、`size`（字节）和 `sha256`，**不是手表可直接使用的清单**。Harness 需托管 `*-ota.bin`，在 [latest 接口](../docs/harness-integration-spec.md#固件-ota-更新)提供对应的同源 `url`、版本、大小与摘要，不可跳转 GitHub。本仓库的 GitHub Actions 不负责上架：分支或合并后它只编译、测试并留档构建产物，正式版按标签发布 GitHub Release；把 `*-ota.bin` 与清单发布到 Harness 的是仓库外另一条 CI/CD 流水线，不需要人工上传，触发时机以那条流水线为准。上架是否生效以 latest 接口返回的 `version` 为准，不要手工改清单。发布到 Harness 前务必核对环境；手表开机联网后可能自动升级。

本地复现：在仓库根目录依次运行 `make firmware`、`make test`、`uv run --locked python firmware/tools/package_release.py`。输出在 `firmware/.build/release/`；可加 `--tag vX.Y.Z` 模拟标签校验。该流程不连接手表。

## StopWatch：从表上更新

<p align="center">
  <img src="../docs/images/v2.0.4/settings.png" width="290" alt="设置首页：点击左侧系统或底部的 v2.0.4">
  <img src="../docs/images/v2.0.4/system.png" width="290" alt="更新与诊断：首行检查更新，下面显示 Wi-Fi、原因码和链路">
</p>

上图保留 StopWatch v2.0.4 示例。可在「设置 → 系统」检查更新。短按 A 切换行，长按 A 返回。选中首行后短按 B 检查，出现新版本提示时长按 B 约 0.8 秒才开始安装。开机联网校时后仍会执行自动更新检查。显示「服务未授权」时核对更新接口的访问策略，不要清除设备绑定。

## 首次烧录与开发调试

先用 `uv run --locked python -m serial.tools.list_ports -v` 确认目标端口。两款设备首刷都从 `0x0` 写入各自的 `factory.bin`，会清除配置。先按对应指南验证型号、安全状态并完整备份。

- **微雪**：严格按[包内说明](waveshare-175c.md)操作。仅限原 VibeRing 1.75C 的 16 MiB 布局，且已核实当前从 `app0`（`0x10000`）启动时，才可写 `application.bin` 保留 NVS。没有在线更新或自动切槽。
- **StopWatch 开发调试**：仅当已经使用本项目默认 16 MB 分区、确认从 `0x10000` 启动，且未启用安全启动或 Flash 加密时，可用 `uvx --from esptool==5.7.0 esptool --chip esp32s3 -p /dev/cu.usbmodem2101 write-flash 0x10000 firmware/.pio/build/m5stack-stopwatch/firmware.bin` 仅写应用。替换示例端口。

**OTA 之后不要假定活动分区仍在 `0x10000`。** 先核对分区表、当前启动槽和镜像大小。不能确定时优先使用表端更新。保留配置需要保留原 NVS 分区和 USB 管理身份，不要整片擦除。

首次从旧架构迁移时，只保留原配网记录中的 Wi-Fi 列表、首选项和 USB 管理密钥，清除旧首页标签、旧服务地址与选路。此迁移单向执行，刷回旧应用不能恢复旧配置。

## 唤醒照片

`photo.h` 定义 466×466 RGB565 小端格式、64 字节头、CRC32 和双槽存储；`photo.cpp` 使用现有 `spiffs` 数据分区（3.375 MiB，槽位各 512 KiB），不修改分区表。屏幕绘制须以 `rgb565_t` 传给 M5GFX，不能直接传 `uint16_t*`，否则通道字节序会被颠倒。`make test` 运行 `tests/photo.cpp` 验证 CRC、损坏回退和 2 秒状态机，`tests/face.cpp` 校验照片绘制后的颜色。桌面工具 `uv run --locked python -m bridge photo <PORT> set <图片>` 支持 JPEG/PNG/WebP、≤8 MiB、边长 256–4096，自动裁切缩放后分块上传。2.1.4 起 USB 照片编辑接受电脑管理的身份和表上自建的管理身份（`configured=false`、`local=true`），仅拒绝没有任何管理身份的手表；照片命令没有密钥校验，任何连接 USB 的电脑都能修改照片。2.1.6 起表上自建身份的手表也接受明文 `wifiLocal` 管理命令（扫描、列表、带密码加入新网络、切换、设首选、删除），电脑写入过密钥的手表仍使用加密的 `wifiChallenge`/`wifi` 通道。绑定 VibeRing 时工作台也要求上传同规格照片，并通过 WSS 的 `welcome.photoRev` 与 `photo.get` 同步。

## 刷写后验证

运行 `make status PORT=/dev/cu.usbmodem2101`，替换为实际串口。先核对 `version`、`boardId` 和 `ota`：`m5stack-stopwatch` 为 `true`，`waveshare-175c` 为 `false`。这些字段表示当前固件目标，不替代机身核对。已绑定设备应先恢复 `bound=true`，在工作台可达且首份快照到达后变为 `online=true`。首次使用见[账号绑定](../docs/介绍.md#首次连接)，异常见[诊断顺序](../docs/INTERNAL_README.md#usb-诊断顺序)。

两款设备都可在重启前运行 `make diagnostics PORT=/dev/cu.usbmodem2101`，读取 RAM 中最近 56 条事件。不含音频或用户文本，重启即丢失。

首页长按表盘中心约 0.8 秒进入「设置 → 连接」。确认授权状态是「已绑定」，而非「已绑定·仅本次」。首次从未持久化授权的旧版升级需重新配对一次。验证恢复时不要点击「解除绑定」；主动解绑需要再次确认，以工作台返回 HTTP 204 为准。

## 原生界面验证

安装 SDL2、`pkg-config` 并构建过一次固件后，在仓库根目录执行以下命令。测试数据不访问真实设备或工作台，输出保存在 `firmware/.build/`。

```sh
make -C firmware -f tests/face.mk wifi-panel
make -C firmware -f tests/face.mk swim
```

第一项检验键盘焦点、试连请求、信号图标和圆弧像素；第二项生成 `track-swim.gif`。桌面渲染可验证布局，真机帧率、触控手感和网络恢复需另行验证。参见[交互设计](../docs/interaction-design.md)与[真机验收](../docs/harness-integration-spec.md#开发环境验收清单)。
