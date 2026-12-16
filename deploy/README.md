# VibeRing 单设备中继

适用于获准使用的 Linux 主机，独立中继要求 Python 3.10+、OpenSSL 1.1.1+ 和支持 `LoadCredential` 的 systemd（≥247）。Mac 端仍需 Python 3.11+。服务器无需 pip、数据库或公网 CA。一个进程服务一台 Mac 和一块手表，不适合多租户。

默认占用两个独立的 TCP 端口：Mac 主动连接 9443（TLS 1.3 双向证书），手表连接 9442（WSS 透传，证书由 Mac 提供）。DNS 需要 IPv4 A 记录或直接使用 IPv4。**这不是 HTTPS 站点**，不能放到会终止 TLS 的 HTTP 代理或 CDN 后面。若端口被占用，选其他获准的高端口，在 Mac 生成配置和服务文件中同步修改；不要停用原有业务。

手表用配对时取得的私有 CA 验证 Mac，Mac 在这条加密连接里核验设备身份。服务器只能看到连接地址、握手元数据（可能含 Mac 内网地址）、流量大小和时间。程序不记录任务内容，不保存离线消息。手表入口直到 Mac 验证前都可能被无效握手短暂占用，生产环境应按组织要求限制端口来源及连接速率，尤其是 Mac 的入口。

## 准备

1. 由 Mac 所有者在项目根目录执行 `uv run --locked python -m bridge relay-init relay.example.org`，替换成实际获准域名。非默认端口用 `--mac-port`、`--watch-port`。此命令只在本机生成材料，已存在时拒绝覆盖。
2. 部署包 `vibering-relay.tar.gz` 仅含程序、本说明和服务文件。**另行**通过组织批准的安全渠道交付 `~/.vibering/relay/server/` 中的三个文件，解压后放在当前目录的 `server/` 下，目录 0700、文件 0600。不要交付 `~/.vibering/relay/mac/`、`~/.vibering/config.json` 或整个配对目录。

## 安装

仅在已批准部署的主机执行。示例假定压缩包与 `server/` 在同一私有目录中，服务名及目标路径尚未被占用。

```sh
python3 --version
systemctl --version
tar -xzf vibering-relay.tar.gz
sudo install -d -m 755 /opt/vibering-relay
sudo install -m 644 relay.py /opt/vibering-relay/relay.py
sudo install -d -m 700 /etc/vibering-relay
sudo install -m 600 server/ca.pem server/cert.pem server/key.pem /etc/vibering-relay/
sudo install -m 644 vibering-relay.service /etc/systemd/system/vibering-relay.service
sudo systemd-analyze verify /etc/systemd/system/vibering-relay.service
sudo systemctl daemon-reload
sudo systemctl enable --now vibering-relay
sudo systemctl status vibering-relay
```

若不用 systemd，可在专用低权限账号下运行 `python3 -I -B relay.py ./server --bind 0.0.0.0 --mac-port 9443 --watch-port 9442`。不要让其他用户读取密钥。

## 验收与停用

- Mac 启动 `make relay-demo` 后，另一个终端的 `make inspect` 应出现 `relay: ready`，此时还不能判定手表在线。手表完成 `make pair-relay` 并经中继收到快照后，应为 `online: true` 且 `link: relay`。
- 先用演示任务测试响应、断线和重连。Mac 退出或网络中断时手表应停止接受提交。原生审批是否可用与中继无关。
- 停用可执行 `sudo systemctl disable --now vibering-relay`，Mac 切回 `make start`。密钥丢失或到期前（两年有效期）应停止旧服务，妥善移走 Mac 的旧 `relay/`，重新生成并更换两端证书。不要把私钥加入压缩包、工单或日志。
