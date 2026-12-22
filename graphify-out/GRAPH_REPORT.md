# Graph Report - VibeRing  (2026-12-19)

## Corpus Check
- 91 files · ~241,320 words
- Verdict: corpus is large enough that graph structure adds value.

## Summary
- 1031 nodes · 1847 edges · 61 communities (56 shown, 5 thin omitted)
- Extraction: 89% EXTRACTED · 11% INFERRED · 0% AMBIGUOUS · INFERRED: 204 edges (avg confidence: 0.85)
- Token cost: 本次语义抽取未返回实际输入及输出用量，无法计量。基准测试的查询估算不代表建图费用。

## Community Hubs (Navigation)
- [[_COMMUNITY_主循环及按键分发|主循环及按键分发]]
- [[_COMMUNITY_录音转写状态机|录音转写状态机]]
- [[_COMMUNITY_设备授权与令牌轮换|设备授权与令牌轮换]]
- [[_COMMUNITY_桌面配网校验|桌面配网校验]]
- [[_COMMUNITY_连接与传输队列|连接与传输队列]]
- [[_COMMUNITY_圆屏绘制组件|圆屏绘制组件]]
- [[_COMMUNITY_OTA 固件下载|OTA 固件下载]]
- [[_COMMUNITY_表端网络面板|表端网络面板]]
- [[_COMMUNITY_授权与更新清单|授权与更新清单]]
- [[_COMMUNITY_桌面窗口测试|桌面窗口测试]]
- [[_COMMUNITY_设备交互约束|设备交互约束]]
- [[_COMMUNITY_桌面配网窗口|桌面配网窗口]]
- [[_COMMUNITY_实体按键时序测试|实体按键时序测试]]
- [[_COMMUNITY_运行架构与部署|运行架构与部署]]
- [[_COMMUNITY_菜单与电源手势|菜单与电源手势]]
- [[_COMMUNITY_任务概览界面|任务概览界面]]
- [[_COMMUNITY_桌面安装测试|桌面安装测试]]
- [[_COMMUNITY_USB 配对测试|USB 配对测试]]
- [[_COMMUNITY_网络管理指南|网络管理指南]]
- [[_COMMUNITY_会话快照解析|会话快照解析]]
- [[_COMMUNITY_设备授权测试|设备授权测试]]
- [[_COMMUNITY_本地凭据存储|本地凭据存储]]
- [[_COMMUNITY_任务交互规范|任务交互规范]]
- [[_COMMUNITY_网络配置存储|网络配置存储]]
- [[_COMMUNITY_早期圆屏概览|早期圆屏概览]]
- [[_COMMUNITY_密码键盘界面|密码键盘界面]]
- [[_COMMUNITY_附近网络列表|附近网络列表]]
- [[_COMMUNITY_会话滚动阅读|会话滚动阅读]]
- [[_COMMUNITY_符号键盘界面|符号键盘界面]]
- [[_COMMUNITY_任务状态动效|任务状态动效]]
- [[_COMMUNITY_昨日统计协议|昨日统计协议]]
- [[_COMMUNITY_伴随设备协议|伴随设备协议]]
- [[_COMMUNITY_表盘视图接口|表盘视图接口]]
- [[_COMMUNITY_无线热点筛选|无线热点筛选]]
- [[_COMMUNITY_早期会话详情|早期会话详情]]
- [[_COMMUNITY_设置环形菜单|设置环形菜单]]
- [[_COMMUNITY_固件使用指南|固件使用指南]]
- [[_COMMUNITY_设备配对界面|设备配对界面]]
- [[_COMMUNITY_访问受限提示|访问受限提示]]
- [[_COMMUNITY_WebSocket 读取|WebSocket 读取]]
- [[_COMMUNITY_早期连接设置|早期连接设置]]
- [[_COMMUNITY_在线连接管理|在线连接管理]]
- [[_COMMUNITY_系统诊断界面|系统诊断界面]]
- [[_COMMUNITY_固件更新确认|固件更新确认]]
- [[_COMMUNITY_键盘触控布局|键盘触控布局]]
- [[_COMMUNITY_早期导出选择|早期导出选择]]
- [[_COMMUNITY_导出选项界面|导出选项界面]]
- [[_COMMUNITY_密码连接确认|密码连接确认]]
- [[_COMMUNITY_流光运动算法|流光运动算法]]
- [[_COMMUNITY_会话协议测试|会话协议测试]]
- [[_COMMUNITY_无线网络规则|无线网络规则]]
- [[_COMMUNITY_无线试连测试|无线试连测试]]
- [[_COMMUNITY_访问受限总览|访问受限总览]]
- [[_COMMUNITY_网络持久化测试|网络持久化测试]]
- [[_COMMUNITY_桌面命令入口|桌面命令入口]]
- [[_COMMUNITY_麦克风接口|麦克风接口]]
- [[_COMMUNITY_屏幕与振动策略|屏幕与振动策略]]
- [[_COMMUNITY_安装脚本|安装脚本]]
- [[_COMMUNITY_构建版本注入|构建版本注入]]

