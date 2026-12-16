# VibeRing · M5Stack StopWatch

在 Mac 上用 Cursor / Grok Build 桌面版开任务，StopWatch 通过 2.4 GHz Wi-Fi 看这些会话。设备不需要 Cursor API Key，也不需要新的 MCP Server。

**当前能力分开看：** 用户级 Hooks 可以采集真实会话事件；未配对的手表和 `make demo` 可演练选择题；原生 Run / Skip、AskQuestion 尚未在真实界面验证。`make start` 只读，绝不会代为批准。原生适配器是实验代码，未验证前不要把它作为离开工位的审批手段。

## 已烧录设备：首次连接

需要 macOS、`uv`、命令行开发工具。把手表用 USB 数据线连接到 Mac，在**自己的交互终端**进入项目目录。不要把 Wi-Fi 密码发给助手、写入源码或放进命令行参数。

1. `make status` 检查设备。默认 `/dev/cu.usbmodem1101`，端口不同时用 `make status PORT=/dev/cu.usbmodemXXXX`，`pair` 同理。未配对时，手表离线展示标有 DEMO 的五项模拟任务。
2. 仅首次在新 Mac 部署时执行 `make init`。默认取 `en0` 的局域网 IPv4，其他网卡用 `make init HOST=192.168.1.20`。已创建 `~/.vibering/config.json` 的机器跳过此步。证书绑定此地址，建议使用固定租约。
3. `make inspect` 检查 Bridge。若未启动，在单独终端执行 `make start` 并保持运行。初次使用 macOS 可能询问本地网络访问。只在受信任的局域网使用，不要把端口映射到互联网。
4. `make pair` 按提示输入 2.4 GHz 网络名与密码（不回显），等待设备保存配置。支持 WPA 个人网络，不支持网页登录和企业 802.1X。配对材料经 USB 写入手表 NVS，Mac 不保存 Wi-Fi 密码。
5. 再执行 `make status`：`configured` 表示已写入配置，`wifi` 表示已连无线，`online` 表示已从 Bridge 收到快照。等 `online=True` 再拔 USB。直接连接时 Mac 可用有线或 5 GHz，但要能从手表所在网段访问 Mac 的 TCP 8765。
6. 若尚未安装状态 Hook，手动运行 `uv run --locked python -m bridge install-hooks`。随后在桌面版发起一轮对话，`make inspect` 应出现任务。仅显示已采集到新事件的会话，不枚举历史聊天。

## 跨网：Mac 留在公司，手表连手机热点

公司 Wi-Fi 的网页认证由 Mac 自己完成，手表使用手机的 2.4 GHz WPA 个人热点，不需要连接公司的 Wi-Fi。需要公司允许使用的独立中继服务器，Mac 和手表各自能访问它；不要把本机 Bridge 的 8765 端口映射到公网。Mac 必须保持唤醒、在线，手机热点要随身且不能自动关停。

1. 已初始化本机配对的用户不需要再运行 `make init`。运行 `uv run --locked python -m bridge relay-init relay.example.org`，替换成获准的实际域名或 IPv4。`make relay-package` 生成不含密钥的服务端压缩包，按[自托管说明](deploy/README.md)交付和部署。默认 Mac 连接 TCP 9443，手表连接 TCP 9442；两个端口都是出站连接的目的端口。
2. 先更新手表固件。`make firmware` 仅构建；同一块已安装本项目分区表的板可以按下方应用分区方式更新，应用镜像选 `vibering-settings-relay.bin` 或本次编译的 `firmware/.pio/build/m5stack-stopwatch/firmware.bin`，不能用旧的诊断版。重启后 `make status` 必须显示 `relayCapable=True`。
3. 停止原来的 Bridge，在一个终端运行 `make relay-demo`。在另一终端运行 `make inspect`，`relay: ready` 表示 Mac 已接入中继；这不表示手表已经在线。
4. 打开手机热点（iPhone 开启“最大兼容性”），USB 接线后在自己的终端运行 `make pair-relay`。输入热点名称和密码。这会替换原热点，仍使用原 Mac 的设备配对凭据。普通 `make pair` 只写直连配置，会移除手表上的中继地址。设备目前一次保存一个 Wi-Fi 网络。
5. 长按 A+B 0.8 秒，进入「连接」选「中继」或「自动」。自动模式从局域网开始，连接失败或中断后轮换尝试已配置的链路，不打断健康连接。切换时旧选择失效，必须收到新快照。`make status` 中 `route` 为 0 自动 / 1 局域网 / 2 中继，`link` 是实际链路。两端都显示 `online` 为真、`link` 为 `relay` 才算跨网接通。
6. 在 DEMO 中试答一道题并确认有回执，再测试热点断开与重连。停止 `make relay-demo` 后，运行 `make relay-start` 接收真实只读任务。要停用中继，停止该进程并恢复 `make start`。中继不改变原生卡片的权限或可用性。

