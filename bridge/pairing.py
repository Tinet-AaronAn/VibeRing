"""Local enrollment. No Wi-Fi password in shell arguments, files or logs."""
import base64
import datetime as dt
import getpass
import hmac
import ipaddress
import json
from pathlib import Path
import re
import secrets
import ssl
import sys
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID
import serial

from .relay import MAC_PORT, WATCH_PORT


def certificate(host: str, *, client=False):
    """Independent one-use issuer per identity. Never persist a signing key."""
    ca_key, key = (ec.generate_private_key(ec.SECP256R1()) for _ in range(2))
    now = dt.datetime.now(dt.timezone.utc)
    issuer = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "VibeRing private CA")])
    builder = (x509.CertificateBuilder().issuer_name(issuer)
               .not_valid_before(now - dt.timedelta(days=1))
               .not_valid_after(now + dt.timedelta(days=730)))
    ca = (builder.subject_name(issuer).serial_number(x509.random_serial_number())
          .public_key(ca_key.public_key())
          .add_extension(x509.BasicConstraints(ca=True, path_length=0), True)
          .add_extension(x509.KeyUsage(False, False, False, False, False, True, True, False, False), True)
          .add_extension(x509.SubjectKeyIdentifier.from_public_key(ca_key.public_key()), False)
          .sign(ca_key, hashes.SHA256()))
    # Older mbedTLS checks the literal IP as a dNSName, newer clients use iPAddress.
    names = [x509.DNSName(host)]
    try:
        names.append(x509.IPAddress(ipaddress.IPv4Address(host)))
    except ipaddress.AddressValueError:
        pass
    usage = ExtendedKeyUsageOID.CLIENT_AUTH if client else ExtendedKeyUsageOID.SERVER_AUTH
    server = (builder.subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, host[:64])]))
              .serial_number(x509.random_serial_number()).public_key(key.public_key())
              .add_extension(x509.SubjectAlternativeName(names), False)
              .add_extension(x509.BasicConstraints(ca=False, path_length=None), True)
              .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(ca_key.public_key()), False)
              .add_extension(x509.ExtendedKeyUsage([usage]), False)
              .sign(ca_key, hashes.SHA256()))
    pem = serialization.Encoding.PEM
    return (key.private_bytes(pem, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()),
            server.public_bytes(pem), ca.public_bytes(pem))


def save(directory, files):
    for filename, data in files.items():
        with (directory / filename).open("xb") as f:
            (directory / filename).chmod(0o600)
            f.write(data)


def initialize(directory: Path, host: str, port: int):
    address = ipaddress.IPv4Address(host)
    if address.is_unspecified or address.is_multicast or not address.is_private or not 1024 <= port <= 65535:
        raise ValueError("请使用 Mac 的局域网 IPv4 地址和 1024–65535 端口")
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    if directory.is_symlink() or directory.stat().st_mode & 0o077:
        raise ValueError("配对目录不可共享，请检查目录权限 (0700)")
    paths = ["config.json", "ca.pem", "server.pem", "key.pem"]
    if any((directory / f).exists() for f in paths):
        raise ValueError("已配对；如要更换主机地址，请先停止服务并妥善移走旧配置")
    key, server, ca = certificate(host)
    config = {"host": host, "port": port, "token": secrets.token_hex(32)}
    save(directory, {"key.pem": key, "server.pem": server, "ca.pem": ca,
                     "config.json": json.dumps(config).encode()})


def initialize_relay(directory: Path, host: str, watch_port=WATCH_PORT, mac_port=MAC_PORT):
    if (len(host) > 253 or not all(re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", part)
                                   for part in host.split(".")) or watch_port == mac_port
            or not all(1 <= port <= 65535 for port in (watch_port, mac_port))):
        raise ValueError("请指定纯域名或 IPv4 地址和两个不同的 TCP 端口")
    if directory.is_symlink() or directory.stat().st_mode & 0o077:
        raise ValueError("请检查配对目录权限 (0700)")
    load(directory)
    root = directory / "relay"
    root.mkdir(mode=0o700)  # fail rather than silently replace deployed identities
    for side in ("mac", "server"):
        (root / side).mkdir(mode=0o700)
    key, cert, ca = certificate(host)
    client_key, client_cert, client_ca = certificate("vibering-mac", client=True)
    save(root / "server", {"key.pem": key, "cert.pem": cert, "ca.pem": client_ca})
    save(root / "mac", {"key.pem": client_key, "cert.pem": client_cert, "ca.pem": ca})
    config = dict(relayHost=host, relayPort=watch_port, uplinkPort=mac_port)
    save(root, {"endpoint.json": json.dumps(config).encode()})


def relay_config(directory):
    return json.loads((directory / "relay/endpoint.json").read_bytes())