## God Nodes (most connected - your core abstractions)
1. `VibeRing 交互设计与验收方法` - 39 edges
2. `millis()` - 32 edges
3. `Window` - 26 edges
4. `VibeRing 图文使用指南` - 25 edges
5. `input()` - 20 edges
6. `WindowTests` - 19 edges
7. `Zenava Harness Companion v1 接入与验收` - 16 edges
8. `available()` - 15 edges
9. `mbedtls_platform_zeroize()` - 15 edges
10. `WifiTests` - 15 edges

## Surprising Connections (you probably didn't know these)
- `VibeRing 项目总览与快速上手` --references--> `圆屏单选界面：02 单选 · 导出设置`  [EXTRACTED]
  README.md → docs/images/v2.0.4/choice.png
- `VibeRing 项目总览与快速上手` --references--> `五段环形任务概览界面`  [EXTRACTED]
  README.md → docs/images/v2.0.4/overview.png
- `VibeRing 项目总览与快速上手` --references--> `圆形多任务状态界面`  [EXTRACTED]
  README.md → docs/images/v2.0.4/tasks.gif
- `VibeRing 固件构建、刷写与验证说明` --references--> `更新与诊断（圆形系统界面）`  [EXTRACTED]
  firmware/README.md → docs/images/v2.0.4/system.png
- `macOS 普通用户确认 YES 后仅同步项目 .venv 的锁定依赖` --semantically_similar_to--> `Windows PowerShell 7 确认 YES 后仅同步项目 .venv 的锁定依赖`  [INFERRED] [semantically similar]
  macos/install.sh → windows/Install.ps1

## Import Cycles
- None detected.

