# VibeRing 2.0 研发说明

运行时只有手表和 Zenava Harness。部署方维护设备授权、会话投影、语音转写与命令仲裁。手表处理联网、用户交互和音频采集。电脑工具只负责配网，可在初始化后退出。

## 固件边界

- `firmware/src/transport.cpp`：网络任务独占无线电、HTTPS 和 WSS。主循环处理 USB 命令、Wi-Fi 配置落盘和表盘。Wi-Fi 切换会结束旧会话，收发帧携带本地连接编号，旧帧不会进入下一条连接。
- `zenava_auth.cpp`、`zenava_auth_logic.h`、`zenava_ca.h`：固定开发主机和 CA，校时后验证证书链、主机名和期限。设备码与访问凭据不进入显示、日志、USB 或 URL。开机先恢复刷新令牌，联网校时后换取新的访问令牌。
- `zenava_storage.h`：普通板以 USB 管理密钥为密钥材料，使用 HMAC-SHA256 和独立用途标签、出厂 MAC 派生 AES-256-GCM 密钥。每次轮换使用新的 96 位随机数，以部署主机名为附加认证数据，整条记录写入 `watch-net/zenava-v1`。格式独立于固件版本。管理密钥也在 Flash 中，不能抵御整片读取。已同时开启 Flash 和 NVS 加密的设备沿用 `zenava-dev-v1/refresh`。
- `ota.cpp`、`ota_logic.h`：开机联网校时后自动检查并安装新版。「系统」页也可请求手动检查；网络任务释放 WSS、读取清单后恢复会话，只有用户长按 B 确认才下载本次展示的版本。两条路径共用同源 HTTPS、大小和 SHA-256 校验，流式写入非活动 OTA 应用分区，不修改 NVS。更新服务返回 401/403 不触发 Zenava 解绑。
- `zenava_socket.cpp`、`companion_wire.h`：WSS Upgrade 校验、客户端掩码、下行分片和控制帧。上行文本最多 32 KiB，二进制仅限 640 字节的录音帧。下行按完整消息限制在 192 KiB。
- `companion.h`、`main.cpp`：在 `welcome` 后建立能力集，收到首次完整快照后才允许操作。按会话 `id` 维持选择，写入同时校验 `turn` 和请求标识。权限变化、断线或请求替换时清除旧的交互状态。
- `voice.cpp`、`dictation.cpp`：麦克风采集和草稿确认状态机。录音的流 ID 与最终续问的命令 ID 独立。未确认的指令不持久化、不自动提交。
- `wifi_storage.h`、`wifi_radio.h`、`wifi_panel.cpp`：网络资料迁移、离线重连、异步扫描、试连和表端键盘。`bridge/` 是历史保留的 Python 模块名，仅提供 USB 命令和窗口。

## 开发与验证

按[固件说明](../firmware/README.md)准备开发环境。`make firmware` 使用 `pyproject.toml` 的版本号；`make test` 运行 Python 用例和固件主机测试。测试不会请求真实账号授权。更新设备静态文案时，使用现有 Noto Sans SC 归档和 `uv run --script firmware/tools/dial_type.py` 刷新 VLW 字形，原始归档校验值见脚本。

排查顺序：USB `status` 的 `configured`、`wifi`、`bound`、`online`，再看 `phase` 和快照计数。`rssi` 为信号强度（dBm，0 表示未知）。`authStage` 和 `authHttp` 标识当前授权失败阶段和 HTTP 状态，`accessRestricted` 表示访问限制；这几项不包含响应正文。切勿输出令牌、原始任务、音频或完整审批参数。服务端的授权范围和上线前真机验收见[接入与验收](harness-integration-spec.md)。
