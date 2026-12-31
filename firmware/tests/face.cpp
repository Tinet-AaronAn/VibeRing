// Desktop M5GFX: the same rendering code, font files and RGB565 buffer as the watch.
#include "dial.h"
#include "photo_render.h"
#include "settings.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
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
  const daily::Report sample{24, 186, 18, 7, 12840000};
  char clipped[40];
  face.slotName(clipped, "任务详情与语音", 72);
  assert(std::string(clipped) == "任务详情");
  face.slotName(clipped, "VibeRing", 72);
  assert(std::string(clipped) == "VibeRing");
  face.slotName(clipped, nullptr, 72);
  assert(!*clipped);
  auto batteryInk = [&](int level, bool charging) {
    frame.fillScreen(0);
    face.footer(3, {level, charging}, 0, 2);
    return frame.readPixel(face.x+61-32+10, face.y+158-6);
  };
  assert(batteryInk(-1, false) == muted && batteryInk(101, false) == muted);
  assert(batteryInk(0, false) == red && batteryInk(20, false) == red);
  assert(batteryInk(21, false) == white && batteryInk(100, false) == white);
  assert(batteryInk(15, true) == green);
  for (int signal = -1; signal <= 3; ++signal) {
    frame.fillScreen(0);
    face.footer(signal, {82, false}, 0, 2);
    const int sx = face.x-61-26, sy = face.y+158+6;
    assert(frame.readPixel(sx, sy) == (signal >= 0 ? cyan : muted));
    for (int i = 1; i <= 3; ++i)
      assert((frame.readPixel(sx, sy-2-i*4) == cyan) == (signal >= i));
  }
  if (argc == 2 && (std::string(argv[1]) == "test" || std::string(argv[1]) == "questions")) {
    const bool preview = std::string(argv[1]) == "questions";
    questions::Items items(2);
    items[0].prompt = "选择处理方式？";
    items[0].options = {{"仅允许本次"},
                        {"本会话内允许并记住这次选择的范围用于后续导出", "仅对当前会话生效"},
                        {"拒绝"}};
    auto& q = items[1];
    q.multi = true;
    q.prompt = "需要导出哪些字段？";
    for (const char* name : {"日期", "负责人", "金额", "客户名称", "联系方式", "来源", "备注"}) {
      q.options.emplace_back();
      q.options.back().label = name;
    }
    questions::Form form;
    form.open(items, approvalAdvance, "session:1:demo");
    auto renderAndCheck = [&](const char* name, auto draw) {
      frame.fillScreen(0);
      draw();
      for (int dx = -233; dx < 233; ++dx)
        for (int dy = -233; dy < 233; ++dy)
          if (dx*dx+dy*dy >= 192*192 && frame.readPixel(face.x+dx, face.y+dy)) {
            fprintf(stderr, "%s exceeds dial at (%d, %d)\n", name, dx, dy);
            assert(false);
          }
      if (!preview) return;
      for (int i = 0; i < 5; ++i)
        face.track(i, i == 1 ? orange : blue, i == 1, 1, i == 1 ? 230 : 80);
      std::vector<uint8_t> bytes(466*466*3);
      frame.readRectRGB(0, 0, 466, 466, bytes.data());
      std::ofstream out(std::string(".build/questions-") + name + ".rgb", std::ios::binary);
      out.write(reinterpret_cast<char*>(bytes.data()), bytes.size());
      assert(out.good());
    };
    renderAndCheck("read", [&] { face.questionPage(0, items, form, false, true, 0, 0.f); });
    // Complete the short prompt explicitly, then select the long second option.
    form.tick(items, 0, false, false, 0, 0, true);
    assert(form.page == questions::Page::Prompt);
    form.input(items, settings::Event::ClickB, 0, 0, 0);
    assert(form.page == questions::Page::Choices);
    form.input(items, settings::Event::ClickA, 0, 0, 0);
    assert(form.focus == 1 && form.answers[0].mask == 2);
    form.wheel.select(1, false);
    renderAndCheck("single", [&] { face.questionPage(0, items, form, false, true, 2600, 0.f); });
    form.edit(items, 1);
    form.choices(items);
    form.choose(items, 0);
    form.choose(items, 2);
    form.focus = 2;
    form.wheel.select(2, false);
    renderAndCheck("multi", [&] { face.questionPage(1, items, form, false, true, 0, 0.f); });
    // Voice self-fill is only offered on a question without options.
    questions::Items noteItems(1);
    noteItems[0].prompt = "补充说明";
    questions::Form noteForm;
    noteForm.open(noteItems, approvalAdvance, "note");
    noteForm.tick(noteItems, 0, false, false, 0, 0, true);
    assert(noteForm.page == questions::Page::Prompt);
    noteForm.input(noteItems, settings::Event::ClickB, 0, 0, 0);
    assert(noteForm.page == questions::Page::Choices &&
           noteForm.voiceRow(noteItems[0]) == 0 && noteForm.rowCount(noteItems, noteItems[0]) == 2);
    noteForm.input(noteItems, settings::Event::ClickB, 0, 0, 0);
    assert(noteForm.page == questions::Page::Voice);
    renderAndCheck("voice", [&] { face.questionPage(0, noteItems, noteForm, false, true, 0, 0.f); });
    noteForm.transcribed(noteItems, "日期按北京时间显示", 0);
    renderAndCheck("draft", [&] { face.questionPage(0, noteItems, noteForm, false, true, 0, 0.f); });
    // Both questions already hold valid answers. The last question's final
    // wheel row is Submit and the 0.8 s hold unlocks directly (no review page).
    form.edit(items, 1);
    form.choices(items);
    form.focus = 2;
    form.wheel.select(form.focus, false);
    assert(form.canSubmit(items));
    renderAndCheck("submit", [&] { face.questionPage(1, items, form, false, true, 0, 0.45f); });
    approval::Review review;
    review.open("bash", "检查当前目录", "{\"command\":\"ls -l  " + std::string(195, 'a') + "\"}",
                approvalAdvance, 0);
    const std::string actions[] = {"仅允许本次", "拒绝"};
    renderAndCheck("approval-read", [&] { face.approvalPage(9, review, actions, -1, 0, 0.f); });
    review.text.scroll.step(100000);
    review.skipReading();
    renderAndCheck("approval-choose", [&] { face.approvalPage(9, review, actions, 1, 0, 0.45f); });
    items.resize(1);
    items[0].options.erase(items[0].options.begin()+1);
    form.open(items, approvalAdvance, "binary");
    form.choices(items);
    form.pickCard(items, 0);
    renderAndCheck("binary", [&] { face.questionPage(0, items, form, false, true, 0, 0.f); });
    if (preview) return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "test") {
    // Wake photos arrive as little-endian RGB565; pushing them through the
    // uint16_t* overload byte-swaps the channels. Verify the photo helper keeps
    // pure red, green, blue and white intact on a 16-bit surface.
    for (uint16_t expected : {uint16_t{0xf800}, uint16_t{0x07e0}, uint16_t{0x001f}, uint16_t{0xffff}}) {
      uint16_t pixel = expected;
      frame.fillScreen(0);
      photo::pushImage(frame, 0, 0, 1, 1, &pixel);
      assert(frame.readPixel(0, 0) == expected);
    }
    // A full-size splash must keep the 466-pixel source row stride. The dial
    // center drifts by a pixel during idle shifts; that must never resize it.
    {
      std::vector<uint16_t> image(photo::width * photo::height);
      for (int y = 0; y < photo::height; ++y)
        for (int x = 0; x < photo::width; ++x)
          image[y * photo::width + x] = uint16_t(((x & 31) << 11) | ((y & 63) << 5) | ((x + y) & 31));
      frame.fillScreen(0);
      photo::drawSplash(frame, image.data());
      for (auto [x, y] : {std::pair{0, 0}, std::pair{1, 0}, std::pair{232, 100}, std::pair{465, 200},
                          std::pair{0, 465}, std::pair{233, 233}, std::pair{465, 465}})
        assert(frame.readPixel(x, y) == image[y * photo::width + x]);
    }
    auto pixel = [&](int dx, int dy) { return frame.readPixel(face.x+dx, face.y+dy); };
    // Both boards must render the last partial page and the retained reader.
    for (const char* status : {"离线 · 只读", "待同步 · 只读"}) {
      const Slot slots[5] = {{"任务详情", status, muted, "待同步"},
                             {"更新", status, muted, "离线"},
                             {nullptr, "", vacant, ""}, {nullptr, "", vacant, ""},
                             {nullptr, "", vacant, ""}};
      frame.fillScreen(0);
      face.overview(slots, 1, "更新", status, -1, 0, muted, {70, false}, 6, 7);
      auto ink = [&](int y) {
        for (int dy = y-8; dy <= y+8; ++dy)
          for (int dx = -60; dx <= 60; ++dx) if (pixel(dx, dy)) return true;
        return false;
      };
      assert(ink(48));
      frame.fillScreen(0);
      face.history("32 更新", status, muted, {"更新", "最新回复", "已完成"}, 0,
                   "右滑返回", "暂无回复");
      assert(ink(-118));
    }
    // The incremental scroll redraw must match a new frame at the same
    // sub-line offset. Include the top/bottom overdrag and partial glyphs.
    {
      const ReplyLines rows{"任务详情", "第一行", "第二行", "第三行", "第四行",
                            "第五行", "第六行", "第七行", "第八行", "已完成"};
      auto full = [&](int offset) {
        frame.fillScreen(0);
        face.history("01 阅读", "已完成", green, rows, offset, "右滑返回", "");
      };
      full(0);
      std::vector<uint8_t> screen(466*466*3), expected(screen.size());
      for (int offset : {-18, 13, 29, 55, 91, 90, 0}) {
        frame.readRectRGB(0, 0, 466, 466, screen.data());
        face.historyBody(rows, offset, green);
        frame.readRectRGB(0, 0, 466, 466, expected.data());
        assert(screen != expected);
        full(offset);
        frame.readRectRGB(0, 0, 466, 466, screen.data());
        assert(screen == expected);
      }
      for (int dx = -233; dx < 233; ++dx)
        for (int dy = -233; dy < 233; ++dy)
          if (dx*dx+dy*dy >= 196*196) assert(!pixel(dx,dy));
      // Even a single line moves visibly without disappearing above the clip.
      for (int count : {1, 6}) {
        const ReplyLines shortText(count, "完成");
        face.historyBody(shortText, 0, green);
        frame.readRectRGB(0, 0, 466, 466, screen.data());
        for (int delta : {-TaskReader::shortPull, TaskReader::shortPull, 0}) {
          face.historyBody(shortText, delta, green);
          frame.readRectRGB(0, 0, 466, 466, expected.data());
          assert((screen == expected) == (delta == 0));
          for (int dy = -97; dy < 113; ++dy)
            for (int dx = -146; dx < 146; ++dx) {
              const int src = dy + delta;
              const int i = 3*((face.y+src)*466+face.x+dx);
              const int j = 3*((face.y+dy)*466+face.x+dx);
              if (src < -97 || src >= 113) assert(pixel(dx,dy) == panel);
              else assert(std::equal(screen.begin()+i, screen.begin()+i+3, expected.begin()+j));
            }
        }
      }
    }
    // Successive updates must fully overwrite the wave window, with no
    // blank seams between strips or writes into the surrounding dial.
    frame.fillScreen(red);
    for (uint32_t now = 0; now < 7200; now += 450) {
      face.wave(blue, now);
      for (int dx = -101; dx <= 101; ++dx) {
        bool lit = false;
        for (int dy = -115; dy <= -25; ++dy) {
          const auto ink = pixel(dx, dy);
          if (abs(dx) > 100 || abs(dy+70) > 44) assert(ink == red);
          else {
            assert(ink != red);
            lit |= ink != 0;
          }
        }
        if (abs(dx) <= 96) assert(lit);
      }
      assert(pixel(-96, -70) && pixel(96, -70));
    }
    frame.fillScreen(0);
    face.settingsHub(settings::Yesterday, "VibeRing v2.0.4");
    for (int sign : {-1, 1}) {
      assert(pixel(sign*hubRadius, 0) == cyan && !pixel(sign*(hubRadius+1), 0));
      assert(pixel(0, sign*hubRadius) == cyan && !pixel(0, sign*(hubRadius+1)));
    }
    const char* names[] = {"安装更新", "闲置降亮", "最长时长", "链路", "唤醒照片", "关机"};
    const char* values[] = {"长按 PWR 安装", "30 秒", "5 分钟", "工作台访问受限", "开", "长按 PWR"};
    for (int offset : {-22, 0, 37, 81, 124, 243, 264}) {
      frame.fillScreen(0);
      face.beginMenuRows(6, offset);
      for (int i = 0; i < 6; ++i) {
        const auto b = menuRow(i, offset);
        if (menuVisibleRow(b)) face.menuSetting(b, i == 0, names[i], values[i]);
        if (b.y-14 < menuTop || b.y+14 >= menuBottom) continue;
        bool titleInk = false, valueInk = false;
        for (int dy = -14; dy <= 14; ++dy) {
          for (int dx = 5; dx < b.w/2-6; ++dx) {
            titleInk |= pixel(-dx, b.y+dy) == white;
            valueInk |= pixel(dx, b.y+dy) == cyan;
          }
        }
        assert(titleInk && valueInk);
      }
      face.endMenuRows();
      for (int y = -232; y < 233; ++y) {
        if (y < menuTop || y >= menuBottom) assert(!pixel(0, y));
        else if (menuHit(6, offset, 0, y) >= 0 && menuHit(6, offset, 0, y+1) >= 0)
          assert(pixel(0, y));
      }
      assert(pixel(159, 0));
    }
    for (int focus = 0; focus < 3; ++focus) {
      frame.fillScreen(0);
      face.connectionPage({"已连接", "Wi-Fi 已连接", 0}, focus, true, true, false, "", "已绑定");
      assert(pixel(0, menuRow(focus).y-35) == cyan);
      assert(pixel(0, menuRow(focus).y+34) == cyan);
    }
    approval::Review review;
    review.open("bash", "检查当前目录", "{\"command\":\"ls -l  " + std::string(195, 'a') + "\"}",
                approvalAdvance, 0);
    assert(review.text.scrollable() && !review.choosing);
    const std::string actions[] = {"仅允许本次", "拒绝"};
    for (const auto& row : review.text.lines)
      assert(frame.textWidth(row.c_str(), &lgfx::fonts::efontCN_24) <= approval::width);
    auto dialOnly = [&]() {
      for (int dx = -233; dx < 233; ++dx)
        for (int dy = -233; dy < 233; ++dy)
          if (dx*dx + dy*dy >= 192*192) assert(!pixel(dx, dy));
    };
    frame.fillScreen(0);
    face.approvalPage(9, review, actions, -1, 0, 0.f);
    dialOnly();
    {
      // Approval reading must be pixel-identical to the task result reader.
      std::vector<uint16_t> got(466*466), reference(466*466);
      for (int yy = 0; yy < 466; ++yy)
        for (int xx = 0; xx < 466; ++xx) got[yy*466+xx] = frame.readPixel(xx, yy);
      frame.fillScreen(0);
      face.history("10 工具审批", "待审批", orange, review.text.lines, review.text.pixel(),
                   "上下滑动 · 右滑返回", "审批内容无法完整显示");
#ifdef VIBERING_WS175C
      face.text("PWR 滚动 · 右滑返回", 0, 169, muted, 148, 17);
#else
      face.text("B 滚动 · 右滑返回", 0, 169, muted, 148, 17);
#endif
      for (int yy = 0; yy < 466; ++yy)
        for (int xx = 0; xx < 466; ++xx) reference[yy*466+xx] = frame.readPixel(xx, yy);
      assert(got == reference);
    }
    review.text.scroll.step(80);
    frame.fillScreen(0);
    face.approvalPage(9, review, actions, -1, 0, 0.f);
    dialOnly();
    review.text.scroll.step(100000);
    review.skipReading();
    assert(review.choosing);
    for (int pick = 0; pick < 2; ++pick) {
      frame.fillScreen(0);
      face.approvalPage(9, review, actions, pick, 0, 0.5f);
      dialOnly();
      for (int i = 0; i < 2; ++i) {
        const Box b = approvalCards[i];
        const uint16_t tint = i == 0 ? red : green;
        assert(pixel(b.x, b.y + 8) == (i == pick ? tint : panel));
      }
      const Box chosen = approvalCards[pick];
      assert(pixel(chosen.x - chosen.w/2 + 20, chosen.y + chosen.h/2 - 11) != panel);
    }
    frame.fillScreen(0);
    face.dailyPage("2026-12-18", &sample, nullptr);
    face.dailyRing(&sample, 0, true);
    const auto unlit = pixel(0, -218);
    face.dailyRing(&sample, 1000, false);
    assert(pixel(0, -218) != unlit && pixel(218, 0) != unlit);
    assert(pixel(0, 218) != unlit && pixel(-218, 0) == unlit);
    for (int dx = -233; dx < 233; ++dx)
      for (int dy = -233; dy < 233; ++dy)
        if (dx*dx + dy*dy > 230*230 && pixel(dx, dy)) {
          fprintf(stderr, "Daily pixel beyond dial: (%d,%d) = 0x%04x\n", dx, dy, pixel(dx, dy));
          return 1;
        }
    frame.fillScreen(0);
    face.track(0, blue, 1, 0, 255);
    assert(!pixel(0, -215));
    face.track(0, blue, 1, 1, 255);
    assert(pixel(0, -215) == blue);
    // Both boundaries have fractional coverage; the index band stays untouched.
    for (int r : {202, 228}) assert(pixel(0, -r) && pixel(0, -r) != blue);
    assert(!pixel(0, -201) && !pixel(0, -229));
    assert(pixel(-114, -182) == blue && pixel(114, -182) == blue);
    assert(!pixel(126, -174));  // gap before the next task
    face.track(0, blue, 1, 1, 255, {.5f, 240});
    assert(pixel(0, -215) != blue && pixel(-40, -211) != blue);
    assert(pixel(40, -211) == blue && !pixel(126, -174));
    assert(!taskGlint(0, vacant, 500).strength);
    for (auto color : {green, muted}) {
      const auto glint = taskGlint(0, color, 500);
      assert(glint.strength >= 240 && taskGlint(0, color, 700).position > glint.position);
      // A bright tip and a darker leading edge must survive RGB565 quantization
      // on both narrow and selected tracks.
      for (int selected : {0, 1}) {
        face.track(0, color, selected, 1, selected ? 255 : 210, {.5f, glint.strength});
        const auto redChannel = [&](int x, int y) { return pixel(x,y) >> 11; };
        assert(redChannel(0,-215) >= 29);
        assert(redChannel(22,-214) < redChannel(60,-206));
      }
    }
    for (int slot = 0; slot < 5; ++slot) {
      frame.fillScreen(0);
      face.track(slot, green, .6f, 1, 255);
      for (int step = 0; step <= 64; ++step) {
        float angle = (slot*72-122+step)*.01745329252f;
        assert(pixel(lroundf(215*cosf(angle)), lroundf(215*sinf(angle))) == green);
      }
    }
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "swim") {
    const Slot tasks[] = {{"接口联调", "进行中", blue, "进行中"}, {"订单表", "等你", orange, "等你"},
                          {"回归", "已完成", green, "已完成"}, {"导出", "出错", red, "出错"},
                          {"文档", "空闲", muted, "空闲"}};
    std::vector<uint8_t> bytes(466*466*3);
    for (uint32_t now = 0; now < 7200; now += 40) {
      frame.fillScreen(0);
      face.overview(tasks, 0, tasks[0].name, tasks[0].status, 3, 1, blue, {82, false});
      face.wave(blue, now);
      for (int i = 0; i < 5; ++i) {
        const auto color = tasks[i].color;
        int level = i ? 210 : 255;
        if (color == orange) level = 207 + int(30.f*cosf((now%1800)*6.2831853f/1800));
        face.track(i, color, !i, 1, level, taskGlint(i, color, now));
      }
      frame.readRectRGB(0, 0, 466, 466, bytes.data());
      if (fwrite(bytes.data(), 1, bytes.size(), stdout) != bytes.size()) return 1;
    }
    return 0;
  }
  auto save = [&](const std::string& name) {
    std::vector<uint8_t> bytes(466*466*3);
    frame.readRectRGB(0, 0, 466, 466, bytes.data());
    std::ofstream out(".build/" + name + ".rgb", std::ios::binary);
    out.write(reinterpret_cast<char*>(bytes.data()), bytes.size());
    assert(out.good());
  };
  if (argc == 2 && std::string(argv[1]) == "daily") {
    frame.fillScreen(0);
    face.settingsHub(settings::Connection, "VibeRing v2.0.4");
    save("daily-settings");
    frame.fillScreen(0);
    face.dailyPage("2026-12-18", &sample, nullptr);
    face.dailyRing(&sample, 1050, true);
    save("daily-report");
    frame.fillScreen(0);
    face.dailyPage("2026-12-18", nullptr, "工作台暂未提供统计");
    face.dailyRing(nullptr, 0, false);
    save("daily-unavailable");
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "connection") {
    for (int i = 0; i < 3; ++i) {
      frame.fillScreen(0);
      const connection::Status status{i ? "已连接" : "未找到热点", "Wi-Fi 已连接", i ? 0u : 8u};
      face.menuRing(0);
      face.connectionPage(status, i ? 0 : 1, true, i == 2, i == 2,
                          i == 1 ? "3BC4-DA99" : "", i == 2 ? "已绑定" : "未绑定");
      save("connection-" + std::to_string(i));
    }
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "activity") {
    Slot tasks[] = {{"语音回复", "进行中", blue}, {"自动熄屏", "已结束", green},
                    {"工具审批", "等你", orange}, {"任务简称", "已结束", green},
                    {"VibeRing", "进行中", blue, "读取"}};
    const std::string reply = "已修复语音授权时的闪退问题。现在可以在工作台重新申请语音识别权限。授权后，进入任务详情，按住蓝色 B 键说话，松开即可查看转写结果。";
    auto lines = wrapReply(reply.c_str());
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
    // A single-line reply is inset by half a line. Compare the first glyphs
    // after compensating for that inset, before and after a B press.
    lines.insert(lines.begin(), {"任务详情", "最新回复"});
    assert(lines.size() > TaskReader::rows);
    auto topRow = [&](const ReplyLines& content, int offset) {
      frame.fillScreen(0);
      face.history("01", "进行中", blue, content, offset, "", "");
      std::vector<uint8_t> row(288*26*3);
      const int inset = content.size() < TaskReader::rows ? TaskReader::shortPull : 0;
      frame.readRectRGB(face.x-146, face.y+TaskReader::top+inset+2, 288, 26, row.data());
      return row;
    };
    const auto first = topRow(lines, 0);
    TaskReader reader;
    reader.layout(lines.size());
    reader.step();
    const auto second = topRow(lines, reader.pixel());
    assert(first != second);
    assert(first == topRow({lines[0]}, 0));
    assert(second == topRow({lines[1]}, 0));
    for (int detail = 0; detail <= 1; ++detail) {
      frame.fillScreen(0);
      if (!detail) {
        face.overview(tasks, 0, tasks[0].name, tasks[0].status, 3, 1, blue, {82, false});
        face.wave(blue, 1200);
      } else {
        face.history("01 语音回复", "VibeRing · 进行中", blue, lines, 0,
                     "最新回复 · B 滚动 · 按住 B 说话", "等待会话回复");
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
      face.overview(slots, 0, slots[0].name, slots[0].status, 3,
                    mode ? 0 : 2, blue, reading, mode == 4 ? 1 : 0, mode == 1 ? 1 : 2);
      if (mode) face.text("终端请求", 0, 89, muted, 116, 17);
      face.wave(blue, 1200);
    } else if (mode == 2) {
      face.detail(0, slots[0], "工具返回", false);
    } else {
      questions::Items items(1);
      items[0].quick = true;
      items[0].prompt = "默认导出什么格式？";
      items[0].options = {{"CSV 文件"}, {"Excel 文件"}};
      questions::Form form;
      form.open(items, approvalAdvance, "export");
      form.choices(items);
      form.choose(items, 0);
      form.focus = 0;
      form.wheel.select(0, false);
      face.questionPage(3, items, form, false, true, 0, 0.f);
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
