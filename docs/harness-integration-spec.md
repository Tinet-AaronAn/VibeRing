# VibeRing 接入其他 Agent Harness（如 DeepSeek Harness / DSH）调研与接口规范

本文档整理 VibeRing 当前在 Cursor 上实际依赖的 Hook 能力、本机 Bridge 协议以及能力缺口，供接入 DeepSeek Harness（DSH）或其他 Agent Harness 时做技术调研与方案评估。

---

## 1. 整体架构与对接边界

VibeRing 由三部分协作：

```
Agent Harness (当前为 Cursor，目标扩展至 DSH 等)
        │  1) 生命周期事件 / 回复摘要 / 续问注入（当前走 Cursor Hooks）
        │  2) 审批与单选卡片交互（当前 Cursor 侧为实验性 macOS AX，期望 Harness 原生支持）
        ▼
本机 Bridge (Python, ~/.vibering/events.sock)
        │  WSS（局域网直连或自托管单设备中继）
        ▼
VibeRing 手表 (M5Stack StopWatch, 466×466 圆形屏)
```

Bridge 与手表之间是**平台无关**的。要将 VibeRing 接入 DSH，只需要替换/新增最上层的 **Harness 适配层**，向本机 Bridge 提供等价的事件流（以及可选的双向交互能力）。

---

## 2. 当前项目使用的 Cursor Hook 能力清单

### 2.1 注册与执行机制

- **配置文件**：用户级 `~/.cursor/hooks.json`（格式 `{"version": 1, "hooks": { "<event>": [{"command": "...", "timeout": 2}] }}`），由 `bridge install-hooks` 自动合并并备份原配置。
- **执行方式**：Cursor 在对应事件触发时拉起独立子进程（`python -I ~/.vibering/hook.py`），通过 **stdin** 传入单行 JSON，通过 **stdout** 读取单行 JSON 返回值。
- **超时与容错**：Hook 配置 `timeout: 2` 秒；脚本内部连接 `~/.vibering/events.sock` 的超时上限为 **0.15 秒**。Bridge 未启动或通信失败时静默放行，不阻塞用户对话。
- **进程隔离**：脚本复制到 `~/.vibering/hook.py` 独立运行，不依赖项目目录。

### 2.2 已注册的 8 个 Hook 事件

| Hook 事件名 | 触发时机 | VibeRing 用途 | 对 Cursor 的 stdout 返回值 |
| --- | --- | --- | --- |
| `beforeSubmitPrompt` | 用户提交新一轮 Prompt 前 | 创建/切换轮次（新 `generation_id`）、重置状态为 `active`、活动记为「已提交」、用固定词表匹配主题标签 `topic` | `{"continue": true}`（放行，不拦截） |
| `preToolUse` | Agent 调用工具前 | 更新活动为对应工具类型（终端请求 / 读取文件 / 编辑文件 / 子任务 / 搜索 / 调用工具） | `{"permission": "allow"}`（不代替原生权限审批） |
| `postToolUse` | 工具调用正常返回后 | 更新活动为「工具返回」 | `{}` |
| `postToolUseFailure` | 工具调用失败后 | 更新活动为「工具失败」；若本轮存在排队中的语音续问，立即使其失效 | `{}` |
| `afterFileEdit` | 文件编辑完成后 | 更新活动为「已改文件」 | `{}` |
| `afterAgentResponse` | Agent 输出一段可见回复后 | 提取回复末尾最多 180 字符（去 Markdown）推送到手表详情页；支持晚于 `stop` 到达而不重新激活任务 | `{}` |
| `stop` | 本轮 Agent 执行结束 | 将任务置为 `done` / `error` / `idle`，撤销未完成卡片；**正常完成时可同步返回语音续问文本** | 默认 `{}`；若本轮有已确认的语音续问，返回 `{"followup_message": "<文本>"}` |
| `sessionEnd` | 会话关闭 | 将任务置为终态并撤销未完成卡片（允许无 `generation_id` 时复用当前轮次） | `{}` |

### 2.3 从 Hook 输入（stdin JSON）读取的字段

