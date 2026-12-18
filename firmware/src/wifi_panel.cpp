#include "wifi_panel.h"
#include "dial.h"
#include "transport.h"

namespace wifi_panel {
namespace {
using settings::Event;
using namespace dial;
enum class Page { Closed, List, Options, Delete, Password, Joining, Notice };
Page page = Page::Closed;
Keyboard password;
WifiView view{};
bool savedTab = false;
int focus = 0;
char target[33] = {};
uint32_t job = 0, lastPoll = 0;
const char* message = nullptr;
bool good = false;
constexpr Box joiningBack = {0, 98, 152, 52, 24};

bool state(const char* name) {
    return view.state && !strcmp(view.state, name);
}

int count() { return savedTab ? view.saved : view.count; }

uint8_t savedSlot(const char* name) {
    for (int i = 0; i < view.saved; ++i)
        if (!strcmp(view.names[i], name)) return i+1;
    return 0;
}

void showList(bool saved) {
    password.clear();
    page = Page::List;
    message = nullptr;
    savedTab = saved;
    focus = 0;
    transportWifiView(view);
}

void notice(const char* text, bool success = false) {
    password.clear();
    message = text;
    good = success;
    page = Page::Notice;
}

void scan() {
    showList(false);
    if (!state("scanning") && !transportWifiScan()) {
        notice("设备忙，请稍后再试");
        return;
    }
    transportWifiView(view);
}

void connectTo(bool stored) {
    job = transportWifiJoin(target, stored ? nullptr : password.text);
    password.clear();
    if (!job) return notice("无法试连，请检查列表");
    page = Page::Joining;
}

void edit() {
    if (!savedSlot(target) && view.saved >= 6) return notice("已满，请先删除一个网络");
    password.clear();
    page = Page::Password;
}

void choose(int index) {
    if (index < 0 || index >= count()) return;
    focus = index;
    if (!savedTab && !view.nearby[index].supported) return notice("请使用 WPA2 个人网络");
    strcpy(target, savedTab ? view.names[index] : view.nearby[index].ssid);
    if (!*target) return notice("此网络名称无法在表上显示");
    if (!savedSlot(target)) return edit();
    page = Page::Options;
    focus = 0;
}

void manage(bool remove) {
    // USB edits can renumber slots while a confirmation is visible. Never
    // use the old numeric selection to modify a different network.
    transportWifiView(view);
    const uint8_t index = savedSlot(target);
    if (!index) return notice("列表已变更，请重新选择");
    if (!transportWifiManage(remove ? "remove" : "prefer", index))
        return notice("修改失败，请稍后再试");
    savedTab = true;
    notice(remove ? "已删除网络" : "已设为首选", true);
}

void goBack() {
    if (page == Page::List) close();
    else if (page == Page::Delete) {
        page = Page::Options;
        focus = 0;
    } else showList(savedTab);
}

void button(Face& face, Box box, const char* text, bool selected = false,
            uint16_t ink = white, int size = 24) {
    face.box(box, selected ? 0x0947 : panel, selected ? cyan : 0x2948);
    face.text(text, box.x, box.y, ink, box.w-6, size);
}

void networkName(Face& face, const char* name, int y, int width) {
    char label[40];
    face.slotName(label, name, width-14);
    if (strcmp(label, name)) strcat(label, "…");
    face.text(label, 0, y, white, width);
}

void drawList(Face& face) {
    const bool scanning = !savedTab && state("scanning");
    char heading[48];
    snprintf(heading, sizeof(heading), "Wi-Fi  ·  %d / %d", focus/pageSize+1,
             count() ? (count()+pageSize-1)/pageSize : 1);
    face.text(heading, 0, -184, cyan, 210);
    button(face, tabs[0], "附近", !savedTab);
    button(face, tabs[1], "已保存", savedTab);
    button(face, tabs[2], scanning ? "扫描中" : "刷新", false, scanning ? muted : cyan);
    const int first = focus/pageSize*pageSize;
    if (scanning || !count()) {
        face.text(scanning ? "正在扫描 2.4 GHz" : state("scanError") ? "扫描失败"
                  : savedTab ? "还没有保存的网络" : "未发现网络",
                  0, -13, white, 320);
        face.text(scanning ? "可以切换到已保存列表"
                  : savedTab ? "在附近列表里选择，密码会完整显示" : "开启热点后，点刷新重试",
                  0, 27, muted, 320, 17);
    } else for (int i = first; i < count() && i < first+pageSize; ++i) {
        const Box b = rows[i-first];
        const auto& ap = view.nearby[i];
        const char* name = savedTab ? view.names[i] : ap.ssid;
        const uint8_t index = savedSlot(name);
        const bool connected = index && view.current == index;
        face.box(b, i == focus ? 0x0947 : panel, i == focus ? cyan : 0x2948);
        networkName(face, name, b.y-11, 317);
        char info[96];
        const char* tag = connected ? "已连接" : index ? "已保存" : "";
        if (savedTab) {
            snprintf(info, sizeof(info), "%02u  ·  %s%s", unsigned(index), tag,
                     index == view.preferred ? "  ·  首选" : "");
        } else {
            snprintf(info, sizeof(info), "%d dBm  ·  %s%s%s", ap.rssi,
                     ap.supported ? "加密" : ap.secure ? "不支持" : "开放 · 不支持",
                     index ? "  ·  " : "", tag);
        }
        face.text(info, 0, b.y+15, connected ? green : !savedTab && !ap.supported ? orange : muted, 310, 17);
    }
    if (first && !scanning) button(face, prev, "上页", false, cyan, 17);
    if (first+pageSize < count() && !scanning) button(face, next, "下页", false, cyan, 17);
    face.backButton(listBack);
}

void showSecret(Face& face, const char* secret, int y) {
    if (!secret || !*secret) return;
    char line[33] = {};
    const unsigned length = strlen(secret);
    const unsigned first = length > 32 ? 32 : length;
    memcpy(line, secret, first);
    face.text(line, 0, y, white, 340, 17);
    memset(line, 0, sizeof(line));
    if (length > 32) {
        memcpy(line, secret + 32, length - 32);
        face.text(line, 0, y + 22, white, 340, 17);
        memset(line, 0, sizeof(line));
    }
}

void drawKeyboard(Face& face) {
    networkName(face, target, -188, 272);
    char info[56];
    snprintf(info, sizeof(info), "密码 %u/63  ·  %s", password.length,
             password.canJoin() ? "试连成功后保存" : "至少 8 位");
    face.text(info, 0, -162, muted, 260, 17);
    if (password.length) showSecret(face, password.text, -136);
    else face.text("输入 Wi-Fi 密码", 0, -136, muted, 340, 17);
    int idx = 0;
    for (int i = 0; i < 3; ++i) {
        const char* line = password.row(i);
        const int count = strlen(line);
        for (int j = 0; j < count; ++j, ++idx) {
            const char glyph[] = {line[j], 0};
            button(face, keyBox(i,j,count), glyph, idx == password.focus);
        }
    }
    button(face, tools[0], password.symbols ? (password.upper ? "2/2" : "1/2")
                                           : (password.upper ? "大写" : "小写"),
           password.selected(Keyboard::Shift), cyan, 17);
    button(face, tools[1], password.symbols ? "ABC" : "123", password.selected(Keyboard::Layout), cyan);
    button(face, tools[2], "空格", password.selected(Keyboard::Space), white, 17);
    button(face, tools[3], "退格", password.selected(Keyboard::Erase), orange, 17);
    face.backButton(cancel, password.selected(Keyboard::Back));
    button(face, submit, "连接", password.selected(Keyboard::Connect), password.canJoin() ? cyan : muted);
}
}  // namespace

void open() {
    if (!transportConfigured()) return notice("请先完成 USB 初始化");
    scan();
}

void close() {
    password.clear();
    memset(target, 0, sizeof(target));
    view = {};
    page = Page::Closed;
}

bool active() { return page != Page::Closed; }

bool tick(uint32_t now) {
    if (!active()) return false;
    if (page == Page::Password) return false;
    if ((page != Page::Joining && page != Page::List) || now-lastPoll < 250) return false;
    lastPoll = now;
    const auto previous = view.state;
    const auto current = view.current;
    const uint32_t oldJob = view.job;
    const int oldCount = count();
    transportWifiView(view);
    if (page == Page::List) {
        if (focus >= count() || view.job != oldJob) focus = 0;
        return previous != view.state || current != view.current || oldCount != count() || view.job != oldJob;
    }
    if (view.job != job) notice("操作已变更，请检查列表");
    else if (state("joining")) return false;
    else if (state("joined")) {
        savedTab = true;
        notice("已连接并保存", true);
    } else if (state("full")) notice("已满，请先删除一个网络");
    else if (state("saveError")) notice("保存失败，请检查列表");
    else notice("连接失败，请检查密码或信号");
    return true;
}

void input(settings::Event event, int x, int y, uint32_t) {
    const bool tap = event == Event::Tap, a = event == Event::ClickA, b = event == Event::ClickB;
    if (event == Event::LongA) return goBack();
    if (page == Page::Password) {
        if (a) return password.nextKey();
        if (!tap && !b) return;
        const auto result = tap ? password.tap(x,y) : password.commit();
        if (result == Keyboard::Result::Return) return goBack();
        if (result == Keyboard::Result::Join) return connectTo(false);
    } else if (page == Page::List) {
        if (tap && listBack.contains(x,y)) return goBack();
        if (tap && tabs[0].contains(x,y)) return showList(false);
        if (tap && tabs[1].contains(x,y)) return showList(true);
        if (tap && tabs[2].contains(x,y)) return scan();
        if (!savedTab && state("scanning")) return;
        if (!count()) {
            if (b) scan();
            return;
        }
        const int first = focus/pageSize*pageSize;
        if (a) focus = (focus+1)%count();
        if (b) return choose(focus);
        if (tap) for (int i = 0; i < pageSize; ++i)
            if (rows[i].contains(x,y)) return choose(first+i);
        if (event == Event::Newer || event == Event::NextPage || (tap && next.contains(x,y))) {
            if (first+pageSize < count()) focus = first+pageSize;
        } else if (event == Event::Older || event == Event::PrevPage || (tap && prev.contains(x,y))) {
            if (first) focus = first-pageSize;
        }
    } else if (page == Page::Joining) {
        if (a || (tap && joiningBack.contains(x,y))) goBack();
    } else if (tap && back.contains(x,y)) goBack();
    else if (page == Page::Options) {
        if (a) focus = (focus+1)%4;
        for (int i = 0; i < 4; ++i) {
            if (!(tap && actions[i].contains(x,y)) && !(b && focus == i)) continue;
            if (i == 0) return connectTo(true);
            if (i == 1) return edit();
            if (i == 2) return manage(false);
            page = Page::Delete;
            return;
        }
    } else if (page == Page::Delete) {
        if (tap && actions[2].contains(x,y)) manage(true);
        else if (a || b) goBack();
    } else if (a || b) goBack();
}

void draw(dial::Face& face) {
    using namespace dial;
    if (page == Page::List) return drawList(face);
    if (page == Page::Password) return drawKeyboard(face);
    if (page == Page::Options) {
        face.text("已保存的网络", 0, -188, cyan, 230, 17);
        networkName(face, target, -158, 291);
        const char* secret = "";
        for (int i = 0; i < view.saved; ++i)
            if (!strcmp(view.names[i], target)) secret = view.secrets[i];
        showSecret(face, secret, -140);
        const char* labels[] = {"切换到此网络", "修改密码", "设为首选", "删除网络"};
        for (int i = 0; i < 4; ++i)
            button(face, actions[i], labels[i], i == focus, i == 3 ? orange : white);
    } else if (page == Page::Delete) {
        networkName(face, target, -104, 310);
        face.text("删除后需重新输入密码", 0, -42, white, 310);
        button(face, actions[2], "确认删除", false, red);
    } else if (page == Page::Joining) {
        networkName(face, target, -85, 320);
        face.text("正在连接…", 0, -15, cyan, 305);
        face.text("返回后继续试连，成功才保存", 0, 35, muted, 280, 17);
        return face.backButton(joiningBack);
    } else {
        face.text("Wi-Fi", 0, -88, cyan, 190, 38);
        face.text(message, 0, -15, good ? green : orange, 364);
        if (good && state("joined"))
            face.text("请到连接页查看 Zenava 状态", 0, 30, muted, 300, 17);
    }
    face.backButton(back);
}
}  // namespace wifi_panel
