# VibeRing v2.7.0 · 运行架构与研发说明

M5Stack StopWatch（16 MB）与 Waveshare ESP32-S3-Touch-AMOLED-1.75C（32 MB）均通过 Wi-Fi 直连 Zenava Harness。工作台负责设备授权、会话快照、语音转写与命令仲裁；设备负责网络选择、466 × 466 圆屏界面、音频采集和本地确认。电脑端通过 USB 管理网络、照片、诊断和刷写，不参与运行时转发。

[交互设计与截图](interaction-design.md) · [接入协议与验收](harness-integration-spec.md) · [构建与刷写](../firmware/README.md)

## 从上电到可操作

1. **恢复本地身份。** `transportBegin()` 先加载管理密钥和无线网络，再执行 `zenava::begin()`。没有配网记录时先短暂打开射频取硬件随机数，生成本机管理密钥并以带 `local` 标记的配网记录保存；已有记录但读不出时不覆盖。本地刷新凭据可读时，`bound` 可以先于联网变为真。此时没有可用的访问令牌。
2. **建立网络并校时。** 从首选 Wi-Fi 开始，关联并获取地址后 `wifi` 为真。冷启动先完成 SNTP 校时，确保 TLS 能检查证书有效期。此阶段不推断工作台授权结果。
3. **按板型检查固件。** 两款设备开机后都在账号刷新前检查各自的 OTA 清单。校验通过的新镜像切换启动分区并重启；没有新版或检查失败则继续认证，不回退到其他通道。
4. **恢复账号。** 已绑定设备刷新令牌；未绑定设备等用户发起短码流程。网关拒绝、授权明确失效、刷新结果未知三种情况分别处理，见[授权与连接](harness-integration-spec.md#授权与连接)。
5. **同步会话。** WSS 握手后用 `welcome.caps` 确定本次能力。收到并应用首份完整快照才允许操作。网络切换会废弃旧连接编号和旧交互状态，不能用上一次的审批卡继续提交。

### 为什么 Wi-Fi 已连接，任务仍不可用

<p align="center">
  <img src="images/v2.0.4/restricted.png" width="300" alt="同一绑定在受限网络上刷新授权被拒绝，设备保留绑定">
  <img src="images/v2.0.4/online.png" width="300" alt="切回允许访问的网络并恢复同步后，连接页显示 Zenava 在线">
</p>

左图的 `configured`、`wifi` 和 `bound` 均可为真，但 `online` 为假。右图表示已在当前连接收到会话快照。不要把 `bound` 当作在线标志，也不要因为 `online=false` 就清空本地凭据。以上为 StopWatch v2.0.4 的示例，不是线上诊断记录。

## 固件边界

- `firmware/src/transport.cpp`：网络任务独占无线电、HTTPS 和 WSS。主循环处理 USB 命令、Wi-Fi 配置落盘和表盘。Wi-Fi 切换会结束旧会话，收发帧携带本地连接编号，旧帧不会进入下一条连接。
- `zenava_auth.cpp`、`zenava_auth_logic.h`、`zenava_ca.h`：固定开发主机和 CA，校时后验证证书链、主机名和期限。设备码与访问凭据不进入显示、日志、USB 或 URL。开机先恢复刷新令牌，联网校时后换取新的访问令牌。
- `zenava_storage.h`：普通板以管理密钥（USB 写入或本机生成）为密钥材料，使用 HMAC-SHA256 和独立用途标签、出厂 MAC 派生 AES-256-GCM 密钥。每次轮换使用新的 96 位随机数，以部署主机名为附加认证数据，整条记录写入 `watch-net/zenava-v1`。格式独立于固件版本。管理密钥也在 Flash 中，不能抵御整片读取。已同时开启 Flash 和 NVS 加密的设备沿用 `zenava-dev-v1/refresh`。
- `board_identity.h`：编译期确定 `boardId`，用于 USB 状态、OAuth device 请求头、WSS `hello` 和 OTA 路径。字段约定见[授权与连接](harness-integration-spec.md#授权与连接)。
- `ota.cpp`、`ota_logic.h`、`ota_target.h`、`ota_cache.h`：开机自动检查和安装，手动安装需长按 B（微雪为 PWR）确认。按板型和版本核对同源路径、镜像标记、大小和 SHA-256。微雪扩展布局先落缓存再安装，其余直接流式写入非活动应用分区，不修改 NVS。更新服务返回 401/403 不触发 Zenava 解绑。
- `ws_board.cpp`、`ws_display.cpp`、`ws_audio.cpp`：微雪独立的供电、触控、显示和音频适配。2.3.x 及更早版本需[用 USB 迁移一次](../firmware/waveshare-175c.md)，以后走微雪独立 OTA。OTA 后严禁假定活动槽仍为 `app0`。
- `zenava_socket.cpp`、`companion_wire.h`：WSS Upgrade 校验、客户端掩码、下行分片和控制帧。上行文本最多 32 KiB，二进制仅限 640 字节的录音帧。下行按完整消息限制在 192 KiB。
- `companion.h`、`main.cpp`、`retention.h`：实时任务和只读预览分开。按会话 `id` 维持选择，写入同时校验 `turn` 和请求标识。断线或请求替换时清除旧的交互状态，权限变化时清除预览。
- `connection.h`、`settings.h`：将网络阶段映射为可见提示，区分无线强度、访问受限和云端状态；将触屏、单键和组合键归一为界面事件。
- `dial.cpp`、`dial.h`、`motion.h`：绘制 RGB565 表盘，按状态选取圆弧颜色和流光周期。动效只读取状态，不推进任务、不触发网络请求。动画路径复用中心文字和半行像素缓冲，不逐帧分配整屏遮罩。
- `voice.cpp`、`dictation.cpp`：麦克风采集和草稿确认状态机。录音的流 ID 与最终续问的命令 ID 独立。30 秒档上传超时可重试，120/300 秒档共用 12 秒环形缓冲（600 帧），网络队列复制成功后释放槽位；积压时加速追赶。续问默认先核对，可选自动提交；答题始终单独核对。
- 语音输入：`main.cpp` 中长按表盘中心进入语音输入页，按快照 `active` 对齐焦点并显示当前对焦会话名；对齐且可写才允许开始。录音复用 `dictation.cpp`，新增输入模式（`forInput`）：界面与取消同续问，收到 `draft` 后跳过核对，直接发送 `input.insert`，回执后显示「已写入 / 已排队」。首页下滑进入设置首页。
- `photo.h`、`photo.cpp`：主人唤醒照片的双槽 Flash 存储（复用未使用的 `spiffs` 分区）、CRC32 校验、USB/WebSocket 上传暂存和 2 秒唤醒首屏状态。解绑时清除；照片不进入 NVS 任务缓存。
- `wifi_storage.h`、`wifi_radio.h`、`wifi_panel.cpp`：网络资料迁移、离线重连、异步扫描、试连和表端键盘。`bridge/` 是历史保留的 Python 模块名，仅提供 USB 命令和窗口。

## 微雪扩展存储

`extended_storage.cpp` 只在兼容的 32 MiB Flash、引导容量、分区和高地址读回检查均通过时启用五个数据分区。高地址不执行应用、不做内存映射。旧分区表和 StopWatch 保持原有行为。普通 OTA 不写引导程序和分区表。

- `private_cache.cpp` 把语音和会话分成 64 KiB 槽。以本机 USB 管理密钥、设备 MAC 和每次绑定独立的随机盐派生 AES-256-GCM 密钥，校验用途、槽号、绑定、时间、长度及密文。先写密文、最后提交认证头。缺少密钥或有效时间时不恢复、不改存明文。解绑或授权范围改变后废弃旧绑定的缓存密钥材料；空闲时逐槽回收过期记录头。未启用硬件加密时，全片备份同时含 NVS 和缓存，必须按敏感数据保管，不能把逻辑失效视为物理擦除。
- `history_cache.cpp` 在 48 个槽间轮转完整快照。最多 64 条标题、回复预览和阅读偏移，每条按最后确认时间保留最多 7 天。没有可重放的审批或答题凭据。`voice_cache.cpp` 用 1 个清单槽和 63 个 PCM 槽，限一段、126 秒、15 分钟。正常录音用 PSRAM；仅重试时按块保存，清单最后提交。成功、取消、过期、轮次或题目变化后不再重传。
- `photo_album.h` 保留低区双槽主图，高区保存 USB 照片轮换资源，详见[照片管理](photo-resources.md)。照片按 CRC 检查，不加密。

## USB 诊断顺序

在可信电脑上运行 `make status PORT=/dev/cu.usbmodem2101`，替换实际端口。先核对 `version`、`boardId` 和 `ota`：本分支的 `m5stack-stopwatch` 和 `waveshare-175c` 均应报告 `ota=true`。这些字段说明运行中的固件目标，不能代替刷写前的实物核对。然后定位第一个未满足的条件：

1. `configured=false`：电脑没有管理密钥。`local=true` 时手表使用自己生成的密钥，可以继续往下排查；2.1.6 起电脑通过 USB 明文 `wifiLocal` 通道管理 Wi-Fi，只有希望使用加密 USB 管理通道时才[初始化 USB](desktop-install.md)。两者都为 `false` 说明配网记录不可读或密钥生成失败。
2. `wifi=false`：结合 `reason`、`attempts` 排查无线连接。201 为未找到热点，202 为认证失败，204 为连接超时。连上后 `rssi` 单位为 dBm，0 表示未知。
3. `accessRestricted=true`：对照 `authStage` 和 `authHttp`。`device`、`poll`、`refresh`、`revoke` 和 `handshake` 分别对应申请、确认、刷新、解绑和 WSS 握手。先检查部署访问策略，不能从 403 单独推断用户拒绝授权。
4. `bound=false`：核对是否首次使用、授权失效或本地记录不可读。显示「安全存储错误」时保留原记录，不要反复初始化。
5. `bound=true`、`online=false`：检查 `phase` 是否仍在校时、更新、刷新、握手或等待快照。`snapshots` 是累计计数，不能单独证明当前连接在线。

两板均可用 `make diagnostics PORT=/dev/cu.usbmodem2101` 读 RAM 中最近 56 条事件。每条含开机后的毫秒数、事件名和两个数值，不含音频或用户文本，重启即丢失。复现后先读取，再重启或运行可能重置设备的烧录工具。排查记录不要附带令牌、短码、密码、原始任务或审批参数。

微雪 `extendedStorage=true` 时，`make flash-diagnostics PORT=/dev/cu.usbmodem2101` 另读最近 16 条已提交事件，含 `boot` 重启原因、`wifi` 断连原因、`ota` 检查或安装阶段、错误码、HTTP 状态、进度与重试次数。`available=false` 表示日志分区不可用或读写失败。日志环占前 960 KiB，末尾 64 KiB 留给 OTA 检查点和扩展。`otaError=cache` 时先记录 `otaCode`，不要擦除设备重试。

## 发布与上架

1. **分支推送。** [firmware.yml](../.github/workflows/firmware.yml) 在分支推送或手动运行时执行 `make firmware` 和 `make test`，用 `firmware/tools/package_release.py` 打包两款固件和 `SHA256SUMS`，作为 `vibering-firmware` 产物保留 14 天，不创建正式版。
2. **后台先行。** 先部署兼容新旧设备的 Harness 后台，支持型号上报、分板清单和镜像托管。保留无型号的旧接口、`ota.json` 和 `VibeRing-vX.Y.Z-ota.bin`，仅供旧版 StopWatch 升级。
3. **标签发布。** 合并到 `main` 不发版。完成两板验收后，只有推送与 `pyproject.toml` 一致的 `vX.Y.Z` 标签才创建 GitHub Release，详见[八个附件](../firmware/README.md#github-actions-打包与发布)。
4. **分板上架。** GitHub 发布不代表 Harness 已上架。外部流水线按 `ota-boards.json` 索引校验并托管各板镜像，再生成对应的[设备清单](harness-integration-spec.md#固件-ota-更新)。先在测试环境核对，再按板型分批放量。两板开机联网后都可能自动升级。
5. **核对。** 分别将 `board` 设为 `m5stack-stopwatch` 和 `waveshare-175c`，用对应手表的当前版本请求清单。核对 `boardId`、`version`、`url`、`size`、`sha256` 与索引及实际镜像一致，不能只看版本号：

```sh
board=waveshare-175c
curl -fsS -H 'X-VibeRing-Version: 2.4.1' \
  "https://zenava-harness-dev.hs-sh.tinetcloud.com/api/companions/firmware/$board/latest"
```

## 开发与验证

按[固件说明](../firmware/README.md)准备开发环境。`make firmware` 使用 `pyproject.toml` 的版本号构建两款固件；`make test` 运行全量 Python 用例和固件主机测试。测试不会请求真实账号授权。更新设备静态文案时，使用现有 Noto Sans SC 归档和 `uv run --script firmware/tools/dial_type.py` 刷新 VLW 字形，原始归档校验值见脚本。

安装 SDL2 和 `pkg-config` 后，执行 `make -C firmware -f tests/face.mk swim` 可在 `firmware/.build/track-swim.gif` 检查五种任务状态的运动。该目标使用独立测试数据，不覆盖文档截图。更新图文资料时使用虚构数据，保留原图，核对文字、焦点与按键行为后再引入新版本截图。