| 字段名 | 必要性 | 使用方式 |
| --- | --- | --- |
| `hook_event_name` | 必填 | 路由事件类型（仅处理上述 8 个事件） |
| `conversation_id` | 必填 | 唯一标识一个会话（上限 160 字符）；映射到手表上的一个任务槽位 |
| `generation_id` | 必填（`sessionEnd` 可缺省） | 唯一标识会话内的一轮对话（上限 160 字符）；用于区分轮次、丢弃旧轮次乱序回调、校验语音续问归属 |
| `parent_conversation_id` | 可选（用于过滤） | 若非空，表示子代理（subagent）会话，**直接丢弃**，不在手表上占用独立槽位 |
| `workspace_roots` | 可选 | 取 `workspace_roots[0]` 的目录名（最多 32 字符，表盘截取前 8 字符）作为项目简称；缺失时回退为默认名 |
| `tool_name` | `preToolUse` 使用 | 归类为 `Shell` / `Read` / `Write` / `Task` / `Grep`，其余统一归为 `Tool` |
| `status` / `final_status` / `reason` | `stop` / `sessionEnd` 使用 | 按顺序读取第一个非空值，仅识别 `completed`（正常结束）、`error`（出错）、`aborted`（已停止）；其他值按已停止处理 |
| `prompt` | `beforeSubmitPrompt` 使用 | **仅在本机做固定关键词匹配**（截取前 2048 字符）生成预定义主题标签（如「语音回复」「故障排查」），**不透传原文** |
| `text` | `afterAgentResponse` 使用 | 截取末尾 4096 字符，去除 Markdown 链接目标/标题/列表符号/粗体/反引号后，保留末尾最多 **180 字符** 作为手表回复预览 |

### 2.4 刻意不依赖/不采集的内容

- 不使用 `afterAgentThought`（不采集思考过程）。
- 不采集 `prompt` 原文、文件路径、工具入参（如 shell 命令内容）与工具输出。
- 不依赖 Hook 做历史会话枚举（只展示安装并启动后产生新事件的会话）。

---

## 3. Cursor Hook 的局限（接入 DSH 时值得重点调研改进的点）

在 Cursor 上，有几项核心体验受限于 Hook 能力而不得不绕路或降级。如果 DSH 原生支持，可以直接做得更稳、更完整：

1. **审批确认（Run / Skip）与交互提问（AskQuestion / 单选）**
   - **Cursor 现状**：Hook 无法把待确认卡片的标题、选项推送出来，也无法异步等待用户点选后再回传给编辑器。目前仓库里只能用 macOS 辅助功能（`native/vibering-ax`）探测 UI 树，且尚未在真实界面稳定验证。
   - **对 DSH 的期望**：能否在需要用户审批（执行命令/敏感操作）或选择（单选提问）时，通过事件/回调提供「请求 ID + 标题 + 2~3 个选项」，并允许外部在超时前提交选项下标？

2. **语音续问 / 主动发送消息**
   - **Cursor 现状**：Cursor 没有对外发消息的本地 API，只能借 `stop` hook 返回 `followup_message` 实现“趁本轮刚结束自动追加一句”。这带来两个限制：
     - 只能在任务**进行中**排队，等本轮在 120 秒内正常 `stop` 才能送达；
     - 任务**已结束**后无法续问，手表只能把转写文本复制到 Mac 剪贴板，让用户手动粘贴。
   - **对 DSH 的期望**：是否支持直接向指定 `conversation_id` 发送一条用户消息（无论当前处于运行中排队还是已空闲状态）？

3. **真实会话标题与已有会话列表**
   - **Cursor 现状**：Hook 不给聊天标题，也不提供活跃会话列表；VibeRing 通过 `beforeSubmitPrompt` 的固定词表匹配主题。重启 Bridge 可从本机加密缓存恢复已观测的任务和预览，无法回填从未收到的事件。
   - **对 DSH 的期望**：事件里是否携带会话标题（`title`）？是否提供查询当前活跃会话快照的接口？

---

## 4. VibeRing 本机 Bridge 接入协议

如果 DSH 通过 Hook、插件、Webhook 或本地守护进程接入 VibeRing，最简路径是直接向 `~/.vibering/events.sock`（Unix Domain Socket，权限 `0600`）发送**单行 JSON**（以 `\n` 结尾）。

### 4.1 事件上报消息格式（Harness → Bridge）

```json
{
  "type": "event",
  "event": "beforeSubmitPrompt | preToolUse | postToolUse | postToolUseFailure | afterFileEdit | afterAgentResponse | stop | sessionEnd",
  "conversation_id": "string (1..160)",
  "generation_id": "string (1..160, sessionEnd 可为空)",
  "project": "string (1..32, 项目简称)",
  "tool": "Shell | Read | Write | Task | Grep | Tool",
  "result": "completed | aborted | error | null",
  "topic": "可选，固定词表标签",
  "reply": "可选，仅 afterAgentResponse，纯文本，1..180 字符",
  "voiceHook": true
}
```

