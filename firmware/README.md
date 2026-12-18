# VibeRing 2.0 固件

目标是 M5Stack StopWatch（ESP32-S3、16 MB Flash、8 MB OPI PSRAM、466 × 466 圆屏）。固件直接连接 Zenava Harness。当前信任域名和根证书分别见 `include/zenava_auth_logic.h` 和 `include/zenava_ca.h`。变更部署时需要核对受信任的工作台域名和完整证书链后重新构建。不要用关闭验证的方式排查校时或证书问题。

## 构建

在项目根目录安装 `uv` 后运行：

```sh
make firmware
make test
```

`make firmware` 只构建，不连接串口。PlatformIO 下载的工具链和依赖在 `firmware/.pio/`。应用镜像为 `firmware/.pio/build/m5stack-stopwatch/firmware.bin`，不是合并镜像。主机测试需要 C++11；`pkg-config` 能找到 `mbedcrypto` 时会测试绑定记录的加解密与跨版本兼容性，能找到 SDL2 时会运行真实绘制代码的内存交互测试。界面字库随仓库分发，普通构建不需要重建。

## 烧录

先用 `uv run --locked python -m serial.tools.list_ports -v` 确认目标端口。下面用 macOS 示例端口说明。

- **首次安装**：核对板型、备份原固件和数据后，用 `uvx --from platformio==6.2.0 pio run -d firmware -t upload --upload-port /dev/cu.usbmodem2101` 写入引导程序、分区表与应用。
- **已使用本项目默认 16 MB 分区且从 0x10000 启动的设备**：仅升级应用时用 `uvx --from esptool==5.7.0 esptool --chip esp32s3 -p /dev/cu.usbmodem2101 write-flash 0x10000 firmware/.pio/build/m5stack-stopwatch/firmware.bin`。对于其他布局或启用安全启动、Flash 加密的设备，不要照搬此命令。

首次启动会从旧配网记录中仅迁移 Wi-Fi 列表、首选项和 USB 管理密钥，清除旧首页标签、旧服务地址与选路。此迁移单向执行，刷回旧应用不能恢复旧配置。完成后用 `make status PORT=/dev/cu.usbmodem2101` 核对 `version` 和 `configured`。然后按[工作台绑定说明](../README.md)授权。

## 运行

按住 A+B 约 0.8 秒进入设置。连接页提供工作台绑定/解绑、重新连接和 Wi-Fi 管理。解绑需要再次确认，成功以工作台返回 HTTP 204 为准。2.0.1 起普通开发板也会保存绑定。升级后如显示「未绑定」，请完成一次授权；确认显示「已绑定」而非「已绑定·仅本次」。重启后可用 `make status` 核对 `bound`，联网校时并恢复会话后再核对 `online`。保留绑定时不要擦除 NVS 或整片 Flash。

任务列表仅来自当前连接的完整快照。长按 B 确认提问与审批；普通会话详情中长按 B 开始语音，松开等待草稿，核对后再次长按 B 确认。网络中断、更换目标或熄屏都不会自动提交。
