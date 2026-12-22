"""USB-only Wi-Fi manager. The watch scans and verifies the network, not the PC."""
import time

from serial.tools import list_ports

from . import pairing


def ports():
    # Don't probe serial devices on discovery. In particular, opening a port
    # can reset other development boards or interrupt an unrelated program.
    devices = [p for p in list_ports.comports() if p.vid is not None or p.device.startswith("COM")]
    devices.sort(key=lambda p: ((p.vid, p.pid) != (0x303A, 0x1001), p.device))
    return [p.device for p in devices]


def saved(home, port):
    try:
        result = pairing.wifi_profiles(home, port, "list")
    except pairing.NotConfigured:
        # Never offer initialization after an authentication, device or transport error.
        return dict(configured=False, names=[], preferred=0, current=0)
    listed = {key: result[key] for key in ("names", "preferred", "current")}
    listed["configured"] = True
    return listed


def pair(home, port):
    pairing.pair(home, port)


def manage(home, port, action, index, expected_name):
    if action not in ("prefer", "remove"):
        raise ValueError("请选择设为首选或删除")
    if not isinstance(expected_name, str) or not expected_name:
        raise ValueError("请重新选择已保存的网络。")
    pairing.wifi_profiles(home, port, action, index, expected_name=expected_name)


_ERRORS = {
    "full": "已保存 6 个网络，请先删除一个不用的网络。",
    "scanError": "手表扫描失败，请稍后重新扫描。",
    "failed": "未能连接，请检查密码、信号和热点是否支持 2.4 GHz WPA2。",
    "saveError": "网络配置写入失败，请重新读取手表上的网络列表。",
}


def _run(home, port, command):
    scan_mode = command["action"] == "scan"
    pending, done = ("scanning", "scanned") if scan_mode else ("joining", "joined")
    with pairing._serial(port) as device:
        status = pairing._status(device)
        local = status.get("local") is True and not status["configured"]
        if not status["configured"] and not local:
            raise ValueError("请先通过 USB 完成设备配对，或在手表上完成初始化。")
        if status.get("wifiUi") is not True:
            raise ValueError("请先把手表固件升级至 V2.0 或更高版本。")
        deadline = time.monotonic() + (35 if scan_mode else 50)
        result = pairing._wifi_request(home, device, command, local=local)
        job = result.get("job")
        if type(job) is not int or not 0 < job <= 0xffffffff:
            raise ValueError("手表暂时无法开始操作，请稍后再试。")
        while True:
            state = result.get("state")
            if type(result.get("job")) is not int or result["job"] != job or not isinstance(state, str):
                raise ValueError("手表操作已变更，请重新读取网络列表。")
            if state == done:
                return result
            if state != pending:
                raise ValueError(_ERRORS.get(state, "手表未能完成操作，请刷新后重试。"))
            if time.monotonic() >= deadline:
                raise ValueError("等待手表超时，结果未确认，请刷新网络列表。")
            time.sleep(0.45)
            # Only read progress. Never retry the join after a lost response.
            result = pairing._wifi_request(home, device, {"action": "poll", "job": job}, local=local)


def scan(home, port):
    rows = _run(home, port, {"action": "scan"}).get("networks")
    if not isinstance(rows, list) or len(rows) > 12:
        raise ValueError("手表扫描结果无效。")
    networks = []
    for row in rows:
        if not isinstance(row, list) or len(row) != 4:
            raise ValueError("手表扫描结果格式错误。")
        ssid, rssi, secure, supported = row
        if (not isinstance(ssid, str) or not ssid.isprintable() or not 1 <= len(ssid.encode()) <= 32
                or type(rssi) is not int or not -128 <= rssi <= 0
                or type(secure) is not bool or type(supported) is not bool or supported and not secure):
            continue
        networks.append(dict(ssid=ssid, rssi=rssi, secure=secure, supported=supported))
    return networks


def join(home, port, ssid, password=None):
    if not isinstance(ssid, str) or not ssid.isprintable() or not 1 <= len(ssid.encode()) <= 32:
        raise ValueError("请输入 1–32 个 UTF-8 字节的网络名称。")
    request = {"action": "join", "ssid": ssid}
    if password is not None:
        if (not isinstance(password, str) or "\0" in password or "\r" in password or "\n" in password
                or not 8 <= len(password.encode("utf-8")) <= 63):
            raise ValueError("请输入 8–63 个字节的 Wi-Fi 密码。")
        request["password"] = password
    index = _run(home, port, request).get("index")
    if type(index) is not int or not 1 <= index <= 6:
        raise ValueError("手表未确认保存位置，请刷新网络列表。")
    return index
