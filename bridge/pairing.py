"""VibeRing USB initialization and authenticated Wi-Fi management."""
import base64
import hmac
import json
import re
import secrets
import sys
import time

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
import serial

from .local import usb_token


class NotConfigured(ValueError):
    """A verified status reply indicates the watch needs first-time setup."""


def exchange(device, request, expected, seconds):
    deadline = time.monotonic() + seconds
    ask_again = 0
    probe = request["type"] in ("wifiChallenge", "wifi", "pair", "photoBegin", "photoChunk", "photoCommit",
                                "photoClear", "photoDial", "photoDialClear", "flashDiagnostics")
    partial = b""
    while time.monotonic() < deadline:
        if time.monotonic() >= ask_again:
            device.write(json.dumps(request, ensure_ascii=False, separators=(",", ":")).encode() + b"\n")
            ask_again = time.monotonic() + 1 if request["type"] in ("status", "diagnostics") else deadline
        line = partial + device.read_until(b"\n", 4096)
        if not line.endswith(b"\n"):
            # ESP32-S3 USB CDC can hold a reply until the next transmission.
            # Poke it once with status, never replay a potentially applied edit.
            if probe:
                device.write(b'{"type":"status"}\n')
                probe = False
            partial = line if len(line) < 4096 else b""
            continue
        partial = b""
        try:
            response = json.loads(line)
        except (UnicodeError, ValueError):
            continue  # boot text or partial line
        if isinstance(response, dict) and response.get("type") == expected:
            return response
        if isinstance(response, dict) and response.get("type") == "error" and request["type"] != "status":
            raise ValueError("设备拒绝操作，请核对 USB 配对、网络序号和手表状态")
    raise TimeoutError("设备未返回预期回执，请检查固件和 USB 串口")


def _serial(port):
    # Win32 opens COM ports exclusively; pyserial's exclusive flag is POSIX-only.
    options = {} if sys.platform == "win32" else {"exclusive": True}
    return serial.Serial(port, 115200, timeout=0.4, write_timeout=3, **options)


OTA_ERRORS = ("none", "offline", "memory", "tls", "request", "http", "protocol", "manifest",
              "range", "timeout", "deadline", "disconnect", "size", "target", "digest", "partition",
              "flash-begin", "flash-write", "flash-end", "boot-slot", "cache")


def _status(device):
    status = exchange(device, {"type": "status"}, "status", 8)
    if not all(type(status.get(k)) is bool for k in ("configured", "wifi", "online", "bound")):
        raise ValueError("无法确认手表状态，请检查 USB 端口并更新至 VibeRing 2.0 固件")
    flags = ("configured", "local", "wifi", "online", "bound", "wifiCapable", "wifiUi",
             "screenOff", "powerKeyGuard", "vibration", "allMessages", "accessRestricted",
             "photo", "wakePhoto", "ota", "display", "touch", "pmu", "extendedStorage")
    numbers = ("screenOffSeconds", "cachedSlots", "brightness", "vibrationMs", "messageWakes",
               "messageBuzzes", "motorErrors", "previewSlots", "voiceSlots", "wl", "reason", "attempts",
               "snapshots", "uptime", "rssi", "authHttp")
    result = {key: status[key] for key in flags if type(status.get(key)) is bool}
    result.update({key: status[key] for key in numbers if type(status.get(key)) is int})
    for key in ("version", "phase"):
        value = status.get(key)
        if isinstance(value, str) and re.fullmatch(r"[A-Za-z0-9._+-]{1,32}", value):
            result[key] = value
    if status.get("boardId") in ("m5stack-stopwatch", "waveshare-175c"):
        result["boardId"] = status["boardId"]
    offset = status.get("runningOffset")
    if result.get("boardId") == "waveshare-175c" and type(offset) is int and offset in (0x10000, 0x650000):
        result["runningOffset"] = hex(offset)
    if status.get("link") in ("zenava", "offline"):
        result["link"] = status["link"]
    if status.get("authStage") in ("none", "device", "poll", "refresh", "revoke", "handshake"):
        result["authStage"] = status["authStage"]
    if status.get("otaState") in ("pending", "checking", "available", "install-pending", "downloading",
                                  "up-to-date", "unauthorized", "failed", "install-failed", "rebooting"):
        result["otaState"] = status["otaState"]
    if status.get("otaError") in OTA_ERRORS:
        result["otaError"] = status["otaError"]
    for key, low, high in (("otaProgress", 0, 100), ("otaRetries", 0, 255),
                           ("otaBytes", 0, 2**32-1), ("otaTotal", 0, 2**32-1),
                           ("otaBytesPerSecond", 0, 2**32-1), ("otaHttp", 0, 999),
                           ("otaCode", -2**31, 2**31-1)):
        value = status.get(key)
        if type(value) is int and low <= value <= high:
            result[key] = value
    return result


