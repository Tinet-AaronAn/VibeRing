# Zenava Harness · Companion v1 接入与验收

以[部署方的伴随设备接入协议 v1](https://zenava-harness-dev.hs-sh.tinetcloud.com/doc/contributing/companion-protocol.html)为准。设备类型是 `vibering`。账号授权覆盖本部署个人云端近期主会话，不按项目隔离。本文说明设备实现范围，不替代网关契约。

**目标固件：v2.4.1。** M5Stack StopWatch（`boardId=m5stack-stopwatch`）与 Waveshare ESP32-S3-Touch-AMOLED-1.75C（`boardId=waveshare-175c`）共用 Companion v1，OTA 按板型独立分发。微雪用 PWR 代替 B（BOOT 短按息屏/唤醒），没有 A 键。界面行为见[交互设计](interaction-design.md)，USB 状态字段见[诊断顺序](INTERNAL_README.md#usb-诊断顺序)。截图沿用 StopWatch v2.0.4 的测试样例。

## 授权与连接

<p align="center">
  <img src="images/v2.0.4/pair.png" width="290" alt="设备已取得示例 user_code，正在等待用户授权">
  <img src="images/v2.0.4/online.png" width="290" alt="授权完成且已收到当前连接的会话快照">
</p>

左图对应设备码流程中的等待确认阶段；右图同时满足 `bound=true` 和 `online=true`。两者之间还需要领取令牌、建立 WSS 连接、协商能力和同步首份快照。不得以短码消失作为绑定成功的判据。

设备联网并校时后，用户在表端明确发起绑定。固件以表单 POST 到 `/api/companions/oauth/device`，申请 `status preview prompt pcm approval answer`。表上只显示 `user_code`，等待用户在工作台确认。设备遵守 `interval`，收到 `slow_down` 后把后续间隔增加 5 秒，拒绝或过期即停止。用 `/api/companions/oauth/token` 领取或刷新令牌。访问令牌只在内存使用，默认在过期前 60 秒轮换。

两款设备在 `POST /api/companions/oauth/device` 增加三个请求头：`X-VibeRing-Board: <boardId>`、`X-VibeRing-Version: <当前版本>`、`X-VibeRing-OTA: true`。版本为不带 `v` 的 `X.Y.Z`。每次 WSS 建连发送的 `hello` 同样携带 `boardId`、`firmwareVersion` 和 `ota: true`（布尔值），已绑定设备无需重新配对即可上报。后台应兼容未上报这些字段的旧固件。

只加密保存最新的刷新令牌，不保存短码、设备码或访问令牌。重启或升级后先恢复本地绑定，联网校时后先检查固件版本，再刷新授权，成功后才连接 WSS。保存失败时显示「已绑定·仅本次」；读取或认证存储记录失败时显示「安全存储错误」，不覆盖原记录。工作台撤销授权或设备成功解绑后清除本地凭据。

### 授权异常的处理边界

- **申请或轮询受限：** 网关返回普通 HTTP 401/403 时，分别提示申请短码或配对确认受限。轮询明确返回 `access_denied` 时才提示「工作台已拒绝配对」。`authorization_pending` 按间隔继续轮询。
- **刷新被拒绝：** 收到普通 HTTP 401/403 或 `access_denied`，暂停会话并保留本地绑定。重新获得 IP 或点「立即重连」后再刷新。WSS 握手阶段的 HTTP 401/403 记录为 `authStage=handshake`，与会话建立后的关闭码分开处理。
- **刷新明确失效：** `invalid_grant` 或 `expired_token` 表示原授权不可继续使用，清除旧授权并提示重新配对。
- **刷新结果未知：** 请求已经发出但响应丢失，服务端可能已轮换令牌。不重放旧凭据，提示重新配对。

### 会话建立与恢复

只接受预置 HTTPS 主机对应的同源 `wss://…/v1/device`，不接受重定向、查询参数、子协议或压缩扩展。连接后发送 `hello`，业务能力以 `welcome.caps` 为准，每 25 秒发送一次应用层心跳。连接异常按 1、2、4、8、16、30 秒上限加抖动重试。4401 尝试一次刷新，4406 停止自动协商，4410 重新握手并清空旧投影。设备主动解绑使用 `POST /api/companions/revoke`。

## 消息与权限

- 每份 `snapshot` 完整替换实时列表。`hello.taskLimit` 和 `welcome.taskLimit` 同为数字 32 时上限为 32 个主会话，否则为 10 个。`rev` 仅在本次连接内比较。没有 `preview` 时不展示标题、回复或活动摘要。未知状态只读。
- [表盘保留规则](interaction-design.md#会话保留与重启)与实时列表分开。会话缺席立即撤销对应操作，不推断为完成。最近活跃 10 个始终保留，其他 `done`、`error`、`idle` 或 `stopped` 会话按 `endedAt`（Unix 毫秒）计时，缺少时按首次观察时间计时，满 30 分钟才清理。只有在线快照中的 `id` 和 `turn` 可以用于续问；已释放的主会话由新版 Harness 恢复，过期轮次不可复用。
- `watch-net/home-v1` 最多 32 条、每条 64 字节，按最近活动顺序保存简称、会话与轮次指纹、保护顺位和结束时间；旧缓存按保护顺位升级排序。容量不足时依次保留最近 10 个、未结束任务、未过期结果、仅用于防止已过期会话重新出现的计时记录。兼容旧的 560 字节缓存。指纹只用于显示合并，不能作为命令参数。不保存原始 ID、回复、活动、请求或语音草稿。解除或更换绑定、收到 4410 或失去 `preview` 权限时清空。USB `cachedSlots` 不含过期计时记录，`previewSlots` 和 `voiceSlots` 仅统计实时能力。
- 仅有 `preview` 时读取预览。可选的 `project` 仅作未命名会话的项目简称，`previous: true` 表示 `reply` 属于此前轮次。缺少这些字段仍能使用标准快照。断线时同一绑定的最近回复可在内存只读查看，不恢复任何操作卡、录音或答题草稿。
- 仅在已同步、能力允许、会话和请求可唯一确定时启用交互。工具审批使用 `approval`，只允许 `allowed-once` 或 `rejected`。`tool`、`reason`、`args` 分别最多 128、512、2048 个 UTF-16 代码单元，后两项允许一项为空串。表端按实际字宽分页展示，最后一页才可长按确认。超出协议上限、缺字、内容不完整或未下发请求时不允许提交。
- 普通问题使用 `answer`，提交题目 ID 与原始选项标签。支持快捷单选、分页、多选、多题、语音自填和明确跳过，详见[扩展约定](#普通提问扩展)。专用授权卡仍在工作台处理。返回或断线不代表跳过或同意。
- 语音通过 `audio.start` 开启，收到 `ready` 才能发音频。二进制帧为 640 字节、16 kHz、16 位小端单声道 PCM，现有网关最多 1500 帧。120/300 秒档分别需放行 6000/15000 帧，见[网关计划](voice-gateway-plan.md)。`audio.end` 返回的 `draft` 不是指令。用户核对后（自动发送时由设备校验后）用新命令 ID 向原 `task`、`turn` 发送 `prompt`。
- 写入没有明确回执时，4 秒后用原命令 ID 发送 `result` 查询；不修改 ID 重发指令。`accepted` 和 `queued` 不代表任务执行成功。发生 `stale` 时请求新快照，未知结果在工作台核实。

### 主人唤醒照片

绑定 VibeRing 时，工作台在 `POST /api/companions` 的 `decide` 请求中要求携带 `photo`：466×466 RGB565 小端原始位图的规范 Base64，解码后固定 434312 字节，CRC32 为 IEEE 结果。非法照片返回 `invalid_photo`，VibeRing 未上传返回 `photo_required`。其他客户端（模拟表）可不带照片。

存在照片时，`welcome` 顶层增加 `photoRev`（照片 CRC32，无符号整数）。表端本地照片 CRC 与之不同时，按 `photo.get` / `photo.chunk` / `photo.error` 逐块拉取：

- `photo.get`：`{"type":"photo.get","id":"photo-0","offset":0}`，id 符合通用标识限制，offset 为已接收字节数。
- `photo.chunk`：返回同 id、offset、total=434312、crc 和 `data`（最多 16384 字节原始数据的 Base64，约 22 KiB JSON）。
- 表端按 offset 顺序解码写入 PSRAM 暂存，累计校验 CRC32；完整后先写非活动槽并回读校验，再发布头部，最后替换内存中的显示图。任何失败丢弃暂存，保留原照片。
- `photo.error` 的 code 为 `invalid` 或 `missing`，表端停止本次同步。缺少 `photoRev` 时保留本地照片；解绑时清除本地照片。

照片同步不占用 caps，不影响快照、续问、审批、答题和语音。表端 USB 工具仍可用 `photoInfo`、`photoBegin`、`photoChunk`、`photoCommit`、`photoAbort`、`photoClear` 更新同一存储，分块为 2304 字节原始数据，Base64 放在单行 JSON 中。

### 普通提问扩展

复用 Companion v1 的 `question` 和 `answer`，对应[表端作答流程](interaction-design.md#普通提问扩展)。以下约定仅适用于已同步、具备 `answer`、处于 `waiting` 且有唯一有效 `question` 的请求。答题不依赖 `preview` 或 `approval`。没有 `preview` 不显示会话标题、活动或回复。

1. **按整批校验。** `question.items` 编码后最多 8192 字节，1–8 题，题目 `id` 唯一。每题 `options` 可省略，最多 12 项，标签在本题内唯一。按 UTF-16 代码单元计，题目 `id`、`header` 各至多 128，`question` 1024，`detail` 2048，`label` 256，`description` 512。只为当前阅读内容排版；不能用一行宽度或 128 字节限制替代协议上限。缺字段、重复 ID、歧义、不可显示的必要文本或超限时，不截断、猜测或只提交部分题目。
2. **保存草稿。** 每题区分未作答、已有答案、明确跳过。仅在内存中按 `task + turn + question.id` 保存；题目、顺序、选项、说明、`continued` 或授权变化时作废。仅活动或回复更新不影响作答。补答是新请求，不复用旧的选择、录音、长按计时或命令 ID。
3. **区分语音转写与续问。** 语音自填需额外协商 `pcm` 及其依赖 `prompt`。联调确认网关允许在 `waiting` 下为原会话、原轮次启动 `audio.start`；服务不允许时只停用语音入口。按题目 ID 绑定录音，迟到的 `draft` 不得填入其他题。`custom` 去首尾空白后为 1–500 个 UTF-16 代码单元，空白或超限要求重录。不得为自填发送 `prompt`。
4. **按原顺序一次提交。** 提交前重新核对当前快照、能力和请求内容。`request` 原样取 `question.id`；`answers` 每题恰好一项，`selected` 使用原始标签，不用页码、下标或预览文案。单选提交一个标签或 `selected: []` 加 `custom`；`multiSelect: true` 可多选并附 `custom`。仅明确跳过才发空数组且省略 `custom`。整帧序列化后不超过 32768 字节。禁止自动提交、拆批或改用续问补交。
5. **回执。** `accepted` 表示受理，`queued` 表示排队，以新快照为准。`stale` 请求同步，`forbidden` 停用相应能力，`invalid` 提示核对内容。超时沿用原命令 ID 查询一次 `result`；结果不明时不重发。不得在日志或 USB 状态中暴露题目、答案和语音草稿。

举例：用户选择 Excel，跨页勾选两个字段并补充说明，最后明确跳过第三题。只有在复核页长按确认后才发送如下单帧：

```json
{
  "type": "answer",
  "id": "op42",
  "task": "s0",
  "turn": "3",
  "request": "q17",
  "answers": [
    {"id": "format", "selected": ["Excel"]},
    {"id": "fields", "selected": ["日期", "备注"], "custom": "日期按北京时间显示"},
    {"id": "note", "selected": []}
  ]
}
```

**验收用例：**

- 两板均用触屏选择并用 B（微雪为 PWR）确认，StopWatch 另测纯按键。走通快捷单选、12 项跨页多选、8 题回改和无选项自填。两个标签只有末尾不同，须能读完并提交正确原文。验证 8192 字节及各字段上限、超限、重复标签和缺字。
- 仅有 `status answer` 时可答题、不展示预览、不录音。录音被拒、转写为空或超过 500 个代码单元时不丢失已有答案。核对录音松手、采用草稿、翻页、跳过、回改和提前松开确认键均不发 `answer` 或 `prompt`。
- 在录音、复核和长按期间分别模拟撤题、换轮、同 ID 改题、工作台抢先回答、断线和补答。旧请求不能继续发送。模拟回执丢失，验证只查原命令、不重复作答。工具审批和专用授权不得进入普通答题流程。

## 昨日统计（待后端确认的可选扩展）

详见 [Harness 需求与联调样例](harness-daily-stats-request.md)。仅当 `welcome.dailyStats` 明确为 `true` 且首份快照同步完成时，表端才通过当前连接发送只读 `stats.daily`。响应使用独立的 `ack` ID，不参与审批、语音或续问的回执处理。断线、解绑或跨日会清除内存中的统计；表端只持久化成功展示的日期。

## 固件 OTA 更新

**迁移边界：** 旧 `GET /api/companions/firmware/latest`、`ota.json` 和 `VibeRing-vX.Y.Z-ota.bin` 仅兼容旧版 StopWatch。微雪 2.3.x 及更早版本需先[用 USB 迁移一次](../firmware/waveshare-175c.md)。新版两板只请求本板型的清单，缺少板型、错板或接口不可用时均不回退到旧接口或其他型号。

开机联网并完成 SNTP 校时后，设备在认证和 WebSocket 会话建立之前自动检查一次，有新版本时直接安装。用户也可从「设置 → 系统 → 检查更新」发起手动检查。网络任务短暂释放 WebSocket，检查后恢复连接。手动检查只展示新版本，选中首行长按 B（微雪长按 PWR）约 0.8 秒后才安装。

- **版本清单接口：** `GET /api/companions/firmware/<boardId>/latest`。清单与下载请求携带 `X-VibeRing-Version: <当前版本>`，不携带账号凭据。HTTP 401/403 显示「服务未授权」，不影响设备绑定。
- **清单格式（`200 OK` JSON）：** 必须包含 `boardId`（与本机完全一致）、`version`（三段十进制 `X.Y.Z`，无前导零、`v` 或后缀）、`url`、`size`（正整数字节数，上限 6 MiB）和 `sha256`（64 个十六进制字符）。版本按数字逐段比较，只安装严格更高的版本。
- **下载地址：** `url` 的路径必须严格为 `/firmware/<boardId>/VibeRing-vX.Y.Z-<boardId>-ota.bin`，两处板型与版本须与清单一致。允许该绝对路径或同源 HTTPS 完整地址，不接受跨源、重定向、查询参数或片段。
- **中断恢复（下载器 ≥ 2.4.3）：** 首次 GET 返回 `200`，后续 `Range: bytes=N-` 必须返回 `206` 和 `Content-Range: bytes N-(size-1)/size`，如有 `Content-Length` 必须等于剩余长度。保持同一 URL 内容不可变，禁用压缩转换。服务器忽略 Range、错位或跨版本拼接都不能切槽。2.4.3 仅在同一次安装中保留写入句柄、摘要和板型扫描状态。
- **超时与重试：** 清单每次等响应 15 秒，总预算 60 秒；镜像连续 25 秒未读到数据或连接中断可重试，总预算为 90 秒加镜像按 8 KiB/s 下载的时长。临时网络错误和 HTTP 408/429/5xx 最多重试 3 次，依次等待 1/2/4 秒；自动检查与自动安装共用次数。校验、分区和写入错误不重试。失败后重新检查或重启前读取 USB `status` 的 `otaState`、`otaError`、`otaHttp`、`otaCode`、`otaBytes`、`otaTotal`、`otaProgress`、`otaRetries` 和 `otaBytesPerSecond`。
- **镜像校验：** 流式写入非活动应用分区，同时核对字节数、SHA-256 和镜像内唯一的 `VIBERING_TARGET:<boardId>:<version>:END` 标记。标记缺失、重复、错板或版本不符均拒绝切槽；仅改文件名或重算摘要不能替代标记校验。
- **切换与回滚：** 校验通过且 `esp_ota_end` 成功后，才调用 `esp_ota_set_boot_partition` 并重启。新固件启动时调用 `esp_ota_mark_app_valid_cancel_rollback()` 确认有效。异常启动能否回滚取决于实际引导程序和回滚配置，需要独立验证。
- **配置保留与容错：** OTA 全程不擦写 NVS 分区，Wi-Fi 列表、USB 管理密钥、UI 偏好与加密凭据全部保留。清单接口不可达、无更新或下载校验失败时仅结束本次检查，不阻塞后续认证与会话同步。

## 开发环境验收清单

以下操作涉及账号和真实任务，仅用获得许可的测试账号进行。主机模拟测试不等同于完成此清单。两板分别用 `make status PORT=...` 核对 `version`、`boardId`、`ota`。异常时先用 `make diagnostics PORT=...` 读取 RAM 最近 56 条事件，不含音频或用户文本，重启即丢失。

1. 用浏览器模拟表与真表分别绑定，确认设备独立显示。核对两板的 OAuth device 请求头、首次及重连 WSS `hello` 与 USB 状态一致，测试旧版缺字段兼容、拒绝、到期、重复领取、刷新及解绑。
2. 用受限测试授权验证 `status` 不含正文，重新绑定后验证完整能力。断网后重连，在首份快照前应无可操作按钮。
3. 在测试会话产生一个新轮次，核对表盘状态、分页和最新回复。切换轮次或撤回请求时，原来的长按和选择必须失效。
4. 用无副作用的测试任务分别验证批准、拒绝、答题、排队、陈旧目标和同 ID 回执查询。不要在生产会话重放指令。
5. 默认按住说话、30 秒、确认发送：测试 1 秒和 30 秒录音、取消、拥塞和录音时断线。松开 B 或录满后尾传最多 20 秒；发出 `audio.end` 后转写最多等待 35 秒。上传超时可长按 B 重试；转写超时提示重录。测试 StopWatch 长按 A 取消、微雪点按取消和右滑放弃草稿确认，迟到的 `draft` 应无效。草稿未读到底不发送；读完后重新长按 B 约 0.8 秒只发送一次，核对原会话、轮次和完整原文。网关支持时另测 120/300 秒档的 12 秒环形缓冲、抖动后追赶上传，以及溢出后不提交残片。
6. 测试熄屏保活和热点切换。在工作台解绑，确认原会话断开且旧授权不能恢复。
7. 分别验证旧 StopWatch 经旧通道升级、旧微雪按指南用 USB 保留 NVS 迁移，再验证两板各自 OTA。核对 `bound=true`，联网后 `online=true`，工作台仍是同一条设备记录。再重启验证轮换后的凭据可用。解绑后重启，确认 `bound=false`。
8. 在测试环境按板型提供更高版本，验证开机自动升级并保留 Wi-Fi、USB 管理密钥和显示偏好。分别测试接口 404、错板清单、错路径、错长度或摘要、标记缺失或错板，确认不切槽、不回退其他通道且不阻塞会话。OTA 后不得假定从 `app0` 启动。
9. 两板在线时分别手动检查更新，确认未长按 B 或 PWR 前不写分区，退出后会话能恢复。再确认安装，核对进度、重启后版本和绑定。测试无更新、未授权、断网和失败重试。
10. 在获准的测试环境分别模拟申请短码、轮询、刷新和 WSS 握手返回普通 403。检查 `wifi=true`、`online=false`、`authStage` 与实际阶段一致。刷新和握手受限时原绑定应保留，恢复访问后无需重复授权。另测用户拒绝和明确失效，不能混报为网络限制。
11. 用包含进行中、待办、完成、出错和空闲的快照检查[首页状态](interaction-design.md)。关闭动效后颜色和操作仍应正确。同步 6 个会话后缩减到 1 个，再切到空快照，原回复只读且不能提交操作。断网重启只恢复简称，联网后不重复提醒。检查解绑后 `cachedSlots=0`，再次重启不恢复旧简称。
12. 新版云端同步超过 10 个会话，确认第 11 个已结束任务在 30 分钟边界移出、较早的待办仍可进入；释放最近的主会话后用语音续问，核对工作台仍为原会话且只收到一次。另测旧云端十条上限与撤销预览后不能查看旧回复。
13. 两板均用触屏输入测试热点密码，StopWatch 另测纯 A/B 操作。逐一验证大小写、两页符号、空格、退格、返回、连接。7 位时不应发起试连，8 位时提交一次；试连失败后验证原网络仍可使用。
14. 两板分别检查设置圆内「昨日统计」和圆外五区的点击范围、统一行尺寸、超屏列表跟手滑动和边缘阻尼，确认松手不误触。微雪另测电池、熄屏、关机与更新确认互不干扰。