## Hyperedges (group relationships)
- **已绑定设备启动：先恢复身份，再联网校时、自动更新、刷新令牌、建立 WSS、接收首份快照** — docs_internal_readme_startup, docs_harness_integration_spec_boot_ota, docs_harness_integration_spec_refresh, docs_harness_integration_spec_wss, docs_harness_integration_spec_snapshot [EXTRACTED 1.00]
- **待办、语音草稿与手动安装共用长按 B 约 0.8 秒的独立确认动作** — docs_interaction_design_choice, docs____draft, docs_interaction_design_manual_ota [EXTRACTED 1.00]
- **审批、答题和续问共享写入回执处理，统计查询使用独立回执** — docs_harness_integration_spec_approval, docs_harness_integration_spec_answer, docs_harness_integration_spec_prompt, docs_harness_integration_spec_result [EXTRACTED 1.00]
- **连接模式三选一：自动、局域网、中继** — images_connection_auto, images_connection_lan, images_connection_relay [EXTRACTED 1.00]
- **顶部加粗弧段与中央详情共同标示当前进行中的语音回复** — images_overview_status_ring, images_overview_voice_reply, images_overview_voice_progress [INFERRED 0.95]
- **电脑端授权后，进入任务详情并按住蓝色 B 键说话** — images_reply_speech_recognition_permission, images_reply_task_details, images_reply_hold_b_to_talk [EXTRACTED 1.00]
- **输入目标网络密码，点击连接，试连成功后保存** — v2_0_4_connect_demo_wifi, v2_0_4_connect_password, v2_0_4_connect_connect_button, v2_0_4_connect_save_after_success [INFERRED 0.95]
- **从中等亮度到闲置 15 秒降亮、30 秒熄屏的显示状态变化** — v2_0_4_display_brightness, v2_0_4_display_idle_dim, v2_0_4_display_auto_screen_off [INFERRED 0.85]
- **图中三个网络按信号强度从强到弱排列** — v2_0_4_nearby_studio, v2_0_4_nearby_demo_wi_fi, v2_0_4_nearby_mobile_hotspot [EXTRACTED 1.00]
- **从顶部顺时针排列的五个任务环段** — v2_0_4_overview_voice_reply, v2_0_4_overview_export, v2_0_4_overview_regression_test, v2_0_4_overview_build, v2_0_4_overview_docs [EXTRACTED 1.00]
- **未绑定设备显示短码并等待工作台通过添加设备进行授权** — v2_0_4_pair_unbound, v2_0_4_pair_short_code, v2_0_4_pair_companion_devices, v2_0_4_pair_add_device, v2_0_4_pair_pending_authorization [EXTRACTED 1.00]
- **麦克风测试进度：录音已通过，正在核对转写，稍后汇总数据** — v2_0_4_reply_microphone_test, v2_0_4_reply_recording_passed, v2_0_4_reply_transcription_review, v2_0_4_reply_test_summary [EXTRACTED 1.00]
- **Wi-Fi 已连接但工作台访问受限时的切换网络提示** — v2_0_4_restricted_home_wifi_connected, v2_0_4_restricted_home_workspace_access_restricted, v2_0_4_restricted_home_switch_network [EXTRACTED 1.00]
- **授权刷新受限时通过 Wi-Fi 管理更换网络并重连** — v2_0_4_restricted_refresh_403, v2_0_4_restricted_change_network, v2_0_4_restricted_wifi_management, v2_0_4_restricted_reconnect [INFERRED 0.85]
- **从顶部开始顺时针排列：连接、显示、提醒、隐私、系统** — v2_0_4_settings_connection, v2_0_4_settings_display, v2_0_4_settings_reminders, v2_0_4_settings_privacy, v2_0_4_settings_system [EXTRACTED 1.00]
- **同一诊断快照：Wi-Fi 已连接、原因码为 0、Zenava 在线** — v2_0_4_system_wifi, v2_0_4_system_reason_code, v2_0_4_system_zenava_link [EXTRACTED 1.00]
- **在高亮的安装更新选项长按 B 键安装 v2.1.0** — v2_0_4_update_new_version_v2_1_0, v2_0_4_update_install_update, v2_0_4_update_long_press_b [INFERRED 0.95]
- **组合按键与总览中心长按共用设置切换事件，触发后须释放再操作** — include_settings_keys, include_settings_chord, include_settings_centerhold [EXTRACTED 1.00]
- **B 键按上下文分流：确认优先，非确认态区分录音长按与松手导航** — include_settings_b_navigation, include_settings_confirm, include_settings_record [EXTRACTED 1.00]
- **从快照消歧、卡片可读性检查到绑定轮次提交和超时只查不重发** — include_companion_projection, include_companion_card, include_companion_decision, include_companion_receipt [EXTRACTED 1.00]
- **B 长按确认由当前情境互斥启用：已选决策、已读完草稿、二次解绑或可安装更新** — src_main_input, src_main_decision_keys, src_dictation_confirm, src_dial_connectionpage, src_main_updatefirmware [EXTRACTED 1.00]
- **同一在线会话内按序完成音频采集、上行、转写复核与独立提示命令确认** — src_voice_pcm_capture, src_transport_runsession, src_dictation_poll, src_dictation_review, src_dictation_confirm [INFERRED 0.95]
- **首次配对前持久化管理密钥，后续认证复用，手表解除配对后电脑仍保留** — bridge_local_usb_token, bridge_pairing_pair, bridge_pairing__wifi_request, bridge_pairing_usb [EXTRACTED 1.00]
- **从窗口选择、列表快照到请求序号和 SSID 的多层一致性检查** — bridge_wifi_gui_window, bridge_wifi_gui__change, bridge_wifi_client_manage, bridge_pairing_wifi_profiles [INFERRED 0.95]
- **写入结果不确定时，串口只探测状态、任务只轮询进度、窗口只重读列表** — bridge_pairing_exchange, bridge_wifi_client__run, bridge_wifi_gui_write_refresh [INFERRED 0.95]

## Communities (61 total, 5 thin omitted)

### Community 0 - "主循环及按键分发"
Cohesion: 0.07
Nodes (83): Event, JsonObjectConst, Status, string, Status, activateRow(), available(), bead() (+75 more)

### Community 1 - "录音转写状态机"
Cohesion: 0.07
Nodes (64): Event, Face, String, String, Phase, abortStream(), active(), atEnd() (+56 more)

