#pragma once

#include <stdint.h>
#include <string.h>

namespace connection {
constexpr uint32_t wifiInterval = 12000;

// -1 means disconnected; 0 means associated but RSSI isn't available yet.
inline int wifiBars(bool connected, int rssi) {
    if (!connected) return -1;
    if (rssi >= 0 || rssi < -127) return 0;
    return rssi >= -60 ? 3 : rssi >= -75 ? 2 : 1;
}

inline const char* cloudStatus(bool configured, bool wifi, bool bound, bool restricted,
                               bool syncing, bool retrying) {
    if (!configured) return "USB 配置 Wi-Fi";
    if (!wifi) return "Wi-Fi 未连接";
    if (restricted) return "工作台访问受限";
    if (!bound) return "云端待配对";
    if (syncing) return "云端同步中";
    return retrying ? "云端重连中" : "云端连接中";
}

inline unsigned remaining(uint32_t now, uint32_t last, uint32_t interval) {
    const uint32_t elapsed = now - last;
    return elapsed >= interval ? 0 : (interval - elapsed + 999) / 1000;
}

struct Status {
    const char* title;
    const char* detail;
    unsigned retrySeconds;
};

// Snapshot of the network task, not a second retry timer running in the UI.
inline Status describe(bool configured, bool reconnecting, bool wifi, bool online,
                       bool bound, const char* phase, int reason, unsigned seconds,
                       bool restricted = false) {
    if (!configured) return {"未初始化", "请先完成 USB 初始化", 0};
    if (reconnecting) return {"正在重连", "正在重新建立连接", 0};
    if (online) return {"Zenava 在线", "Wi-Fi 已连接", 0};
    if (!wifi) {
        if (!reason || !seconds) return {"Wi-Fi 连接中", "正在连接已保存的热点", 0};
        const char* title = reason == 201 ? "未找到热点" :
                            reason == 202 ? "认证失败" :
                            reason == 204 ? "连接超时" : "Wi-Fi 已断开";
        return {title, "等待自动重试", seconds};
    }
    if (!strcmp(phase, "clock")) return {"正在校时", "Wi-Fi 已连接", 0};
    if (restricted) return {"工作台访问受限", "请更换可访问工作台的网络", 0};
    if (!bound) return {"未绑定", "Wi-Fi 已连接", 0};
    if (!strcmp(phase, "version")) return {"协议不兼容", "请更新固件", 0};
    if (!strcmp(phase, "retry") && seconds)
        return {"链路已断开", "Wi-Fi 已连接", seconds};
    // An update check holds the only socket, so the link is down on purpose.
    if (!strcmp(phase, "ota")) return {"检查更新中", "链路已暂停，检查完成后自动恢复", 0};
    if (!strcmp(phase, "hello") || !strcmp(phase, "sync")) return {"同步中", "Wi-Fi 已连接", 0};
    return {"Zenava 连接中", "Wi-Fi 已连接", 0};
}
}  // namespace connection
