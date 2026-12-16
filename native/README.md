# vibering-ax（macOS）

在仓库根目录运行 `make -C native`，或直接执行：

```sh
mkdir -p native/.build
swiftc -O native/Decision.swift native/Mac.swift native/SurveyMap.swift native/AskSurvey.swift native/Survey.swift native/main.swift -o native/.build/vibering-ax
native/.build/vibering-ax probe
make -C native test
```

测试使用 Swift 假元素和 Python 3 的只读 CLI 测试。真实进程只运行 `probe` 和默认 `watch`，不运行操作模式。

## VibeRing Send：语音直发

从项目根目录执行 `uv sync --locked`，然后 `make send-setup`。首次安装会在当前用户钥匙串创建专用、不可导出的本地签名密钥，限定代码签名用途，不添加系统信任根。后续构建使用同一证书和应用标识，不再把授权绑定到单次构建的哈希。不要把这个本机开发签名当作 Apple 公证。`make test` 不创建身份或覆盖已授权的应用。

`make send-authorize` 由 `native/.build/VibeRing Send.app` 申请 macOS「隐私与安全 → 设备控制和数据访问」权限。仅授权该应用，不需要授权终端、Python 或 Cursor。`make -s send-check` 不弹窗，返回 `{"ready": true}` 表示已获权限，不代表匹配成功。从临时签名升级时，若系统记录仍匹配旧哈希，可用 `tccutil reset Accessibility local.vibering.send` 仅清除该应用的旧授权，再重新申请。

在 Cursor 打开原会话，输入框留空，把目标任务所在页显示在手表上。`make -s send-survey` 从 Bridge 取得当前页任务的加盐索引，检查签名可信的 Cursor 窗口。输出只有临时节点编号、槽位及控件状态，不含聊天内容、窗口标题、会话 ID、盐或摘要。`inputs` 是网页区域中的文本控件，`buttons` 是已知发送标签，`taskControls` 是命中任务的节点。校准阶段的 `matches` 要求有唯一可写空输入框和会话标识；`button: 0` 表示此时尚无发送键。当前版本在运行中空框显示停止键，输入后才出现「引导」。实际发送必须在前台，填写后重新定位同一输入框和唯一可按的发送或引导按钮。仅在侧栏命中、关联路径存在其他 UUID、读树不完整或有草稿均不判为匹配。

`make send-enable` 重新校准，通过后写入本机 `~/.vibering/direct-send` 标记；`make send-disable` 移除标记。重启语音 Bridge 后生效。直发只支持默认目录，校准本身不会写入输入框或点击。每次手表确认后，应用凭一次性随机值，从本地套接字分阶段取得会话、已核对的转写和单次发送许可。写入前后核对原控件、会话、焦点窗口及文本。AX 读取、写入与按钮操作不是原子事务，发送期间请勿同时编辑或切换会话。拒绝发送时可能留下草稿；不会重复点发送或退回剪贴板。此模式不启用原生审批。

## 本机自检与限制

本机 `/Applications/Cursor.app` 以 Grok Build 3.34.14 运行，标识为 `com.todesktop.230313mzl4w4u92`，运行进程签名校验通过。`AXIsProcessTrusted()` 取决于启动环境。独立终端有权限不表示 IDE 内的 Bridge 也有权限。请在同一受信任终端中验证并启动需要使用 AX 的程序。

`probe` 仅输出应用、权限、候选是否存在，不输出路径、窗口标题或卡片内容。`signature_verified` 只针对运行中的进程；未运行时为 `false`。具备已有权限时，探测使用下列严格的只读匹配器。

原生确认卡片出现时，可以运行 `native/.build/vibering-ax survey`。它独立于匹配器，只读统计已验证编辑器的窗口、节点及已知按钮的角色路径、标识层级与 UUID 层级，不打印实际标识、命令或会话正文。仅在实际测得稳定关联后才能适配该版本。按钮名相同不意味着卡片身份相同；该命令不会点击。