### Community 2 - "设备授权与令牌轮换"
Cohesion: 0.05
Nodes (52): Allocator, namespace, namespace, Action, JsonDocument, String, Flow, companion() (+44 more)

### Community 3 - "桌面配网校验"
Cohesion: 0.05
Nodes (34): Path, Private storage for the USB management key. Wi-Fi credentials stay on the watch., secure_directory(), usb_token(), USB Wi-Fi 挑战应答：请求与回执分向认证并核对动作, exchange(), NotConfigured, pair() (+26 more)

### Community 4 - "连接与传输队列"
Cohesion: 0.08
Nodes (47): JsonDocument, String, WifiView, Network, Profiles, QueueHandle_t, apply(), beginStation() (+39 more)

### Community 5 - "圆屏绘制组件"
Cohesion: 0.10
Nodes (39): Battery, Glint, Status, vector, LGFXBase, ReplyLines, Report, Slot (+31 more)

### Community 6 - "OTA 固件下载"
Cohesion: 0.06
Nodes (30): esp_ota_handle_t, Manifest, mbedtls_sha256_context, fail(), FirmwareStream, chunk, complete, expectedSize (+22 more)

### Community 7 - "表端网络面板"
Cohesion: 0.11
Nodes (34): Box, Event, Face, Box, vector, vector, WifiView, active() (+26 more)

### Community 8 - "授权与更新清单"
Cohesion: 0.07
Nodes (23): namespace, Manifest, namespace, namespace, Action, namespace, namespace, ota() (+15 more)

### Community 9 - "桌面窗口测试"
Cohesion: 0.12
Nodes (5): 确认后写入前重读并比对完整网络列表快照, 后台串行执行设备操作，Tk 主线程轮询结果队列，写入时禁止关闭, FakeWatch, LauncherTests, WindowTests

### Community 10 - "设备交互约束"
Cohesion: 0.08
Nodes (31): Companion v1 必须支持 status，pcm 依赖 prompt；dailyStats 单独通告，不改变 OAuth 权限, 待处理卡片必须完整可读；审批仅允许本次或拒绝，问答限单题二至三选一；歧义、重复请求或无法完整显示时只读, 日报回执须匹配在途 ID，成功时核对日期、上海时区、计数类型及完成数不超过活跃数；无权限或不支持则停用本次查询, 提交须仍在等待且具备权限，绑定任务、轮次和请求；命令 ID 不得复用请求 ID, 任务快照最多十项、每页五项；候选版本完整解析后再切换，已同步时忽略旧版和同版, 审批和答题不重发：4 秒未收回执只按命令 ID 查询一次，再等 4 秒仍无结果则标记不确定, 语音仅限同时具备 prompt 和 pcm 的 running、idle、error 或 done 任务, 音频上行仅接收 640 字节二进制帧，队列最后一格保留给 audio.cancel 或 audio.end (+23 more)

### Community 11 - "桌面配网窗口"
Cohesion: 0.15
Nodes (7): _change(), Path, USB setup and Wi-Fi settings for VibeRing. Only the Tk thread owns widgets., run(), _style(), _table(), Window

### Community 12 - "实体按键时序测试"
Cohesion: 0.11
Nodes (18): Keys, main(), Watch, awaiting, canRecord, keys, now, overview (+10 more)

### Community 13 - "运行架构与部署"
Cohesion: 0.12
Nodes (18): SIL 开放字体许可证 1.1（Google Inc. 字体软件）, 字体可嵌入或随软件分发，须保留版权和许可，不可单售，衍生字体须继续采用 OFL, 刷新受限保留绑定，明确失效清除授权，结果未知不重放旧凭据, OAuth 设备码绑定：表端申请短码，工作台确认，设备轮询领取令牌, 仅加密保存最新刷新令牌，访问令牌驻留内存，保存失败为「已绑定·仅本次」, 同源 WSS /v1/device：hello、welcome.caps、25 秒心跳和退避重连, 连接状态分层：底部显示 Wi-Fi 信号，连接页显示绑定，中心说明同步阻塞原因, 已绑定时默认聚焦立即重连，解除绑定需再次长按 B 确认 (+10 more)

### Community 14 - "菜单与电源手势"
Cohesion: 0.16
Nodes (11): class, namespace, namespace, dial(), dictation(), back(), Event(), navigate() (+3 more)

### Community 15 - "任务概览界面"
Cohesion: 0.15
Nodes (15): 电池电量 82%, 04 构建, 五段环形任务概览界面, 05 文档, 红色：出错, 02 导出, 加粗环段与中央波形突出当前任务, 绿色状态（图中未标明名称） (+7 more)

