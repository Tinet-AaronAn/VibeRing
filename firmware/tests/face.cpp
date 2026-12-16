// Desktop M5GFX: the same rendering code, font files and RGB565 buffer as the watch.
#include "dial.h"
#include "settings.h"
#include <algorithm>
#include <cassert>
#include <fstream>
#include <vector>

static std::vector<uint8_t> load(const char* path) {
  std::ifstream input(path, std::ios::binary);
  assert(input.good());
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int main(int argc, char** argv) {
  using namespace dial;
  lgfx::LGFX_Sprite frame;
  frame.setColorDepth(16);
  assert(frame.createSprite(466, 466));
  const auto small = load("assets/caption.vlw"), normal = load("assets/body.vlw"),
             heading = load("assets/title.vlw");
  Face face;
  face.init(frame, small.data(), normal.data(), heading.data());
  assert(face.title.loaded && face.body.loaded && face.caption.loaded);
  char clipped[40];
  face.slotName(clipped, "任务详情与语音", 72);
  assert(std::string(clipped) == "任务详情");
  face.slotName(clipped, "VibeRing", 72);
  assert(std::string(clipped) == "VibeRing");
  face.slotName(clipped, nullptr, 72);
  assert(!*clipped);
  auto batteryInk = [&](int level, bool charging) {
    frame.fillScreen(0);
    face.footer("中继", {level, charging}, 0, 2);
    return frame.readPixel(face.x+61-32+10, face.y+158-6);
  };
  assert(batteryInk(-1, false) == muted && batteryInk(101, false) == muted);
  assert(batteryInk(0, false) == red && batteryInk(20, false) == red);
  assert(batteryInk(21, false) == white && batteryInk(100, false) == white);
  assert(batteryInk(15, true) == green);
  auto save = [&](const std::string& name) {
    std::vector<uint8_t> bytes(466*466*3);
    frame.readRectRGB(0, 0, 466, 466, bytes.data());
    std::ofstream out(".build/" + name + ".rgb", std::ios::binary);
    out.write(reinterpret_cast<char*>(bytes.data()), bytes.size());
    assert(out.good());
  };
  if (argc == 2 && std::string(argv[1]) == "connection") {
    for (int i = 0; i < 3; ++i) {
      frame.fillScreen(0);
      const auto status = connection::describe(true, false, i > 0, i == 2, true,
                                              i ? "tls" : "wifi", i ? 0 : 201, i ? 0 : 8);
      face.menuRing(0);
      face.connectionPage(status, 0, i == 2 ? 0 : 3, true, true, i == 2);
      save("connection-" + std::to_string(i));
    }
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "activity") {
    Slot tasks[] = {{"语音回复", "进行中", blue}, {"自动熄屏", "已结束", green},
                    {"授权预选", "等你", orange}, {"任务简称", "已结束", green},
                    {"VibeRing", "进行中", blue, "读取"}};
    const std::string reply = "已修复语音授权时的闪退问题。现在可以在电脑上重新申请语音识别权限。授权后，进入任务详情，按住蓝色 B 键说话，松开即可查看转写结果。";
    const auto lines = wrapReply(reply.c_str());
    assert(lines.size() > 5);
    std::string joined;
    for (auto& line : lines) {
      assert(frame.textWidth(line.c_str(), &lgfx::fonts::efontCN_24) <= 288);
      assert(line.find("，") != 0 && line.find("。") != 0);
      joined += line;
    }
    auto compact = [](std::string s) {
      s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
      return s;
    };
    assert(compact(joined) == compact(reply));
    assert(wrapReply("完成🎤通过").back() == "完成?通过");
    assert(wrapReply("").empty());
    // The top row should match a single-line reply, before and after a B press.
    auto topRow = [&](const ReplyLines& content, int offset) {
      frame.fillScreen(0);
      face.history("01", "进行中", blue, content, offset, "", "");
      std::vector<uint8_t> row(288*26*3);
      frame.readRectRGB(face.x-146, face.y-84, 288, 26, row.data());
      return row;
    };
    const auto first = topRow(lines, 0);
    const auto second = topRow(lines, settings::scroll(0, lines.size(), settings::Event::ClickB));
    assert(first != second);
    assert(first == topRow({lines[0]}, 0));
    assert(second == topRow({lines[1]}, 0));
    for (int detail = 0; detail <= 1; ++detail) {
      frame.fillScreen(0);
      if (!detail) {
        face.overview(tasks, 0, tasks[0].name, tasks[0].status, "中继", 1, blue, {82, false});
        face.wave(blue, 1200);
      } else {
        face.history("01 语音回复", "VibeRing · 进行中", blue, lines, 0,
                     "最新回复 · B 滚动 · 按住 B 说话", "等待电脑回复");
      }
      for (int i = 0; i < 5; ++i)
        face.track(i, tasks[i].color, !i, 1, i ? (detail ? 80 : 210) : 255);
      save(detail ? "activity-detail" : "activity-overview");
    }
    return 0;
  }
  Slot slots[] = {{"VibeRing", "进行中", blue}, {"订单表", "等你", orange},
                  {"回归", "进行中", blue}, {"导出", "等你", orange}, {"文档", "已结束", green}};
  for (int mode = 0; mode < 5; ++mode) {
    frame.fillScreen(0);
    if (mode == 0 || mode == 1 || mode == 4) {
      const Battery reading = mode == 0 ? Battery{82, false}
                            : mode == 1 ? Battery{100, true} : Battery{18, false};
      face.overview(slots, 0, slots[0].name, slots[0].status, mode == 1 ? "局域网" : "中继",
                    mode ? 0 : 2, blue, reading, mode == 4 ? 1 : 0, mode == 1 ? 1 : 2);
      if (mode) face.text("终端请求", 0, 89, muted, 116, 17);
      face.wave(blue, 1200);
    } else if (mode == 2) {
      face.detail(0, false, slots[0], "工具返回", false);
    } else {
      face.text("04  导出", 0, -163, orange, 148);
      face.text("AskQuestion · 单选", 0, -132, muted, 260, 17);
      face.text("默认导出什么格式？", 0, -102, white, 304);
      face.choice(option(2, 0), "CSV 文件", true);
      face.choice(option(2, 1), "Excel 文件", false);
      face.text("按住 B 0.8秒确认", 0, 84, orange, 270, 17);
      face.backButton(back(2));
    }
    for (int i = 0; i < 5; ++i) {
      const bool active = i == (mode == 3 ? 3 : 0);
      face.track(i, slots[i].color, active, 1, active ? 255 : mode < 2 ? 210 : 80);
    }
    save("vibering-" + std::to_string(mode));
    if (mode == 0) for (int i = 1; i < 5; ++i) slots[i].color = vacant;
    if (mode == 2) slots[3].color = orange;
    if (mode == 3) slots[3].color = vacant;
  }
}