### 4.2 Bridge 状态机约束（适配层需满足）

1. **会话与轮次模型**：
   - 每个 `conversation_id` 对应表盘上的一个任务。
   - 新一轮必须伴随新的 `generation_id` 且通过 `beforeSubmitPrompt` 开启；旧 `generation_id` 的迟到事件会被丢弃。
   - 任务一旦进入 `done` / `error` / `idle`，除 `afterAgentResponse` 可补充最终回复文本外，其他迟到事件不会重新激活任务。
2. **子代理过滤**：子代理事件不应混入顶层 `conversation_id` 或占满表盘槽位。
3. **同步续问响应（可选）**：
   - 当事件为 `stop`、`result == "completed"` 且携带 `"voiceHook": true` 时，Bridge 若有该轮已确认的语音续问，会在同一条 socket 连接上立即回写一行：
     ```json
     {"followup_message": "用户确认的语音文本（<=48字, <=160字节）"}
     ```
   - 若无待发续问，Bridge 直接关闭连接（EOF）。

### 4.3 原生审批 / 单选卡片协议（可选，用于替代 macOS AX）

若 DSH 支持原生交互卡片，可替换 `native/vibering-ax` 子进程，通过 stdin/stdout 换行 JSON 与 Bridge 交互：

- **Harness → Bridge（全量快照，空数组代表撤销旧卡）**：
  ```json
  {"type": "cards", "cards": [{"conversation_id": "...", "id": "唯一请求ID", "title": "完整动作与上下文(<=128)", "options": ["Run", "Skip"], "approval": true}]}
  ```
  约束：同一 `conversation_id` 同时最多 1 张卡；选项数 2~3 个、互不重复、每项 ≤ 24 字符；卡片在 Bridge 侧默认 90 秒过期。
- **Bridge → Harness（用户已在手表长按确认）**：
  ```json
  {"type": "choose", "id": "唯一请求ID", "index": 0}
  ```
- **Harness → Bridge（回执，4 秒内返回）**：
  ```json
  {"type": "ack", "id": "唯一请求ID", "message": "状态说明"}
  ```

---

## 5. 给 DSH 侧的调研核对清单（Checklist）

建议按 **P0 → P1 → P2** 三个阶段向 DSH 团队确认以下能力：

### P0：只读状态观测与回复预览（最快可用）

- [ ] **扩展机制**：DSH 支持哪种本地扩展方式？（类似 Cursor 的 Command Hooks / 插件回调 / 本地 WebSocket 或 Unix Socket 事件流 / OpenTelemetry 或日志流）
- [ ] **会话与轮次标识**：事件中是否有稳定的 `conversation_id` 和单轮 `generation_id`（或 turn ID）？能否区分主会话与子代理会话？
- [ ] **核心生命周期事件**：是否覆盖「用户提交 Prompt」「工具调用开始/结束/失败」「文件修改」「本轮结束（含成功/失败/中止状态）」「会话结束」？
- [ ] **项目与标题信息**：事件中是否提供工作区目录名（`workspace`）和会话标题（`title`）？
- [ ] **回复内容回调**：是否有 Agent 可见回复完成事件（对应 `afterAgentResponse`）？能否区分思考内容（reasoning）与最终可见回复（text）？
- [ ] **非阻塞保证**：Hook/回调失败或超时（如 150ms）时，是否保证不中断 DSH 主流程？

### P1：语音续问 / 双向发消息

- [ ] **结束后注入续问**：`stop` 类事件是否支持返回 `followup_message` 自动触发下一轮？
- [ ] **主动发消息 API（更优）**：DSH 是否提供本地 IPC / HTTP / CLI 接口，允许向指定 `conversation_id` 发送一条用户消息（支持空闲态直接续聊，无需苦等 `stop`）？

### P2：原生审批与单选交互（替代 macOS 辅助功能）

- [ ] **审批挂起与外部决策**：当 Agent 触发命令执行/敏感工具审批，或向用户发起单选提问时，DSH 是否允许外部订阅该待处理请求（拿到 `request_id`、`conversation_id`、完整标题与选项）？
- [ ] **结果回传与幂等**：外部回传 `(request_id, option_index)` 时，DSH 是否校验该请求仍然有效、未被用户在电脑端提前处理，并返回明确的成功/失效回执？
- [ ] **撤销通知**：当用户在电脑端手动点了按钮、或请求超时取消时，DSH 是否会立即推送撤销事件，以便手表第一时间清掉待办？