### Community 16 - "桌面安装测试"
Cohesion: 0.19
Nodes (7): 仅提供 USB 管理命令和配网窗口的入口, macOS 普通用户确认 YES 后仅同步项目 .venv 的锁定依赖, InstallerTests, MacInstallerTests, Only use stubs and static checks; never install or touch a real device., 固件 VIBERING_VERSION 取自根项目 pyproject.toml 的发行版本, Windows PowerShell 7 确认 YES 后仅同步项目 .venv 的锁定依赖

### Community 18 - "网络管理指南"
Cohesion: 0.19
Nodes (13): 亮屏后同时按住 A+B 约 0.8 秒，或首页长按表盘中心进入设置, bridge：macOS 和 Windows 的 USB 窗口及命令行工具, USB 初始化与桌面管理工具指南, 首次 USB 初始化：仅在未配置时写入管理密钥，不绑定账号, 设备移交：先在工作台解绑，再由原电脑 unpair 清除 USB 身份和网络, 密码页短按 A 逐行循环移动焦点，短按 B 等同点击执行，长按 A 返回, settings.h：将触屏、单键和组合键归一为界面事件, 首选网络优先，未获 IP 约 12 秒轮换，校时或长连接持续失败约 45 秒可换网 (+5 more)

### Community 19 - "会话快照解析"
Cohesion: 0.19
Nodes (11): Action, JsonObjectConst, namespace, Fits, companion(), find(), matches(), poll() (+3 more)

### Community 20 - "设备授权测试"
Cohesion: 0.26
Nodes (10): USB 初始化只安装管理密钥，不接收 Wi-Fi 名称和密码；USB 试连仅限已保存网络, Zenava 设备授权：显示用户短码，后台轮询并轮换令牌；只持久化刷新令牌，常规构建将绑定记录与 USB 身份和设备关联, dates(), main(), networkPolicy(), pairing(), revoke(), rotation() (+2 more)

### Community 21 - "本地凭据存储"
Cohesion: 0.18
Nodes (3): 在用户私有目录中以硬链接发布首个完整密钥，保留已有配置, LocalFiles, USB key storage tests confined to temporary directories.

### Community 22 - "任务交互规范"
Cohesion: 0.22
Nodes (10): 待办选项：长按 A 取消选择，点击返回退出，提前松开 B 不发送, 总览：短按 A 切换会话，短按 B 打开详情，左右滑动翻页，每页 5 个，最多 10 个, 普通答题 answer：完整可读的单题、2–3 项单选，提交题目 ID 和原选项标签, 写入回执不明时 4 秒后以原命令 ID 查询 result，stale 请求新快照, 待办详情：点选或短按 A 只改变选择，内容可完整核对后长按 B 约 800 毫秒提交, VibeRing 交互设计与验收方法, 普通详情最多 5 行：短按 B 逐行下滚，A 返回；可跟进且有语音能力才提示按住 B 录音, 五段表盘：位置标识会话，颜色标识状态，粗细标识焦点，徽标汇总跨页待办 (+2 more)

### Community 23 - "网络配置存储"
Cohesion: 0.18
Nodes (4): namespace, namespace, wifi_profiles(), wifi_profiles()

### Community 24 - "早期圆屏概览"
Cohesion: 0.20
Nodes (11): 授权预选, 自动熄屏, 电池电量：82%, 待办数量：1 项, 读取 VibeRing, 中继信号指示, 五分段状态环, 任务简称 (+3 more)

### Community 25 - "密码键盘界面"
Cohesion: 0.24
Nodes (11): 返回按钮, 退格键, 连接按钮（当前灰显）, 目标网络 Demo Wi-Fi, 小写模式（当前高亮）, 数字切换键（123）, Wi-Fi 密码输入框（当前为空）, 密码长度提示（0/63，至少 8 位） (+3 more)

### Community 26 - "附近网络列表"
Cohesion: 0.24
Nodes (11): 返回按钮, 绿色已连接状态, Demo Wi-Fi（信号强度 -55 dBm）, 网络加密标识, 青色描边的列表焦点, Mobile Hotspot（信号强度 -72 dBm）, 附近网络列表（当前标签）, 刷新按钮 (+3 more)

