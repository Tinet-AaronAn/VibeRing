# VibeRing v2.0.4 固件

目标是 M5Stack StopWatch（ESP32-S3、16 MB Flash、8 MB OPI PSRAM、466 × 466 圆屏）。固件直接连接 Zenava Harness。当前信任域名和根证书分别见 `include/zenava_auth_logic.h` 和 `include/zenava_ca.h`。变更部署时需要核对受信任的工作台域名和完整证书链后重新构建。不要用关闭验证的方式排查校时或证书问题。

## 构建

在项目根目录安装 `uv` 后运行：

```sh
make firmware
make test
```

`make firmware` 只构建，不连接串口。PlatformIO 下载的工具链和依赖在 `firmware/.pio/`。应用镜像为 `firmware/.pio/build/m5stack-stopwatch/firmware.bin`，不是合并镜像。主机测试需要 C++11；`pkg-config` 能找到 `mbedcrypto` 时会测试绑定记录的加解密与跨版本兼容性，能找到 SDL2 时会运行真实绘制代码的内存交互测试。界面字库随仓库分发，普通构建不需要重建。

## 已安装固件：优先从表上更新

<p align="center">
  <img src="../docs/images/v2.0.4/settings.png" width="290" alt="设置首页：点击左侧系统或底部的 v2.0.4">
  <img src="../docs/images/v2.0.4/system.png" width="290" alt="更新与诊断：首行检查更新，下面显示 Wi-Fi、原因码和链路">
</p>

从 2.0.2 起，可在「设置 → 系统」检查更新。短按 A 切换行，长按 A 返回。选中首行后短按 B 检查，出现新版本提示时长按 B 约 0.8 秒才开始安装。开机联网校时后仍会执行自动更新检查。显示「服务未授权」时核对更新接口的访问策略，不要清除设备绑定。

## 首次烧录与开发调试

先用 `uv run --locked python -m serial.tools.list_ports -v` 确认目标端口。下面用 macOS 示例端口说明。

- **首次安装**：核对板型、备份原固件和数据后，用 `uvx --from platformio==6.2.0 pio run -d firmware -t upload --upload-port /dev/cu.usbmodem2101` 写入引导程序、分区表与应用。
- **已使用本项目默认 16 MB 分区且从 0x10000 启动的设备**：仅升级应用时用 `uvx --from esptool==5.7.0 esptool --chip esp32s3 -p /dev/cu.usbmodem2101 write-flash 0x10000 firmware/.pio/build/m5stack-stopwatch/firmware.bin`。对于其他布局或启用安全启动、Flash 加密的设备，不要照搬此命令。

**OTA 之后不要假定活动分区仍在 `0x10000`。** 先核对分区表、当前启动槽和镜像大小。不能确定时优先使用表端更新。保留配置需要保留原 NVS 分区和 USB 管理身份，不要整片擦除。

首次从旧架构迁移时，只保留原配网记录中的 Wi-Fi 列表、首选项和 USB 管理密钥，清除旧首页标签、旧服务地址与选路。此迁移单向执行，刷回旧应用不能恢复旧配置。

## 刷写后验证

运行 `make status PORT=/dev/cu.usbmodem2101`，替换为实际串口。先核对 `version` 与 `configured`，再等待手表从已保存的网络中获得 IP。已绑定设备应先恢复 `bound=true`，在工作台可达且首份快照到达后变为 `online=true`。首次使用见[账号绑定](../docs/介绍.md#首次连接)，异常见[诊断顺序](../docs/INTERNAL_README.md#usb-诊断顺序)。

按住 A+B 约 0.8 秒进入「设置 → 连接」。确认授权状态是「已绑定」，而非「已绑定·仅本次」。首次从未持久化授权的旧版升级需重新配对一次。验证恢复时不要点击「解除绑定」；主动解绑需要再次确认，以工作台返回 HTTP 204 为准。

## 原生界面验证

安装 SDL2、`pkg-config` 并构建过一次固件后，在仓库根目录执行以下命令。测试数据不访问真实设备或工作台，输出保存在 `firmware/.build/`。

```sh
make -C firmware -f tests/face.mk wifi-panel
make -C firmware -f tests/face.mk swim
```

第一项检验键盘焦点、试连请求、信号图标和圆弧像素；第二项生成 `track-swim.gif`。桌面渲染可验证布局，真机帧率、触控手感和网络恢复需另行验证。参见[交互设计](../docs/interaction-design.md)与[真机验收](../docs/harness-integration-spec.md#开发环境验收清单)。