def _diagnostics(device):
    events = exchange(device, {"type": "diagnostics"}, "diagnostics", 8).get("events")
    if not isinstance(events, list) or len(events) > 56:
        raise ValueError("设备返回的诊断日志无效")
    for row in events:
        if not (isinstance(row, list) and len(row) == 4
                and type(row[0]) is int and 0 <= row[0] < 2**32
                and isinstance(row[1], str) and re.fullmatch(r"[a-z0-9_.]{1,23}", row[1])
                and all(type(n) is int and -2**31 <= n < 2**31 for n in row[2:])):
            raise ValueError("设备返回的诊断事件无效")
    return events


def _flash_diagnostics(device):
    reply = exchange(device, {"type": "flashDiagnostics"}, "flashDiagnostics", 8)
    events = reply.get("events")
    if type(reply.get("available")) is not bool or not isinstance(events, list) or len(events) > 16:
        raise ValueError("设备返回的持久化诊断日志无效")
    for item in events:
        if not isinstance(item, dict) or item.get("type") not in ("boot", "wifi", "ota", "audioWrite"):
            raise ValueError("设备返回的持久化诊断事件无效")
        limits = {k: (0, 2**32 - 1) for k in ("seq", "boot", "ms")}
        labels = {"type"}
        if item["type"] == "audioWrite":
            limits.update(writeMs=(0, 2**31 - 1), tlsError=(-2**31, 2**31 - 1), queued=(0, 255))
        elif item["type"] == "ota":
            labels.update(("stage", "error"))
            if item.get("stage") not in ("check", "install") or item.get("error") not in OTA_ERRORS:
                raise ValueError("未知 OTA 诊断事件")
            limits.update(code=(-2**31, 2**31 - 1), http=(0, 999), progress=(0, 100), retries=(0, 255))
        else:
            limits["reason"] = (-2**31, 2**31 - 1)
        if set(item) != labels | limits.keys() or any(
                type(item[key]) is not int or not low <= item[key] <= high
                for key, (low, high) in limits.items()):
            raise ValueError("持久化诊断字段无效")
    return {"available": reply["available"], "events": events}


def _wifi_request(directory, device, request, *, local=False):
    if local:
        # A watch-created identity has no shared key with this computer.
        frame = dict(request, type="wifiLocal")
        response = exchange(device, frame, "wifiLocalResult", 5)
        result = response.get("result")
        if not isinstance(result, dict) or result.get("action") != request["action"]:
            raise ValueError("设备返回的管理回执无效")
        return result
    token = usb_token(directory).encode("ascii")
    challenge = exchange(device, {"type": "wifiChallenge"}, "wifiChallenge", 3).get("nonce")
    if not isinstance(challenge, str) or not re.fullmatch(r"[0-9a-f]{24}", challenge):
        raise ValueError("设备未返回有效的 Wi-Fi 管理请求")
    challenge = bytes.fromhex(challenge)
    client = secrets.token_bytes(12)
    data = json.dumps(request, ensure_ascii=False, separators=(",", ":")).encode()
    key = hmac.digest(token, b"VibeRing/usb-wifi/request/v1", "sha256")
    packet = client + AESGCM(key).encrypt(client, data, challenge)
    response = exchange(device, {"type": "wifi", "bundle": base64.b64encode(packet).decode()},
                        "wifiResult", 30 if request["action"] == "unpair" else 5)
    try:
        sealed = base64.b64decode(response["bundle"], validate=True)
        key = hmac.digest(token, b"VibeRing/usb-wifi/reply/v1", "sha256")
        result = json.loads(AESGCM(key).decrypt(challenge, sealed, client))
        if not isinstance(result, dict) or result.get("action") != request["action"]:
            raise ValueError
    except (KeyError, TypeError, ValueError, InvalidTag):
        raise ValueError("无法验证设备回执，请核对配对电脑及设备状态") from None
    return result


def wifi_profiles(directory, port, action, index=None, *, expected_name=None):
    """Validate both console and window requests. The device never returns passwords."""
    if action in ("remove", "prefer"):
        if type(index) is not int or not 1 <= index <= 6:
            raise ValueError("请指定已保存的网络序号（1–6）")
    elif action != "list" or index is not None:
        raise ValueError("请使用 list、remove 序号或 prefer 序号")
    with _serial(port) as device:
        status = _status(device)
        local = status.get("local") is True and not status["configured"]
        if not status["configured"] and not local:
            raise NotConfigured("请先通过 USB 初始化手表")
        if status.get("wifiCapable") is not True:
            raise ValueError("请先更新支持多 Wi-Fi 的手表固件")
        request = {"action": action}
        if index is not None:
            request["index"] = index
            if expected_name is not None:
                if status.get("wifiUi") is not True:
                    raise ValueError("请先将手表固件升级到 V2.0。")
                request["ssid"] = expected_name
        result = _wifi_request(directory, device, request, local=local)

    count, current, preferred = (result.get(k) for k in ("count", "current", "preferred"))
    populated = 1 <= preferred <= count <= 6 and 0 <= current <= count
    empty = count == preferred == current == 0
    if not all(type(n) is int for n in (count, current, preferred)) or not (populated or empty):
        raise ValueError("设备返回的网络状态无效")
    if action == "list":
        names = result.get("names")
        if (not isinstance(names, list) or len(names) != count or
                not all(isinstance(name, str) and 1 <= len(name.encode()) <= 32 for name in names)):
            raise ValueError("设备返回的网络列表无效")
    else:
        saved = result.get("index")
        if (type(saved) is not int or not 1 <= saved <= count + (action == "remove") or
                (index is not None and saved != index) or (action == "prefer" and preferred != index)):
            raise ValueError("设备操作回执不符，请重新查看列表")
    return result