### Community 27 - "会话滚动阅读"
Cohesion: 0.20
Nodes (11): 返回按钮, 按住 B 说话, 进行中, 最新回复滚动文本区, 测试麦克风, 录音测试已通过, 01 语音回复界面, 已到底 (+3 more)

### Community 28 - "符号键盘界面"
Cohesion: 0.20
Nodes (11): ABC 字母切换键, 返回按钮, 退格键, 连接按钮（灰显）, 目标网络 Demo Wi-Fi, 数字键（1 至 9、0）, 密码长度提示（当前 0/63，至少 8 位）, 符号键（方括号、花括号、尖括号、正反斜杠、竖线、波浪号、反引号、单双引号、逗号和句点） (+3 more)

### Community 29 - "任务状态动效"
Cohesion: 0.22
Nodes (11): 电池电量 82%, 构建（04，红色，出错）, 无线网络已连接, 圆形多任务状态界面, 文档（05，灰色，空闲）, 导出（02，橙色，等你）, 中央任务详情与蓝色语音波形, 橙色待办计数（1 待办） (+3 more)

### Community 30 - "昨日统计协议"
Cohesion: 0.27
Nodes (10): 昨日统计：设置页短按 A 选中、按 B 进入；A 返回主界面，失败按 B 重试, 北京时间 09:00 提醒或开机首次同步后检查，离线补显，忙时暂缓，成功展示当天不重复, 隐私模式：隐藏任务名和正文，待办转工作台，停查停显统计，不遮挡 Wi-Fi 密码, 五项聚合：活跃任务、成功交互、完成任务、已处理人工介入、64 位 Token 总数, 个人昨日统计需求（已提交，接口和统计口径待确认，尚未真实联调）, 统计查询等待 10 秒，临时失败 5 分钟后重试或按 B 重试，权限错误不自动重试, stats.daily 提案：按 Asia/Shanghai 昨日自然日查询，ack 回传 id、date、tz, 工具审批 approval：仅本次允许或拒绝 (+2 more)

### Community 31 - "伴随设备协议"
Cohesion: 0.22
Nodes (10): 草稿仅显示正文，短按 B 下滚；一屏可读或读到底后重新长按 B 约 0.8 秒发送，A 取消, 语音跟进：核对会话后按住 B 录音，最长 30 秒，松开仅请求转写, 开发环境真机验收：授权、快照、写入回执、录音、换网、升级恢复、动效与按键, audio.start 收到 ready 后上传 16 kHz 单声道 PCM，最多 1500 帧，audio.end 返回草稿, 开机 OTA：联网校时后、认证前自动检查并安装更高版本, 部署方伴随设备接入协议 v1（设备类型 vibering）, Zenava Harness Companion v1 接入与验收, OTA 同源清单与镜像：不超过 6 MiB，非活动分区校验长度和 SHA-256 后切换，保留 NVS (+2 more)

### Community 32 - "表盘视图接口"
Cohesion: 0.20
Nodes (6): namespace, namespace, namespace, connection(), daily(), dial()

### Community 33 - "无线热点筛选"
Cohesion: 0.22
Nodes (6): namespace, add(), better(), validName(), wifi_radio(), WifiEntry

### Community 34 - "早期会话详情"
Cohesion: 0.24
Nodes (10): 语音授权时闪退（回复称已修复）, 用 B 键滚动回复, 返回按钮, 按住蓝色 B 键说话, 带滚动条的最新回复文本框, 分段彩色外环（顶部蓝色弧段高亮）, 在电脑上重新申请语音识别权限, 任务详情页 (+2 more)

### Community 35 - "设置环形菜单"
Cohesion: 0.22
Nodes (10): A 键切换选项, B 键进入当前选项, 返回按钮（中心区下方左箭头）, 连接（当前选中，顶部青色粗弧高亮）, 显示设置（右上）, 隐私设置（左下）, 设置环形菜单（五段圆弧对应五个选项）, 提醒设置（右下） (+2 more)

### Community 36 - "固件使用指南"
Cohesion: 0.28
Nodes (9): 默认闲置 15 秒降亮、30 秒熄屏，熄屏保持网络，单键或触屏先唤醒, VibeRing 图文使用指南, 亮屏后按独立电源键约 2 秒，显示「松开关机」后松手, 震动提醒：总开关、所有消息和时长可调，默认 0.8 秒，可试震, 手动更新：Wi-Fi 可用且无待确认回执，首行短按 B 或点击检查，核对新版后长按 B 约 800 毫秒安装, 系统页：短按 A 循环四行，长按 A 返回设置，首行可操作，后三行只读, VibeRing 固件构建、刷写与验证说明, PlatformIO 构建与首次烧录：firmware.bin 是应用镜像，OTA 后须核对当前启动槽 (+1 more)