手表和 Mac 间仍然是原来的端到端 WSS，手表经中继时只改变 TCP 目的地，校验的仍是 Mac 证书。Mac 到中继的独立 TLS 1.3 双向认证通道只连接本进程临时创建的回环 WSS 端口。中继不终止手表 WSS、不保存离线消息。中继离线时直连仍可使用。若 Mac 地址变动，`--relay` 模式可仅经中继运行；要恢复直连仍需处理原地址绑定。

## 怎么操作

- 默认设备名和 Wi-Fi 主机名为 `VibeRing`。总览底部显示连接状态和剩余电量，充电时为绿色，未充电且电量不超过 20% 时为红色。
- 默认闲置 15 秒降亮、30 秒熄屏。首次触屏或单键只唤醒；熄屏仍保持联网和同步。在「设置 → 显示 → 自动熄屏」可选 15 秒、30 秒、60 秒、5 分钟或永不。
- 「设置 → 提醒」默认开启「所有消息」，新提交、回复、授权、无正文的任务结束、工具活动、文件编辑和有效回执都会恢复亮度并震动。关闭「所有消息」只保留提交、回复、授权和任务结果提醒；关闭震动总开关仍然亮屏。震动时长可选 0.3、0.5、0.8（默认）、1.2、1.5 秒，可点「试震一次」体验。密集活动合并，心跳、翻页和重复快照不提醒。
- 电源键单击不再复位。要关机，先亮屏，再按住电源键约 2 秒，看到「松开关机」就松手。提前松手取消；硬件双击仍可关机，持续按住约 4 秒会进入下载模式。
- 从 12 点顺时针五个位置，粗弧为当前选择。A 在本页跳过空位切换，B 或点中心打开当前任务。点其他扇区直接进入对应任务，点橙色待办数查看本页最早的待办或跳至有待办的页面。超过五个时，在总览左滑下一页、右滑上一页，底部显示当前页/总页数。
- 每个位置同时显示编号和简称。Mac 在用户提交问题时按 `bridge/hook.py` 的固定词表匹配「自动熄屏」「语音回复」等主题，不发送问题片段。没匹配到时显示项目名和活动类型。标签是分类，不是桌面聊天标题；同类任务仍可能同名。旧会话从下次提交开始匹配。
- 普通详情显示电脑端最新一条助手回复的末尾（最多 180 个字符），从预览第一行开始，每屏最多 5 行。短按 B 或上滑往下读一行，滚到末尾时高亮「已到底」并按提醒设置轻震一次。再按 B 停在最后一屏，下滑回看，短按 A 返回总览。新一轮还没收到回复时，已有内容会标为「此前回复」。授权选择卡优先显示。升级后需重新执行 `uv run --locked python -m bridge install-hooks` 并重启 Bridge，不回填历史记录。
- 蓝色表示本轮活动，橙色表示可选请求，绿色表示本轮正常结束，红色表示本轮出错，灰色表示已停止或未同步。弧长不是完成率。工具失败不一定代表整轮失败。
- 打开授权请求时默认选中「授权」或 Run，按一次 A 切到「拒绝」或 Skip。普通单选题不预选。点选或用 A 切换后，必须另按住 B 约 0.8 秒才能提交；提前松手取消，长按 A 或点返回放弃选择。未配对 DEMO 重启后复位。
- 测试网络往返：在正常 Bridge 退出后运行 `make demo`。手表 Wi-Fi 在线时应收到模拟任务，回答后收到模拟回执。此模式忽略真实 Hook，不会操作 Cursor。退出后用 `make start` 恢复真实状态。
- 设备断线或请求变化时旧选择作废。无回执不自动补发。最近更新的 5 个任务始终保留，不足 5 个则全部保留。其余任务只有在已结束、出错或已停止满 30 分钟后才移除。进行中任务始终保留。重启后按原顺序恢复任务和回复预览，计入关机时长，清理后自动补齐页面。
- 同时按住 A+B 约 0.8 秒进出[设置轮盘](firmware/README.md#设置轮盘)，或在亮屏总览长按表盘中心 0.8 秒进入。离线也可查看原因码、修改连接模式、调节屏幕和震动、隐藏任务内容。两键重叠会优先取消未提交的选择。

## 可选：手表语音跟进

转写在配对的 Mac 上完成。手表只在普通任务详情页按住 B 后录音，松手后经加密连接将 16 kHz 单声道 PCM 发给 Mac。Apple Speech 必须支持本机简体中文离线识别；不使用云端转写，不把音频写入文件。中继只能转发加密流量。

1. 升级手表及 Bridge，重新运行 `uv run --locked python -m bridge install-hooks` 更新已安装的 Hook。
2. 在 Mac 的交互式终端、项目根目录执行 `make voice-authorize`，在系统弹窗中允许 **VibeRing Speech** 使用语音识别。授权和转写都由 macOS 启动同一独立应用，不需要给终端授权。若提示缺少中文离线包，请检查系统听写语言。`native/.build/vibering-speech --check` 只检查，不会申请权限。
3. 停止原 Bridge，在同一 Mac 登录用户下用 `make relay-voice-start` 启动中继语音模式，或用 `make voice-start` 直连。普通 `make start`、`make relay-start`、DEMO、原生审批模式都不开放语音。
4. 在显示「按住 B 说话」的任务详情中，按住 B 约 0.45 秒，看到录音提示后说话，最长 15 秒。松手查看转写，按 A 取消，或再次独立按住 B 0.8 秒确认。超过 48 字、无法完整显示、超时或任务已变化时不提交。隐私模式和选择卡不能录音。

如需尝试从设备直接发送，在配对 Mac 运行 `make send-setup` 和 `make send-authorize`，只为 **VibeRing Send** 开启「设备控制和数据访问」。将目标会话保持在 Cursor 前台，输入框留空，运行 `make send-enable`。只有[会话定位校准](native/README.md#vibering-send语音直发)通过才可启用，随后重启 Bridge。要恢复普通模式，运行 `make send-disable` 并重启 Bridge。

直发模式下，进行中、结束、出错、已停止任务都显示「直接发送到原会话」。核对后按住 B 确认才会尝试填写和点击发送。不会切换到其他窗口、用全局快捷键粘贴、批准命令或失败后自动重发。「已点发送」表示按钮操作已返回，不保证 Cursor 接收或执行；显示「草稿未发送」或「请核对电脑」时请先核对原会话。

灰色「旧记录」只有简称，没有可核对的会话 ID，按住 B 可转写预览，但不能发送或复制。在电脑原会话中提交一次新消息后，使用新同步的任务即可定向回复。

普通语音模式保留以下行为：

- 进行中：「已排队」不代表已送达。只在 120 秒内收到**同一会话、同一轮**正常完成的 [stop Hook](https://cursor.com/docs/agent/hooks#stop) 时，返回一次 `followup_message`。断线、换轮、失败、过期、停止或应用限制跟进时不重发。
- 已结束、出错或已停止：本轮已无法通过 Hook 续问。核对文字后长按 B，确认覆盖配对 Mac 的本机剪贴板；显示「已复制到 Mac」后，在原会话按 `⌘V`，检查并发送。不会自动粘贴、回车或在下一轮补发。复制不使用通用剪贴板，其他本机应用或剪贴板历史仍可能读取已复制的文字。

未确认草稿最多保留 60 秒，离开页面或熄屏时取消。首次使用请在无副作用的测试会话里核对实际跟进结果。

## Mac 后台服务（中继 + 语音）

完成中继配对、安装 Hooks 并授权本机语音后，先停止前台 Bridge，再在项目根目录执行 `make service-install`，无需 `sudo`。安装会立即启动服务，并在当前用户登录 macOS 时自动启动。服务由 `launchd` 管理，不占用 Cursor 对话的终端；退出后自动重启，频繁失败时启动间隔至少 15 秒。注销或 Mac 休眠期间不能保持在线。

- `make service-status` 查看服务状态、启动次数和进程号。`make inspect` 检查手表是否在线、中继是否连通。
- `make service-restart` 重启已加载的服务，适用于更新 Bridge 代码后。手表自动重连并恢复列表，旧授权及待发语音不会恢复。
- `make service-uninstall` 停止服务并移除登录项，保留配对和 Hooks。改用前台、演示或直连模式前先卸载。

登录项位于 `~/Library/LaunchAgents/local.vibering.bridge.plist`，直接使用本项目的 `.venv/bin/python3` 和项目源码运行 `bridge serve --relay --voice`，不启用原生审批。请仅从受信任的目录安装；移动或删除项目之前先卸载。后台运行不会改变 `stop` 回调的触发条件，「已排队」仍不等于送达。

## 状态与确认是两条通道

`bridge/hook.py` 通过本机 Unix socket 传递会话与轮次 ID、项目简称、固定主题标签、事件种类、工具类别和结果状态。`afterAgentResponse` 另取可见回复的末尾，去掉常见 Markdown 标记后发往配对手表，不采集思考、用户输入原文或工具参数与输出。回复本身可能包含敏感信息；隐私模式只隐藏显示，不停止同步。`make inspect` 只通过 `hasReply` 标明是否有回复，不输出正文。Hook 不等待手表，原生权限检查保持不变。安装时复制脚本到 `~/.vibering/` 并合并 `~/.cursor/hooks.json`；已有配置会单独备份。移除用 `uv run --locked python -m bridge remove-hooks`。

`bridge/server.py` 通过 WSS `/watch` 使用本机私有 CA 签发的服务器证书和设备凭据，只接受一个设备。配对目录权限 0700。`~/.vibering/tasks.bin` 使用从配对材料派生的专用密钥以 AES-GCM 加密，文件权限 0600。保存任务顺序、会话和轮次标识、状态、时间、简称及回复预览；能读取配对材料的人也可能解密缓存。需要清除历史时，先停止服务再移除此文件。演示模式不读写缓存。选择、卡片、临时操作标识、音频和语音草稿不写入缓存，重启不会补发操作。

原生确认的下一步是在出现一个无副作用的真实卡片时执行 `make probe` 和 `make survey`。前者检查应用签名、版本、辅助功能授权；后者只读统计原生控件结构，不打印命令和会话正文。没有授权就停止探测，不自动申请或切换设置。详见 [原生适配说明](native/README.md)。必须实际验证会话标识、完整内容、选项、后台及锁屏条件；没有稳定信号不启用点击。

## 常见问题与恢复

- `wifi=False`：检查 2.4 GHz 覆盖、网络认证和密码。`wifi=True` 但 `online=False`：检查 Bridge 地址是否变动、Mac 是否睡眠、防火墙、办公室客户端隔离和时间同步（设备冷启动需可用的 SNTP）。网络在线不代表锁屏时可操作原生卡片。
- 诊断版 `make status` 增加 `phase`、`wl`、`reason`、`attempts`、`tls`、`snapshots` 和 `uptime`（秒）。`phase=wifi` 时 `reason=201` 表示未发现可用接入点，`202` 是认证失败，`203` 是关联失败，`204` 是握手超时，`0` 表示暂无断开原因。`clock` 等待校时；`ca`、`tls`、`certificate` 检查证书与加密连接；`upgrade`、`hello` 等待协议握手；`online` 收到快照。以 `online` 布尔值判断当前在线，阶段只是最近到达的位置。
- `make inspect` 连接失败：先确认 `make start` 仍运行；它不是开机自启服务。`online=false` 只代表手表未连接。
- 重新配网可直接 `make pair`。解除设备配对：`uv run --locked python -m bridge unpair /dev/cu.usbmodem1101`。若手表丢失，请停止 Bridge、移走并保管好旧 `~/.vibering/`，重新 `make init` 和配对，不再使用旧凭据。设备 Flash 未加密时应按包含无线凭据的设备保管。
- `make test` 运行 Python、Swift 与只读协议测试；`make firmware` 构建 PlatformIO 镜像，不烧录。构建文件位于 `firmware/.pio/build/m5stack-stopwatch/`。测试中的模拟进程不代表真实 Cursor 已接受动作。

### 诊断版更新（仅限已经烧录此项目分区表的同一块板）

`vibering-diagnostic.bin` 是项目根目录留存的应用镜像，不含配对配置，不是完整 Flash 镜像。先确认端口与备份设备一致；以下命令覆盖应用分区，不擦除保存配网信息的 NVS。不要把应用镜像写到地址 0。

```sh
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p /dev/cu.usbmodem1101 -b 921600 write-flash 0x10000 vibering-diagnostic.bin
make status
make inspect
```

### 重新烧录（覆盖当前应用）

先确认串口与开发板是同一台。写入前保留原始完整备份，镜像可能包含个人数据，切勿提交或上传。以下以本次开发板端口为例，其他设备请更换端口与备份名：

```sh
umask 077
PORT=/dev/cu.usbmodem1101
BACKUP="$HOME/StopWatch-$(date +%Y%m%d-%H%M%S).bin"
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" -b 921600 read-flash 0 0x1000000 "$BACKUP"
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" -b 921600 verify-flash 0 "$BACKUP"
```

校验通过且确实要覆盖后再执行：

```sh
uvx --from platformio==6.2.0 pio run -d firmware -e m5stack-stopwatch -t upload --upload-port "$PORT"
```

只有明确要恢复到备份时，才把 `BACKUP` 设为**这块设备原来的完整备份**，再执行下列命令。恢复会覆盖全部 16 MB 包括新配置。若不能自动进入下载模式，接上 USB 后长按电源键至绿灯亮起再松开。

```sh
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" -b 921600 write-flash 0 "$BACKUP"
uvx --from esptool==5.7.0 esptool --chip esp32s3 -p "$PORT" -b 921600 verify-flash 0 "$BACKUP"
```
