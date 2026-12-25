# VibeRing v2.1.9 · 运行架构与研发说明

手表通过 Wi-Fi 直连 Zenava Harness。工作台负责设备授权、会话快照、语音转写与命令仲裁；手表负责网络选择、界面、音频采集和本地确认。电脑端只通过 USB 初始化和管理网络，不参与运行时转发。

[交互设计与截图](interaction-design.md) · [接入协议与验收](harness-integration-spec.md) · [构建与刷写](../firmware/README.md)

## 从上电到可操作

1. **恢复本地身份。** `transportBegin()` 先加载管理密钥和无线网络，再执行 `zenava::begin()`。没有配网记录时先短暂打开射频取硬件随机数，生成本机管理密钥并以带 `local` 标记的配网记录保存；已有记录但读不出时不覆盖。本地刷新凭据可读时，`bound` 可以先于联网变为真。此时没有可用的访问令牌。
2. **建立网络并校时。** 从首选 Wi-Fi 开始，关联并获取地址后 `wifi` 为真。冷启动先完成 SNTP 校时，确保 TLS 能检查证书有效期。此阶段不推断工作台授权结果。
3. **检查固件。** 开机检查在账号刷新前进行。校验通过的新镜像切换启动分区并重启；没有新版或检查失败则继续认证。手动检查通过同一个网络任务串行处理，不在界面线程下载。
4. **恢复账号。** 已绑定设备刷新令牌；未绑定设备等用户发起短码流程。网关拒绝、授权明确失效、刷新结果未知三种情况分别处理，见[授权与连接](harness-integration-spec.md#授权与连接)。
5. **同步会话。** WSS 握手后用 `welcome.caps` 确定本次能力。收到并应用首份完整快照才允许操作。网络切换会废弃旧连接编号和旧交互状态，不能用上一次的审批卡继续提交。

### 为什么 Wi-Fi 已连接，任务仍不可用

<p align="center">
  <img src="images/v2.0.4/restricted.png" width="300" alt="同一绑定在受限网络上刷新授权被拒绝，设备保留绑定">
  <img src="images/v2.0.4/online.png" width="300" alt="切回允许访问的网络并恢复同步后，连接页显示 Zenava 在线">
</p>

左图的 `configured`、`wifi` 和 `bound` 均可为真，但 `online` 为假。右图表示已在当前连接收到会话快照。不要把 `bound` 当作在线标志，也不要因为 `online=false` 就清空本地凭据。以上为示例数据，不是线上诊断记录。

## 固件边界

- `firmware/src/transport.cpp`：网络任务独占无线电、HTTPS 和 WSS。主循环处理 USB 命令、Wi-Fi 配置落盘和表盘。Wi-Fi 切换会结束旧会话，收发帧携带本地连接编号，旧帧不会进入下一条连接。
- `zenava_auth.cpp`、`zenava_auth_logic.h`、`zenava_ca.h`：固定开发主机和 CA，校时后验证证书链、主机名和期限。设备码与访问凭据不进入显示、日志、USB 或 URL。开机先恢复刷新令牌，联网校时后换取新的访问令牌。
- `zenava_storage.h`：普通板以管理密钥（USB 写入或本机生成）为密钥材料，使用 HMAC-SHA256 和独立用途标签、出厂 MAC 派生 AES-256-GCM 密钥。每次轮换使用新的 96 位随机数，以部署主机名为附加认证数据，整条记录写入 `watch-net/zenava-v1`。格式独立于固件版本。管理密钥也在 Flash 中，不能抵御整片读取。已同时开启 Flash 和 NVS 加密的设备沿用 `zenava-dev-v1/refresh`。
- `ota.cpp`、`ota_logic.h`：开机联网校时后自动检查并安装新版。「系统」页也可请求手动检查；网络任务释放 WSS、读取清单后恢复会话，只有用户长按 B 确认才下载本次展示的版本。两条路径共用同源 HTTPS、大小和 SHA-256 校验，流式写入非活动 OTA 应用分区，不修改 NVS。更新服务返回 401/403 不触发 Zenava 解绑。
- `zenava_socket.cpp`、`companion_wire.h`：WSS Upgrade 校验、客户端掩码、下行分片和控制帧。上行文本最多 32 KiB，二进制仅限 640 字节的录音帧。下行按完整消息限制在 192 KiB。
- `companion.h`、`main.cpp`：按会话 `id` 维持选择，写入同时校验 `turn` 和请求标识。权限变化、断线或请求替换时清除旧的交互状态。
- `connection.h`、`settings.h`：将网络阶段映射为可见提示，区分无线强度、访问受限和云端状态；将触屏、单键和组合键归一为界面事件。
- `dial.cpp`、`dial.h`、`motion.h`：绘制 RGB565 表盘，按状态选取圆弧颜色和流光周期。动效只读取状态，不推进任务、不触发网络请求。动画路径复用中心文字和半行像素缓冲，不逐帧分配整屏遮罩。
- `voice.cpp`、`dictation.cpp`：麦克风采集和草稿确认状态机。录音的流 ID 与最终续问的命令 ID 独立。30 秒档可重试，120/300 秒档循环使用 250 帧，网络队列复制成功后释放槽位。续问默认先核对，可选自动提交；答题始终单独核对。
- `photo.h`、`photo.cpp`：主人唤醒照片的双槽 Flash 存储（复用未使用的 `spiffs` 分区）、CRC32 校验、USB/WebSocket 上传暂存和 2 秒唤醒首屏状态。解绑时清除；照片不进入 NVS 任务缓存。
- `wifi_storage.h`、`wifi_radio.h`、`wifi_panel.cpp`：网络资料迁移、离线重连、异步扫描、试连和表端键盘。`bridge/` 是历史保留的 Python 模块名，仅提供 USB 命令和窗口。

## USB 诊断顺序

在可信电脑上运行 `make status PORT=<实际串口>`，把占位符换成端口名。先看 `version`，再定位第一个未满足的条件：

1. `configured=false`：电脑没有管理密钥。`local=true` 时手表使用自己生成的密钥，可以继续往下排查；2.1.6 起电脑通过 USB 明文 `wifiLocal` 通道管理 Wi-Fi，只有希望使用加密 USB 管理通道时才[初始化 USB](desktop-install.md)。两者都为 `false` 说明配网记录不可读或密钥生成失败。
2. `wifi=false`：结合 `reason`、`attempts` 排查无线连接。201 为未找到热点，202 为认证失败，204 为连接超时。连上后 `rssi` 单位为 dBm，0 表示未知。
3. `accessRestricted=true`：对照 `authStage` 和 `authHttp`。`device`、`poll`、`refresh`、`revoke` 和 `handshake` 分别对应申请、确认、刷新、解绑和 WSS 握手。先检查部署访问策略，不能从 403 单独推断用户拒绝授权。
4. `bound=false`：核对是否首次使用、授权失效或本地记录不可读。显示「安全存储错误」时保留原记录，不要反复初始化。
5. `bound=true`、`online=false`：检查 `phase` 是否仍在校时、更新、刷新、握手或等待快照。`snapshots` 是累计计数，不能单独证明当前连接在线。

排查记录只保留必要的状态字段。不要输出令牌、配对短码、密码、原始任务、音频或完整审批参数。

## 发布与上架

1. **分支推送。** [firmware.yml](../.github/workflows/firmware.yml) 在任意分支推送或手动运行时，于 ubuntu-24.04 执行 `make firmware` 和 `make test`，再用 `firmware/tools/package_release.py` 打出 `VibeRing-v<版本>-factory.zip`、`VibeRing-v<版本>-ota.bin`、`ota.json` 和 `SHA256SUMS`，作为 `vibering-stopwatch` 产物保留 14 天。分支产物可用于验证，但不会发布。
2. **合并与版本。** 每个交付版本先递增 `pyproject.toml` 的补丁位、同步 `uv.lock` 并重新构建，`make firmware` 会把该版本写进镜像。合并到 `main` 后同样再跑一次构建，但合并本身不产生正式版。
3. **标签发布。** 只有推送与 `pyproject.toml` 一致的 `vX.Y.Z` 标签才创建 GitHub Release：工作流校验 `SHA256SUMS`，用 `gh release create` 附上首刷包和 OTA 镜像。标签不匹配、镜像校验失败、分区布局不符或 OTA 文件超过 6 MiB 都会阻止发布。
4. **自动上架。** GitHub Release 之后，仓库外还有一条 CI/CD 流水线把 `*-ota.bin` 与清单发布到 Harness，设备只从 latest 接口取清单。这一步不在本仓库配置里，不需要人工上传 `ota.bin`，也不要手工改清单绕过它；触发时机以那条流水线为准，发布后可能有一小段延迟。
5. **核对。** 用设备当前版本请求清单，返回的 `version` 与 `ota.json` 一致即为已上架，只有严格更高的版本才会让手表提示安装：

```sh
curl -s -H 'X-VibeRing-Version: <手表当前版本>' \
  https://zenava-harness-dev.hs-sh.tinetcloud.com/api/companions/firmware/latest
```

发布前先确认目标环境，再推送标签：手表开机联网后可能自动升级，撤销一次错误上架比阻止一次发布难。

## 开发与验证

按[固件说明](../firmware/README.md)准备开发环境。`make firmware` 使用 `pyproject.toml` 的版本号；`make test` 运行 Python 用例和固件主机测试。测试不会请求真实账号授权。更新设备静态文案时，使用现有 Noto Sans SC 归档和 `uv run --script firmware/tools/dial_type.py` 刷新 VLW 字形，原始归档校验值见脚本。

安装 SDL2 和 `pkg-config` 后，执行 `make -C firmware -f tests/face.mk swim` 可在 `firmware/.build/track-swim.gif` 检查五种任务状态的运动。该目标使用独立测试数据，不覆盖文档截图。更新图文资料时使用虚构数据，保留原图，核对文字、焦点与按键行为后再引入新版本截图。