### Community 37 - "设备配对界面"
Cohesion: 0.25
Nodes (9): 选择添加设备并输入屏幕上的短码, 返回按钮, 工作台设置 → Zenava → 伴随设备, Zenava 圆屏配对界面, 等待工作台授权, 立即重连按钮, 配对短码（示例：DEMO-CODE）, Zenava 未绑定状态 (+1 more)

### Community 38 - "访问受限提示"
Cohesion: 0.28
Nodes (9): 返回按钮, 更换可访问工作台的网络, 立即重连按钮（青色高亮）, 刷新授权受限（403）, Zenava 工作台访问受限圆屏界面, 解除绑定按钮, Wi-Fi 管理按钮, 工作台访问受限 (+1 more)

### Community 39 - "WebSocket 读取"
Cohesion: 0.43
Nodes (7): String, header(), next(), open(), poll(), readBytes(), send()

### Community 40 - "早期连接设置"
Cohesion: 0.25
Nodes (8): 自动模式（当前选中）, 返回按钮, 局域网模式, 立即重连按钮, 中继模式, 中继在线, 圆形屏幕的连接设置界面, Wi-Fi 已连接

### Community 41 - "在线连接管理"
Cohesion: 0.32
Nodes (8): 返回, Zenava 已绑定, 立即重连（青色高亮）, Zenava 在线管理圆屏界面, Studio, 解除绑定, Wi-Fi 管理, Zenava 在线

### Community 42 - "系统诊断界面"
Cohesion: 0.32
Nodes (8): 返回操作（A 键与底部左箭头按钮）, 按 B 键检查更新, 检查更新（高亮选中）：已是最新, 原因码：0, 更新与诊断（圆形系统界面）, 当前版本 v2.0.4, Wi-Fi：已连接, 链路：Zenava 在线

### Community 43 - "固件更新确认"
Cohesion: 0.25
Nodes (8): 返回按钮, 安装更新（当前高亮选项）, 长按 B 键安装, 新版本 v2.1.0, 原因码 0, 更新与诊断（圆形屏幕界面）, Wi-Fi 已连接, 链路状态：Zenava 在线

### Community 44 - "键盘触控布局"
Cohesion: 0.33
Nodes (5): namespace, namespace, dial(), dial(), wifi_panel()

### Community 45 - "早期导出选择"
Cohesion: 0.33
Nodes (7): 返回按钮（左箭头）, CSV 文件（当前选中，橙色高亮）, 默认导出什么格式？（单选）, Excel 文件（未选中）, 04 导出：需要你选择（圆形界面）, 按住 B 键 0.8 秒确认, 外围分段圆环（左下弧段橙色高亮）

### Community 46 - "导出选项界面"
Cohesion: 0.33
Nodes (7): 左箭头返回按钮, CSV 文件（橙色高亮，单选钮已选中）, Excel 文件（空心单选钮，未选中）, 导出格式单选, 按住 B 0.8 秒确认, 圆屏单选界面：02 单选 · 导出设置, 五段彩色外环（右上橙色弧段加粗高亮）

### Community 47 - "密码连接确认"
Cohesion: 0.38
Nodes (7): 返回按钮, 连接按钮, 目标网络 Demo Wi-Fi, 屏幕 QWERTY 键盘（小写、123、空格、退格）, 明文密码输入框与长度计数（8/63）, 试连成功后保存, Wi-Fi 密码输入与连接界面

### Community 48 - "流光运动算法"
Cohesion: 0.33
Nodes (4): Glint, namespace, glide(), motion()

### Community 49 - "会话协议测试"
Cohesion: 0.40
Nodes (5): JsonDocument, string, fits(), main(), parse()

### Community 50 - "无线网络规则"
Cohesion: 0.33
Nodes (6): Wi-Fi 视图展示最多十二个附近热点和六个已存热点；槽位从 1 开始，0 表示未知或未保存，任务号 0 表示忙或不可用, 屏幕键盘点按即执行，切换大小写或符号布局时保持控制键焦点；密码 8 至 63 字节才可连接, 存在备用网络时，关联后给校时和云握手保留 45 秒；有快照的会话结束后重置计时, 六个已存网络按槽位轮询，设置首选不重排，删除才压缩编号, 附近热点仅接收有效完整的 UTF-8 名称；重名和满额时优先可用热点，展示按信号降序, 试连候选与已存列表隔离；核对新连接、IP、支持状态及目标 SSID，复用已存密码时兼容旧 64 字节 PSK 且无需写闪存

