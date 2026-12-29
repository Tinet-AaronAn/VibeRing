#include "wifi_panel.h"
#include "dial.h"
#include "transport.h"
#include "sound.h"

namespace wifi_panel {
namespace {
using settings::Event;
using sound::Cue;
using namespace dial;
enum class Page { Closed, List, Options, Delete, Password, Discard, Joining, Notice };
Page page = Page::Closed;
Keyboard password;
WifiView view{};
bool savedTab = false;
int focus = 0;
settings::ListScroll list;
enum Tab { Network = -1, Nearby, Saved, Refresh };
int tabFocus = Network;
char target[33] = {};
uint32_t job = 0, lastPoll = 0;
const char* message = nullptr;
bool good = false;

bool state(const char* name) {
    return view.state && !strcmp(view.state, name);
}

int count() { return savedTab ? view.saved : view.count; }

bool scanning() { return !savedTab && state("scanning"); }

// Keep the row index for pagination while visiting the tabs. An empty or
// scanning list must not leave the hardware keys pointing at a hidden row.
int selectedTab() {
    if (tabFocus != Network || (count() && !scanning())) return tabFocus;
    return savedTab ? Saved : Nearby;
}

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
    list = {};
    tabFocus = Network;
    transportWifiView(view);
}

void notice(const char* text, bool success = false) {
    if (!success) sound::play(Cue::Blocked);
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

void selectTab(int tab) {
    sound::play(Cue::Page);
    if (tab == Refresh) {
        if (!scanning()) scan();
    } else showList(tab == Saved);
}

void nextItem() {
    const int tab = selectedTab();
    if (tab == Network) {
        if (focus + 1 < count()) ++focus;
        else tabFocus = Nearby;
    } else if (tab < Refresh) {
        tabFocus = tab + 1;
    } else {
        focus = 0;
        tabFocus = Network;
    }
    if (tabFocus == Network) list.reveal(focus);
}

void connectTo(bool stored) {
    job = transportWifiJoin(target, stored ? nullptr : password.text);
    password.clear();
    if (!job) return notice("无法试连，请检查列表");
    sound::play(Cue::Enter);
    page = Page::Joining;
}

void edit() {
    if (!savedSlot(target) && view.saved >= 6) return notice("已满，请先删除一个网络");
    sound::play(Cue::Enter);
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
    sound::play(Cue::Enter);
    page = Page::Options;
    focus = 0;
    list = {};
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
    sound::play(Cue::Lock);
    notice(remove ? "已删除网络" : "已设为首选", true);
}

void goBack() {
    sound::play(Cue::Back);
    if (page == Page::Discard) { page = Page::Password; return; }
    if (page == Page::Password && password.length) {
        page = Page::Discard;
        focus = 0;
        return;
    }
    if (page == Page::Password && savedSlot(target)) {
        password.clear();
        page = Page::Options;
        focus = 1;
        list.reveal(focus);
        return;
    }
    if (page == Page::List) close();
    else if (page == Page::Delete) {
        page = Page::Options;
        focus = 3;  // Stay on Delete, never arm a connection on the next B.
        list.reveal(focus);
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
    const bool busy = scanning();
    const int tab = selectedTab();
    const int first = list.first();
    char heading[48];
    if (busy || !count()) strcpy(heading, "Wi-Fi");
    else snprintf(heading, sizeof(heading), "Wi-Fi  ·  %d-%d / %d", first+1,
                  first+pageSize < count() ? first+pageSize : count(), count());
    face.text(heading, 0, -184, cyan, 210);
    button(face, tabs[Nearby], "附近", tab == Nearby, savedTab ? muted : cyan);
    button(face, tabs[Saved], "已保存", tab == Saved, savedTab ? cyan : muted);
    button(face, tabs[Refresh], busy ? "扫描中" : "刷新", tab == Refresh, busy ? muted : white);
    if (busy || !count()) {
        face.text(busy ? "正在扫描 2.4 GHz" : state("scanError") ? "扫描失败"
                  : savedTab ? "还没有保存的网络" : "未发现网络",
                  0, -13, white, 320);
        face.text(busy ? "可以切换到已保存列表"
                  : savedTab ? "在附近列表里选择，密码会完整显示" : "开启热点后，点刷新重试",
                  0, 27, muted, 320, 17);
        face.text("右滑返回", 0, prev.y, muted, 120, 17);
        return;
    }
    face.beginMenuRows(count(), list.pixel());
    for (int i = 0; i < count(); ++i) {
        const Box b = menuRow(i, list.pixel());
        if (!menuVisibleRow(b)) continue;
        const auto& ap = view.nearby[i];
        const char* name = savedTab ? view.names[i] : ap.ssid;
        const uint8_t index = savedSlot(name);
        const bool connected = index && view.current == index;
        const bool selected = tab == Network && i == focus;
        face.box(b, selected ? 0x0947 : panel, selected ? cyan : 0x2948);
        networkName(face, name, b.y-11, b.w-24);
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
        face.text(info, 0, b.y+15, connected ? green : !savedTab && !ap.supported ? orange : muted, b.w-24, 17);
    }
    face.endMenuRows();
    const bool previousPage = first > 0, nextPage = first+pageSize < count();
    if (previousPage) button(face, prev, "上页", false, cyan, 17);
    if (nextPage) button(face, next, "下页", false, cyan, 17);
    if (!previousPage || !nextPage)
        face.text("右滑返回", previousPage ? next.x : nextPage ? prev.x : 0, prev.y, muted, 120, 17);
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
    if (password.selected(Keyboard::Back))
#ifdef VIBERING_WS175C
        face.text("点按返回", 0, -162, cyan, 260, 17);
#else
        face.text("按 B 返回", 0, -162, cyan, 260, 17);
#endif
    else face.text(info, 0, -162, muted, 260, 17);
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
bool editingPassword() { return (page == Page::Password || page == Page::Discard) && password.length; }
bool confirmingDelete() { return page == Page::Delete && focus == 0; }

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
        if (focus >= count() || view.job != oldJob || oldCount != count()) {
            focus = 0;
            list = {};
        }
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

bool scroll(uint32_t now, settings::Keys& keys, int y, bool animate) {
    if (page == Page::Options) return list.update(now, keys, y, 4, focus, animate);
    if (page != Page::List || scanning() || !count()) return false;
    if (keys.verticalDrag()) tabFocus = Network;
    return list.update(now, keys, y, count(), focus, animate);
}

void input(settings::Event event, int x, int y, uint32_t) {
    const bool tap = event == Event::Tap;
#ifdef VIBERING_WS175C
    // Short PWR only moves. Tap executes, and a hold still confirms deletion.
    const bool a = event == Event::ClickA ||
                   (event == Event::ClickB && page != Page::Delete &&
                    page != Page::Joining && page != Page::Notice);
    const bool b = false;
#else
    const bool a = event == Event::ClickA, b = event == Event::ClickB;
#endif
    if (event == Event::LongA) return goBack();
    if (a) sound::play(Cue::Step);
    if (page == Page::Discard) {
        if (a) focus = 1 - focus;
        else if ((b && !focus) || (tap && keepEditing.contains(x,y))) page = Page::Password;
        else if ((b && focus) || (tap && discardPassword.contains(x,y))) {
            password.clear();
            page = Page::Password;
            goBack();
        }
        return;
    }
    if (page == Page::Password) {
        if (a) return password.nextKey();
        if (!tap && !b) return;
        const auto length = password.length;
        const bool upper = password.upper, symbols = password.symbols;
        const auto result = tap ? password.tap(x,y) : password.commit();
        if (result == Keyboard::Result::Return) return goBack();
        if (result == Keyboard::Result::Join) return connectTo(false);
        if (length != password.length) sound::play(length < password.length ? Cue::Key : Cue::Erase);
        else if (upper != password.upper || symbols != password.symbols) sound::play(Cue::Page);
        else if (b || submit.contains(x,y) || tools[3].contains(x,y)) sound::play(Cue::Blocked);
    } else if (page == Page::List) {
        if (a) return nextItem();
        if (b && selectedTab() != Network) return selectTab(selectedTab());
        if (tap) for (int i = Nearby; i <= Refresh; ++i)
            if (tabs[i].contains(x,y)) return selectTab(i);
        if (scanning() || !count()) return;
        const int first = list.first();
        if (b) return choose(focus);
        const int hit = tap ? menuHit(count(), list.pixel(), x, y) : -1;
        if (hit >= 0) return choose(hit);
        if ((event == Event::NextPage || (tap && next.contains(x,y))) && first+pageSize < count()) {
            focus = first+pageSize;
            list.reveal(focus+pageSize <= count() ? focus+pageSize-1 : count()-1);
        } else if ((event == Event::PrevPage || (tap && prev.contains(x,y))) && first) {
            focus = first > pageSize ? first-pageSize : 0;
            list.reveal(focus);
        } else return;
        tabFocus = Network;
        sound::play(Cue::Page);
    } else if (page == Page::Joining) {
        if (b) goBack();
    } else if (page == Page::Options) {
        if (a) {
            focus = (focus+1)%4;
            return list.reveal(focus);
        }
        const int i = tap ? menuHit(4, list.pixel(), x, y) : b ? focus : -1;
        if (i < 0) return;
        if (i == 0) return connectTo(true);
        if (i == 1) return edit();
        if (i == 2) return manage(false);
        sound::play(Cue::Enter);
        page = Page::Delete;
        focus = 0;
    } else if (page == Page::Delete) {
        // Only a new, uninterrupted B/PWR hold can commit a deletion.
        if (a) focus = 1 - focus;
        else if (event == Event::Confirm && confirmingDelete()) manage(true);
        else if (tap && deletePrompt.contains(x,y)) sound::play(Cue::Blocked);
        else if (b && !confirmingDelete()) goBack();
    } else if (a || b) goBack();
}

void draw(dial::Face& face) {
    using namespace dial;
    if (page == Page::List) return drawList(face);
    if (page == Page::Password) return drawKeyboard(face);
    if (page == Page::Discard) {
        face.text("放弃已输入的密码？", 0, -85, white, 296);
        button(face, keepEditing, "继续输入", !focus);
        button(face, discardPassword, "放弃输入", focus, orange);
        face.text("右滑继续输入", 0, 152, muted, 200, 17);
        return;
    }
    if (page == Page::Options) {
        face.text("已保存的网络", 0, -188, cyan, 230, 17);
        networkName(face, target, -158, 291);
        const char* secret = "";
        for (int i = 0; i < view.saved; ++i)
            if (!strcmp(view.names[i], target)) secret = view.secrets[i];
        showSecret(face, secret, -131);
        const char* labels[] = {"切换到此网络", "修改密码", "设为首选", "删除网络"};
        face.beginMenuRows(4, list.pixel());
        for (int i = 0; i < 4; ++i) {
            const Box b = menuRow(i, list.pixel());
            if (menuVisibleRow(b)) button(face, b, labels[i], i == focus, i == 3 ? orange : white);
        }
        face.endMenuRows();
        face.text("右滑返回", 0, 166, muted, 150, 17);
    } else if (page == Page::Delete) {
        networkName(face, target, -104, 310);
        face.text("删除后需重新输入密码", 0, -42, white, 310);
#ifdef VIBERING_WS175C
        face.text("长按 PWR 确认删除", 0, deletePrompt.y, red, 280);
        face.text("右滑取消", 0, 125, muted, 240, 17);
#else
        face.text("长按 B 确认删除", 0, deletePrompt.y, confirmingDelete() ? red : muted, 280);
        face.text(confirmingDelete() ? "A 切换 · 右滑取消" : "按 B 取消", 0, 125,
                  confirmingDelete() ? muted : cyan, 240, 17);
#endif
    } else if (page == Page::Joining) {
        networkName(face, target, -85, 320);
        face.text("正在连接…", 0, -15, cyan, 305);
        face.text("返回后继续试连，成功才保存", 0, 35, muted, 280, 17);
        face.text("右滑返回", 0, 105, muted, 200, 17);
    } else {
        face.text("Wi-Fi", 0, -88, cyan, 190, 38);
        face.text(message, 0, -15, good ? green : orange, 364);
        if (good && state("joined"))
            face.text("请到连接页查看 Zenava 状态", 0, 30, muted, 300, 17);
        face.text("右滑返回", 0, 105, muted, 200, 17);
    }
}
}  // namespace wifi_panel