def wifi(directory, port, action, index=None):
    result = wifi_profiles(directory, port, action, index)
    if action == "list":
        for i, name in enumerate(result["names"], 1):
            flags = (" 首选" if i == result["preferred"] else "") + (" 已连接" if i == result["current"] else "")
            print(f"{i}. {name!r}{flags}")
    else:
        verb = {"remove": "已删除", "prefer": "已设为首选"}[action]
        print(f"{verb}：网络 {result['index']}。当前保存 {result['count']} 个网络。")


def pair(directory, port):
    with _serial(port) as device:
        status = _status(device)
        if status["configured"]:
            raise ValueError("手表已初始化，请在手表上管理 Wi-Fi")
        # A watch set up without a computer holds its own key. Replacing it
        # would orphan the saved binding, so the watch refuses while bound.
        if status.get("local") and status["bound"]:
            raise ValueError("手表已绑定账号。要用这台电脑管理，请先在手表上解除绑定，再初始化 USB")
        print(f"仅在确认 {port} 是自己的手表后继续。初始化只写入 USB 管理密钥，不发送 Wi-Fi 名称或密码。")
        exchange(device, dict(type="pair", token=usb_token(directory, create=True)), "paired", 12)


def photo(directory, port, action, path=None):
    import base64
    import zlib
    from . import photo as images
    if action == "set" and not path:
        raise ValueError("请指定要上传的照片文件路径")
    if action != "set" and path:
        raise ValueError("只有 set 接受照片文件")
    prepared = None
    if action == "set":
        prepared, checksum = images.prepare(path)
    with _serial(port) as device:
        status = _status(device)
        if not (status["configured"] or status.get("local")):
            raise ValueError("手表尚未初始化，请先在手表上完成初始化，或通过 USB 初始化")
        if action == "info":
            result = exchange(device, {"type": "photoInfo"}, "photoInfo", 5)
            print(f"照片：{'已设置' if result.get('present') else '未设置'}，"
                  f"{result.get('width')}×{result.get('height')}，{result.get('bytes')} 字节")
            return
        if action == "clear":
            exchange(device, {"type": "photoClear"}, "photoCleared", 30)
            print("已清除手表上的唤醒照片。")
            return
        data, checksum = prepared, zlib.crc32(prepared) & 0xffffffff
        exchange(device, {"type": "photoBegin", "length": len(data), "crc32": checksum},
                 "photoReady", 10)
        for offset in range(0, len(data), images.CHUNK_BYTES):
            piece = data[offset:offset + images.CHUNK_BYTES]
            result = exchange(device, {
                "type": "photoChunk", "offset": offset,
                "data": base64.b64encode(piece).decode("ascii"),
            }, "photoChunk", 8)
            if result.get("received") != offset + len(piece):
                exchange(device, {"type": "photoAbort"}, "photoAborted", 3)
                raise ValueError("手表照片接收偏移不一致，已取消上传")
        result = exchange(device, {"type": "photoCommit"}, "photoSaved", 12)
        if result.get("crc32") != checksum:
            raise ValueError("手表照片校验值不一致，请重试")
        print("唤醒照片已上传，息屏后再次亮屏会先显示 2 秒。")


def usb(directory, port, action):
    if action == "pair":
        pair(directory, port)
        print("已完成 USB 初始化。请在手表上配置 Wi-Fi，云端绑定请在 Zenava Harness 中完成。")
        return
    with _serial(port) as device:
        status = _status(device)
        if action == "status":
            print(status)
            return
        if action == "diagnostics":
            print(json.dumps({"events": _diagnostics(device)}))
            return
        if action == "flash-diagnostics":
            if not status.get("extendedStorage"):
                raise ValueError("此设备未启用 32 MiB 扩展存储")
            print(json.dumps(_flash_diagnostics(device)))
            return
        if action != "unpair":
            raise ValueError("未知 USB 操作")
        if status["bound"]:
            raise ValueError("手表仍有云端绑定，请先在 Zenava Harness 解除绑定")
        if not status["configured"]:
            print("手表尚未初始化，无需清除。")
            return
        result = _wifi_request(directory, device, {"action": "unpair"})
        print("已清除手表本地 USB 配对和 Wi-Fi，电脑上的管理密钥已保留。")
        if result.get("photosCleared") is True:
            print("手表已确认清除唤醒照片和自定义时钟。")
        else:
            print("固件未确认清除照片，移交设备前请核对。")