### Community 51 - "无线试连测试"
Cohesion: 0.60
Nodes (5): jobs(), joinTrial(), main(), scanDuringReconnect(), scanList()

### Community 52 - "访问受限总览"
Cohesion: 0.40
Nodes (6): 剩余电量 82%, VibeRing 工作台访问受限首页（圆形分段刻度盘）, 请切换网络, VibeRing（紫蓝青渐变波形标识）, Wi-Fi 已连接（青色图标和文字）, 工作台访问受限

### Community 53 - "网络持久化测试"
Cohesion: 0.50
Nodes (4): stage(), main(), storage(), wifi_profiles

### Community 56 - "屏幕与振动策略"
Cohesion: 0.67
Nodes (3): 震动默认 800 毫秒，双震中隔 120 毫秒，脉冲结束后再留 150 毫秒防连震, 默认 30 秒息屏；只有本地交互或新消息能续期、唤醒，重连与普通网络流量不续期, 显示诊断分开统计消息唤醒、消息震动与马达错误

## Ambiguous Edges - Review These
- `动效：开（青色边框高亮）` → `外围五段圆环（右上弧段高亮）`  [AMBIGUOUS]
  docs/images/v2.0.4/display.png · relation: conceptually_related_to

## Knowledge Gaps
- **213 isolated node(s):** `Path`, `namespace`, `Fits`, `Action`, `namespace` (+208 more)
  These have ≤1 connection - possible missing edges or undocumented components.
- **5 thin communities (<3 nodes) omitted from report** — run `graphify query` to explore isolated nodes.

## Suggested Questions
_Questions this graph is uniquely positioned to answer:_

- **What is the exact relationship between `动效：开（青色边框高亮）` and `外围五段圆环（右上弧段高亮）`?**
  _Edge tagged AMBIGUOUS (relation: conceptually_related_to) - confidence is low._
- **Why does `VibeRing 交互设计与验收方法` connect `任务交互规范` to `主循环及按键分发`, `连接与传输队列`, `圆屏绘制组件`, `OTA 固件下载`, `表端网络面板`, `授权与更新清单`, `实体按键时序测试`, `运行架构与部署`, `任务概览界面`, `网络管理指南`, `设备授权测试`, `密码键盘界面`, `会话滚动阅读`, `任务状态动效`, `伴随设备协议`, `表盘视图接口`, `无线热点筛选`, `固件使用指南`, `访问受限提示`, `系统诊断界面`, `固件更新确认`, `键盘触控布局`, `导出选项界面`, `密码连接确认`, `流光运动算法`, `访问受限总览`?**
  _High betweenness centrality (0.644) - this node is a cross-community bridge._
- **Why does `Zenava Harness Companion v1 接入与验收` connect `伴随设备协议` to `桌面配网校验`, `固件使用指南`, `设备配对界面`, `在线连接管理`, `运行架构与部署`, `任务交互规范`, `昨日统计协议`?**
  _High betweenness centrality (0.156) - this node is a cross-community bridge._
- **Why does `VibeRing 项目总览与快速上手` connect `运行架构与部署` to `桌面配网校验`, `固件使用指南`, `导出选项界面`, `任务概览界面`, `网络管理指南`, `任务交互规范`, `任务状态动效`, `伴随设备协议`?**
  _High betweenness centrality (0.141) - this node is a cross-community bridge._
- **Are the 31 inferred relationships involving `millis()` (e.g. with `enter()` and `poll()`) actually correct?**
  _`millis()` has 31 INFERRED edges - model-reasoned connections that need verification._
- **Are the 13 inferred relationships involving `ValueError` (e.g. with `secure_directory()` and `usb_token()`) actually correct?**
  _`ValueError` has 13 INFERRED edges - model-reasoned connections that need verification._
- **What connects `VibeRing USB Wi-Fi utility.`, `Private storage for the USB management key. Wi-Fi credentials stay on the watch.`, `VibeRing USB initialization and authenticated Wi-Fi management.` to the rest of the system?**
  _246 weakly-connected nodes found - possible documentation gaps or missing edges._