当普通检查只看到窗口外壳时，保留测试卡片，在已授权的终端中选择运行 `make survey-card`。这会对唯一通过签名校验的编辑器进程请求开启 [Electron 的 AXManualAccessibility](https://www.electronjs.org/docs/latest/tutorial/accessibility)，可能持续到该编辑器退出，不修改系统权限，不操作卡片。`electron` 表示请求结果，`webAreas` 表示可见的网页区域数量，`buttons`、`radioButtons` 是控件统计。`candidates` 只列预定义按钮和测试选项，空列表不代表没有问题。树加载较慢时可改用 `make survey` 再取一次样本。

要排除终端抢占前台的影响，运行 `make survey-front`，在 15 秒内切回编辑器并保持卡片可见 5 秒，再回终端看 JSON。`frontmost` 表示采样时编辑器是否在前台，`windowButtons` 统计窗口控制键，`otherProcess` 表示因进程不同未访问的子树数量，`unreadable` 表示无法读取的进程归属或子节点列表。该命令不自动切换窗口，不发送或保存报告。

若已启动新版 Bridge 并且手表上有活跃的真实任务，用同样的前台步骤运行 `make survey-map`。它通过本机 Unix socket 获取活跃槽位的临时加盐摘要，与 AX 标识中的 UUID 比对。只输出本次采样的节点编号、控件类型、预定义标签、槽位等诊断信息。原始标识、摘要和盐不会写入报告，手表和中继也收不到索引。

`mapping.controls[].path` 是从窗口到控件的节点编号，比较共同前缀即可找到最近的共同祖先。`mapping.anchors` 中的 `conversations` / `generations` 分别是该节点匹配的会话 / 轮次槽位。`indexedConversations` 为 0 时没有可比对的活跃会话 UUID；此时没有命中不能说明卡片无关联。编号仅在单次采样内有效。诊断结果不会触发选择或授权。

`make -s survey-ask` 专用于「仅预览测试题 / 允许试答一题」校准卡。保持问题未作答，按前述步骤切回前台，等终端提示采样结束。只读检查最多扫描三次，不跨次拼接节点。此命令会将本次脱敏结构保存在 `native/.build/ask-survey.json`（权限 0600，已忽略），仅含预定义标签代号、节点关系、角色、可按性及槽位等，不含正文或原始标识。`no_open_skip` 代表没有可按的跳过键，`sampled` 仅说明采到了同一会话下的测试标签和跳过键。`sharedConversationAndGeneration` 列出的槽位，两种编号相同，不能作为两个独立的身份依据。均不会点击或启用操作模式。

**候选结构是本适配器的准入条件，不是已证实的 Cursor API。** 未观察到的命名或层级不会自动猜测或降级为按标题匹配。实际版本如果只有 Electron 网页节点、没有稳定标识、展示不全或语义无法核实，应保持只读。当前没有经过实机验证的操作兼容版本。

- 仅允许一个签名匹配的前台编辑器进程、唯一且聚焦的标准窗口。限制签名团队为 `VDXQ22DGB9`，核对 AX 元素 PID、父子关系和对象身份。
- 窗口直接包含唯一 `AXGroup`，`AXIdentifier` 为 `cursor.conversation:<UUID>`；其中唯一直接卡片组为 `cursor.run:<UUID>` 或 `cursor.ask:<UUID>`。这两层有同级元素无法读取标识时拒绝。
- 卡片首项必须为 `cursor.full-context` 的 `AXStaticText`，`AXValue` 必须提供完整动作及上下文；其余为 2–8 个可按且启用的 `AXButton`，标识 `cursor.option:<UUID>`，标题与标识均不得重复。Run 类仅接受按序 `Run`、`Skip`；Ask 仅支持直接单选。拒绝空白、疑似截断或超长内容，不拼接对话、推断隐藏上下文或自动提交下一步。
- 需要产品实际保证这些标识的语义、持久性和上下文的完整性。AX 读取与 `AXPress` 并非原子事务，无法完全排除应用在最后一次读取与按下之间自行改变状态。

## 换行 JSON

`watch` 默认不读取卡片，启动输出 `{"type":"cards","cards":[]}`，所有选择只回复拒绝。只有显式 `watch --enable-actions` 才会每 500 ms 尝试读取候选，发送完整替换快照；空数组撤销旧卡。标准输出仅用于协议，操作模式下可能包含完整动作及选项，接收方不应记录、转发或截断后要求确认。

```json
{"type":"cards","cards":[{"conversation_id":"b152836d-fc77-435b-b304-8f6d932ed3ad","id":"eeaee472-b597-4b1c-843f-74489264ec7c","title":"完整动作和必要上下文","options":["Run","Skip"]}]}
{"type":"choose","id":"eeaee472-b597-4b1c-843f-74489264ec7c","index":0}
{"type":"cards","cards":[]}
{"type":"ack","id":"eeaee472-b597-4b1c-843f-74489264ec7c","message":"状态"}
```

第二行为调用方输入，`index` 从 0 开始。受信任的外设桥必须保证每条 `choose` 都来自用户对完整原卡片的单次主动选择；标准输入本身不能证明物理按键来源，不可接入自动批准程序。有效选择先撤销快照，再重新读取并比对进程、原元素、标识、正文及全部选项的顺序与字节。任何不符都不按；尝试过的卡片 UUID 在进程内不再投递。`ack` 只说明请求状态，不保证编辑器已执行操作。输入每行上限 4096 字节，EOF 退出。