def load(directory):
    config = json.loads((directory / "config.json").read_text())
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(directory / "server.pem", directory / "key.pem")
    return config, context


def exchange(device, request, expected, seconds):
    deadline = time.monotonic() + seconds
    ask_again = 0
    while time.monotonic() < deadline:
        if time.monotonic() >= ask_again:
            device.write(json.dumps(request, ensure_ascii=False, separators=(",", ":")).encode() + b"\n")
            ask_again = time.monotonic() + 1 if request["type"] == "status" else deadline
        try:
            response = json.loads(device.read_until(b"\n", 4096))
        except (UnicodeError, ValueError):
            continue  # boot text or partial line
        if isinstance(response, dict) and response.get("type") == expected:
            return response
    raise TimeoutError("设备未返回预期回执，请检查固件和 USB 串口")


def seed_home(directory, device, status):
    from .desk import Desk, PAGE_SIZE
    from .history import History

    if not status["configured"] or status["online"] or status.get("cachedSlots") != 0:
        raise ValueError("仅可给已配对、离线、首页缓存为空的新版手表首次填充")
    token = load(directory)[0]["token"].encode("ascii")
    desk = Desk()
    History(directory, token, desk).restore()
    names = [""] * PAGE_SIZE
    for task in desk.tasks.values():
        if task.page == 1:
            names[task.position - 1] = task.topic or task.name
    if not any(names):
        raise ValueError("Mac 没有可恢复的首页简称")
    challenge = exchange(device, {"type": "homeChallenge"}, "homeChallenge", 3)
    nonce = challenge.get("nonce")
    if not isinstance(nonce, str) or not re.fullmatch("[0-9a-f]{24}", nonce):
        raise ValueError("手表未返回有效的首页恢复请求")
    context = b"VibeRing/usb-home/v1"
    key = hmac.digest(token, context, "sha256")
    data = json.dumps(names, ensure_ascii=False, separators=(",", ":")).encode()
    sealed = AESGCM(key).encrypt(bytes.fromhex(nonce), data, context)
    result = exchange(device, {"type": "homeSeed", "bundle": base64.b64encode(sealed).decode()},
                      "homeSaved", 4)
    if result.get("cachedSlots") != sum(map(bool, names)):
        raise ValueError("首页恢复数量不符，请在联网同步后核实")
    print("首页只读缓存已恢复，条数：", result["cachedSlots"])


def usb(directory, port, action, *, relay=False):
    with serial.Serial(port, 115200, timeout=0.4, write_timeout=3, exclusive=True) as device:
        status = exchange(device, {"type": "status"}, "status", 8)
        if not all(type(status.get(k)) is bool for k in ("configured", "wifi", "online")):
            raise ValueError("无法确认当前设备运行 VibeRing 固件")
        if action == "status":
            fields = ("version", "screenOff", "screenOffSeconds", "powerKeyGuard", "cachedSlots",
                      "brightness", "vibration", "allMessages", "vibrationMs",
                      "messageWakes", "messageBuzzes", "motorErrors",
                      "voiceSlots", "previewSlots",
                      "configured", "wifi", "online", "phase", "wl", "reason",
                      "attempts", "tls", "snapshots", "uptime", "relayCapable",
                      "relayConfigured", "route", "link")
            print({k: status[k] for k in fields if k in status})
            return
        if action == "seed-home":
            return seed_home(directory, device, status)
        if action == "unpair":
            exchange(device, {"type": "unpair"}, "unpaired", 8)
            print("已清除设备配对。")
            return
        if not sys.stdin.isatty():
            raise ValueError("请直接在本机交互终端配网")
        config, _ = load(directory)
        if relay:
            if status.get("relayCapable") is not True:
                raise ValueError("请先更新支持中继的 StopWatch 固件，未改动配对")
            endpoint = relay_config(directory)
            config.update(relayHost=endpoint["relayHost"], relayPort=endpoint["relayPort"])
            print(f"备用中继：{config['relayHost']}:{config['relayPort']}")
        print(f"USB {port} → {config['host']}:{config['port']}，仅使用受信任的自有设备。")
        ssid = input("2.4 GHz Wi-Fi 名称：")
        password = getpass.getpass("Wi-Fi 密码（不回显）：")
        if not 1 <= len(ssid.encode()) <= 32 or not 8 <= len(password.encode()) <= 63:
            raise ValueError("请使用 1–32 字节 SSID 与 8–63 字节 WPA 个人网络密码")
        request = dict(config, type="pair", ca=(directory / "ca.pem").read_text(),
                       ssid=ssid, password=password)
        if len(json.dumps(request, ensure_ascii=False, separators=(",", ":")).encode()) >= 4096:
            raise ValueError("配对数据超出固件容量")
        exchange(device, request, "paired", 12)
        print("设备已保存配对配置。启动 Bridge 后检查 online 状态。")
