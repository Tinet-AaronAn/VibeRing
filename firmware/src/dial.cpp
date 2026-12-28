#include "dial.h"
#include "settings.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dial {
using motion::blend;
static constexpr float rad = 0.01745329252f;

void Face::init(lgfx::LGFXBase& canvas, const uint8_t* small, const uint8_t* normal,
                const uint8_t* heading) {
  g = &canvas;
  x = g->width()/2;
  y = g->height()/2;
  g->setTextDatum(lgfx::textdatum_t::middle_center);
  g->setTextWrap(false, false);
  caption.init(small);
  body.init(normal);
  title.init(heading);
}

// Only the fixed UI repertoire is in the antialiased subsets. A project name
// can be arbitrary: fall back for the whole line, never substitute a glyph.
static bool covers(const Typeface& face, const char* s) {
  if (!face.loaded) return false;
  auto p = reinterpret_cast<const uint8_t*>(s);
  while (*p) {
    unsigned cp = *p++;
    if (cp >= 128) {
      if (cp < 0xc2 || cp >= 0xf0) return false;
      const bool three = cp >= 0xe0;
      cp &= three ? 15 : 31;
      for (int n = three ? 2 : 1; n; --n) {
        if ((*p & 0xc0) != 0x80) return false;
        cp = (cp << 6) | (*p++ & 63);
      }
    }
    uint16_t index;
    if (!face.font.getUnicodeIndex(cp, &index)) return false;
  }
  return true;
}

void Face::text(const char* s, int dx, int dy, uint16_t color, int width, int size) {
  if (!s || !*s) return;
  const lgfx::IFont* font = nullptr;
  if (size >= 38 && covers(title, s) && g->textWidth(s, &title.font) <= width) font = &title.font;
  if (!font && size >= 24) {
    if (covers(body, s) && g->textWidth(s, &body.font) <= width) font = &body.font;
    else if (g->textWidth(s, &lgfx::fonts::efontCN_24) <= width) font = &lgfx::fonts::efontCN_24;
  }
  if (!font && covers(caption, s) && g->textWidth(s, &caption.font) <= width) font = &caption.font;
  if (!font) font = &lgfx::fonts::efontCN_16;
  g->setTextColor(color);
  g->drawString(s, x+dx, y+dy, font);
}

void Face::box(Box b, uint16_t fill, uint16_t edge) {
  const int left = x + b.x - b.w/2, top = y + b.y - b.h/2;
  g->fillSmoothRoundRect(left, top, b.w, b.h, b.radius, edge);
  g->fillSmoothRoundRect(left+2, top+2, b.w-4, b.h-4, b.radius-2, fill);
}

void Face::menuRing(int selected) {
  for (int i = 0; i < motion::count; ++i) {
    const int half = i == selected ? 12 : 4;
    const uint16_t ink = i == selected ? cyan : 0x1b6e;
    const float start = i*72-122, end = start+64;
    g->fillArc(x, y, 215+half, 215-half, start, end, ink);
    for (float a : {start, end})
      g->fillCircle(x+lroundf(215*cosf(a*rad)), y+lroundf(215*sinf(a*rad)), half, ink);
  }
}

void Face::settingsHub(int selected, const char* version) {
  static_assert(settings::Yesterday == motion::count, "Five sectors plus one shortcut");
  constexpr int dx[] = {0, 130, 105, -105, -130};
  constexpr int dy[] = {-133, -43, 105, 105, -43};
  constexpr const char* labels[] = {"连接", "显示", "提醒", "语音", "系统"};
  menuRing(selected);
  for (int i = 0; i < motion::count; ++i)
    text(labels[i], dx[i], dy[i], i == selected ? cyan : white, 72);
  text("设置", 0, -172, muted, 96, 17);
  const bool focused = selected == settings::Yesterday;
  g->fillCircle(x, y, hubRadius, focused ? cyan : 0x2391);
  g->fillCircle(x, y, hubRadius-2, focused ? 0x0947 : panel);
  for (int i = 0; i < 3; ++i) {
    const int h = 12 + 8*i;
    g->fillRoundRect(x-21+16*i, y-24-h, 10, h, 4, cyan);
  }
  text("昨日统计", 0, 4, white, 146);
  text("点按查看", 0, 40, cyan, 128, 17);
#ifdef VIBERING_WS175C
  text("右滑返回", 0, 135, cyan, 146, 17);
#else
  text("A 切换  B 进入  右滑返回", 0, 139, cyan, 220, 17);
#endif
  text(version, 0, 166, muted, 148, 17);
}

void Face::beginMenuRows(int rows, int offset) {
  if (rows > menuVisible) {
    constexpr int track = 150;
    const int limit = (rows-menuVisible)*menuPitch;
    const int height = track*menuVisible/rows;
    const int pos = std::max(0, std::min(offset, limit));
    g->fillRoundRect(x+157, y-62, 4, track, 2, 0x31e8);
    g->fillRoundRect(x+157, y-62+(track-height)*pos/limit, 4, height, 2, cyan);
  }
  g->setClipRect(x-150, y+menuTop, 300, menuBottom-menuTop);
}

void Face::menuSetting(Box row, bool active, const char* name, const char* value, uint16_t ink) {
  box(row, active ? 0x0947 : panel, active ? cyan : 0x2147);
  const int width = row.w/2-10;
  text(name, -row.w/4+4, row.y, white, width);
  text(value, row.w/4-4, row.y, ink, width, 17);
}

static int completion(const daily::Report& r) {
  return r.active ? int((uint64_t(r.completed)*100 + r.active/2) / r.active) : 0;
}

// One tick per percentage point. Keep the animation outside r=204 so that
// the numbers need painting only once, including on a dimmed display.
void Face::dailyRing(const daily::Report* report, uint32_t elapsed, bool animate) {
  const int total = report ? completion(*report) : 0;
  const int lit = animate ? lroundf(total * motion::ease(elapsed, 820)) : total;
  const float head = animate ? (elapsed % 4200) / 42.f : -1.f;
  for (int i = 0; i < 100; ++i) {
    const float a = (3.6f*i - 90.f)*rad;
    const float u = cosf(a), v = sinf(a);
    const bool major = !(i%5);
    const int inner = major ? 211 : 214;
    uint16_t ink = major ? 0x39ec : 0x1926;
    if (i < lit) {
      ink = i < 50 ? blend(0x9aff, cyan, i*255/50) : blend(cyan, green, (i-50)*255/49);
      if (head >= i && head-i < 9) ink = blend(ink, white, int(240*(1-(head-i)/9)));
    }
    g->drawWideLine(x+lroundf(inner*u), y+lroundf(inner*v),
                    x+lroundf(223*u), y+lroundf(223*v), major ? 5.f : 3.f, ink);
  }
}

void Face::dailyPage(const char* date, const daily::Report* r, const char* message) {
  text("昨日统计", 0, -167, white, 170);
  text(date, 0, -137, muted, 180, 17);
  for (int side : {-1, 1}) {
    for (int i = 0; i < 3; ++i) {
      const int xx = x+side*(65+9*i);
      g->drawWideLine(xx-3, y-162, xx+3, y-172, 3, blend(0, cyan, 240-70*i));
    }
  }
  if (r) {
    char value[32];
    daily::millions(value, r->tokens);
    text(value, 0, -98, cyan, 310, 38);
    text("Token 消耗", 0, -67, muted, 160, 17);
    for (int i = -155; i <= 155; ++i) {
      const int light = 255 - abs(i)*255/155;
      g->drawPixel(x+i, y-44, blend(0, cyan, light));
      g->drawPixel(x+i, y+113, blend(0, green, light));
    }
    g->drawFastVLine(x, y-22, 116, 0x21aa);
    auto metric = [&](int dx, int dy, uint32_t count, const char* label, uint16_t ink) {
      snprintf(value, sizeof(value), "%u", unsigned(count));
      text(value, dx, dy, ink, 152, 38);
      text(label, dx, dy+30, white, 140, 17);
    };
    metric(-88, -15, r->active, "活跃任务", blue);
    metric(88, -15, r->completed, "完成任务", green);
    metric(-88, 57, r->interactions, "交互次数", 0xba7f);
    metric(88, 57, r->interventions, "人工介入", orange);
    snprintf(value, sizeof(value), "任务完成率  %d%%", completion(*r));
    text(r->active ? value : "昨日无活跃任务", 0, 134, r->active ? green : muted, 240, 17);
  } else {
    wave(blue, 1200);
    text(message, 0, 14, white, 342);
  }
#ifdef VIBERING_WS175C
  text("右滑返回", 0, 168, muted, 156, 17);
#else
  text("按 A 或右滑返回", 0, 168, muted, 156, 17);
#endif
}

void Face::connectionPage(connection::Status status, int focus, bool configured, bool bound,
                          bool confirming, const char* code, const char* auth, const char* error,
                          const char* network, int offset) {
  const bool pairing = !bound && code && *code;
  text(bound ? "Zenava · 已绑定" : "Zenava · 未绑定", 0, -169, bound ? green : cyan, 174, 17);
  text(pairing ? code : status.title, 0, -135, pairing ? cyan : white, 236, pairing ? 38 : 24);
  char countdown[80];
  if (network && *network && status.retrySeconds)
    snprintf(countdown, sizeof(countdown), "%s · %u 秒后重试", network, status.retrySeconds);
  else snprintf(countdown, sizeof(countdown), "%u 秒后自动重试", status.retrySeconds);
  const char* hint = !configured ? "请先完成 USB 初始化" :
                     pairing ? "选择添加设备，输入上方短码" :
#ifdef VIBERING_WS175C
                     confirming ? "长按 PWR 解绑，右滑取消" :
#else
                     confirming ? "按住 B 0.8 秒解绑，A 取消" :
#endif
                     status.retrySeconds ? countdown :
                     network && *network ? network :
                     "请在 Wi-Fi 管理中添加网络";
  text(error ? error : hint, 0, -101, error || confirming ? orange : muted, 300, 17);
  const char* actions[] = {confirming ? "确认解绑" : bound ? "解除绑定" :
                            pairing ? "等待工作台授权" : "申请配对码", "立即重连", "Wi-Fi 管理"};
  beginMenuRows(3, offset);
  for (int i = 0; i < 3; ++i) {
    const Box b = menuRow(i, offset);
    const bool enabled = configured && !(i == settings::pairingRow && pairing);
    const auto ink = i == settings::pairingRow && confirming ? red : cyan;
    box(b, focus == i ? 0x0947 : panel, focus == i ? ink : 0x424b);
    const char* sub = i == settings::pairingRow ?
        (pairing ? "工作台设置 → Zenava → 伴随设备" : auth) : nullptr;
    const bool twoLines = sub && *sub && !confirming;
    text(actions[i], b.x, b.y-(twoLines ? 12 : 0), !enabled ? muted : focus == i ? ink : white, b.w-12);
    if (twoLines) text(sub, b.x, b.y+16, muted, b.w-18, 17);
  }
  endMenuRows();
  text(confirming ? "右滑取消" : "右滑返回", 0, 166, muted, 154, 17);
}

void Face::choice(Box b, const char* option, bool picked, const char* description) {
  box(b, picked ? 0x3121 : panel, picked ? orange : 0x2147);
  const int left = x+b.x-b.w/2+26;
  g->fillSmoothCircle(left, y+b.y, 10, picked ? orange : muted);
  g->fillSmoothCircle(left, y+b.y, 8, picked ? 0x3121 : panel);
  if (picked) g->fillSmoothCircle(left, y+b.y, 5, orange);
  const bool more = description && *description;
  text(option, b.x+13, b.y-(more ? 11 : 0), picked ? orange : white, 244);
  if (more) text(description, b.x+13, b.y+14, muted, 244, 17);
}

int approvalAdvance(uint16_t cp) {
  lgfx::FontMetrics metric{};
  return lgfx::fonts::efontCN_16.updateFontMetric(&metric, cp) ? metric.x_advance : 0;
}

// Full-screen continuous reader shared by tool approvals and question text.
// Seven 26 px rows sit inside the 300 x 206 rounded panel; the scrollbar stays
// inside the straight right edge so every pixel clears the r=192 hold ring.
void Face::drawReadPanel(const approval::TextPage& text) {
  box(readPanel, panel, 0x2147);
  constexpr int top = -100, height = approval::readViewport;
  g->setClipRect(x-140, y+top, 280, height);
  g->fillRect(x-140, y+top, 280, height, panel);
  const auto& font = lgfx::fonts::efontCN_16;
  const int pixel = text.pixel();
  const int count = int(text.lines.size());
  for (int i = 0; i < count; ++i) {
    const int dy = top + i*text.pitch - pixel + text.pitch/2;
    if (dy + text.pitch/2 < top || dy - text.pitch/2 > top + height) continue;
    const char* s = text.lines[i].c_str();
    g->setTextColor(i == 0 ? cyan : white);
    g->drawString(s, x + g->textWidth(s, &font)/2, y + dy, &font);
  }
  g->clearClipRect();
  if (!text.scrollable()) return;
  constexpr int area = -84, track = 150;
  const int content = count * text.pitch;
  const int heightBar = std::max(14, track * height / content);
  const int limit = text.scroll.maxPixel();
  const int pos = std::max(0, std::min(limit, pixel));
  const int ty = area + (track - heightBar) * pos / (limit ? limit : 1);
  g->fillRoundRect(x+144, y+area, 4, track, 2, 0x31e8);
  g->fillRoundRect(x+144, y+ty, 4, heightBar, 2, text.atEnd() ? cyan : 0x471f);
}

void Face::approvalPage(int index, const approval::Review& review, const std::string* labels,
                        int pick, uint32_t now, float confirm) {
  char heading[48];
  if (!review.choosing) {
    snprintf(heading, sizeof(heading), "%02d 工具审批 · 阅读", index+1);
    text(heading, 0, -160, orange, 232, 17);
    drawReadPanel(review.text);
    text(review.text.scrollable() ? "上下滑动阅读" : "请阅读审批内容", 0, 128, muted, 252, 17);
#ifdef VIBERING_WS175C
    text("PWR 下滚 · 右滑返回", 0, 158, muted, 208, 17);
#else
    text("B 下滚 · 右滑返回", 0, 158, muted, 208, 17);
#endif
    return;
  }
  snprintf(heading, sizeof(heading), "%02d 工具审批 · 选择", index+1);
  text(heading, 0, -160, orange, 236, 17);
  text("已读 · 请选择决定", 0, -124, muted, 250, 17);
  for (int i = 0; i < 2; ++i) {
    const Box b = approvalCards[i];
    const uint16_t tint = i == 0 ? red : green;
    const bool picked = pick == i;
    box(b, picked ? tint : panel, picked ? tint : blend(0, tint, 120));
    const uint16_t ink = picked ? 0x0000 : tint;
    const int ix = x + b.x, iy = y + b.y - 28;
    if (i == 0) {
      g->drawWideLine(ix-12, iy-12, ix+12, iy+12, 4, ink);
      g->drawWideLine(ix-12, iy+12, ix+12, iy-12, 4, ink);
    } else {
      g->drawWideLine(ix-13, iy, ix-4, iy+10, 4, ink);
      g->drawWideLine(ix-4, iy+10, ix+14, iy-11, 4, ink);
    }
    text(labels[i].c_str(), b.x, b.y+34, picked ? 0x0000 : white, b.w-16, 24);
    if (picked && confirm > 0.f) {
      const int w = b.w - 36;
      const int bx = x + b.x - w/2, by = y + b.y + b.h/2 - 14;
      g->fillRoundRect(bx, by, w, 6, 3, blend(tint, 0, 120));
      const int fill = int(w * confirm);
      if (fill > 4) g->fillRoundRect(bx, by, fill, 6, 3, white);
    }
  }
  text(pick < 0 ? "点选或左右滑动选择" : "已选中，按住确认发送", 0, 130,
       pick < 0 ? muted : cyan, 244, 17);
#ifdef VIBERING_WS175C
  text(pick < 0 ? "右滑返回" : "按住 PWR 0.8 秒确认", 0, 160,
       pick < 0 ? muted : orange, 204, 17);
#else
  text(pick < 0 ? "右滑返回" : "按住 B 0.8 秒确认", 0, 160,
       pick < 0 ? muted : orange, 204, 17);
#endif
}

void Face::indexes() {
  for (int i = 0; i < 90; ++i) {
    const float a = (i*4-90)*rad;
    const float u = cosf(a), v = sinf(a);
    const bool major = i%9 == 0;
    const int r = major ? 185 : 190;
    g->drawWideLine(x+lroundf(r*u), y+lroundf(r*v), x+lroundf(194*u), y+lroundf(194*v),
                    major ? 1.f : .55f, major ? 0x526d : 0x2947);
  }
}

static float smooth(float t) {
  if (t <= 0.f) return 0.f;
  if (t >= 1.f) return 1.f;
  return t*t*(3.f-2.f*t);
}

void Face::track(int index, uint16_t color, float weight, float reveal, int level,
                 motion::Glint glint, uint16_t highlight) {
  if (reveal <= 0.f) return;
  constexpr float radius = 215.f;
  const float half = 4.25f + 8.75f*weight, edge = half + .75f;
  const float start = (index*72-122)*rad, span = 64.f*rad*reveal;
  const float ax = cosf(start), ay = sinf(start);
  const float bx = cosf(start+span), by = sinf(start+span);
  const float head = start + span*glint.position;
  const float hx = cosf(head), hy = sinf(head);
  const bool broad = color == green || color == muted;
  const float core = 1.f / (2.f + (broad ? .54f : .24f)*half);
  const uint16_t tint = blend(0, color, level);

  // Bound the chord by its sagitta and the two rounded caps. Intersect
  // each scanline with the annulus, never rasterize a full-screen mask.
  const float pad = edge + radius*(1.f-cosf(span*.5f));
  const int left = floorf(radius*std::min(ax,bx)-pad), right = ceilf(radius*std::max(ax,bx)+pad);
  const int top = floorf(radius*std::min(ay,by)-pad), bottom = ceilf(radius*std::max(ay,by)+pad);
  const float inner2 = (radius-edge)*(radius-edge), outer2 = (radius+edge)*(radius+edge);
  lgfx::rgb565_t row[230];  // one half-scanline; no per-frame heap allocation
  for (int dy = top; dy <= bottom; ++dy) {
    const int yy = dy*dy;
    if (yy >= outer2) continue;
    const int outer = int(sqrtf(outer2-yy));
    const int inner = yy < inner2 ? int(sqrtf(inner2-yy)) : 0;
    auto paint = [&](int from, int to) {
      int first = -1, last = -1;
      for (int dx = from; dx <= to; ++dx) {
        const float before = ax*dy - ay*dx, after = bx*dy - by*dx;
        float d;
        if (before < 0 || after > 0) {
          const float u = dx-radius*(before < 0 ? ax : bx);
          const float v = dy-radius*(before < 0 ? ay : by);
          const float d2 = u*u + v*v;
          if (d2 >= edge*edge) continue;
          d = sqrtf(d2);
        } else {
          // Second-order radial distance, <0.04 px error in this band.
          const float q = (dx*dx + yy - radius*radius) / (2.f*radius);
          d = fabsf(q - q*q / (2.f*radius));
        }
        if (d >= edge) continue;
        uint16_t ink = tint;
        if (weight > 0.f && d > half-2.5f)
          ink = blend(ink, white, int(44.f*weight*smooth((d-half+2.5f)*.5f)));
        if (glint.strength > 0.f) {
          // Signed tangent distance: a narrow luminous tip and a longer,
          // tapered wash, both clipped by the track's own coverage.
          const float ahead = hx*dy - hy*dx;
          if (broad && ahead > 0.f && ahead < 44.f) {
            // A soft leading shadow separates the silver tip from pale tracks.
            const float shadow = smooth(1.f - fabsf(ahead-22.f)/22.f);
            ink = blend(ink, 0, int(.38f*glint.strength*shadow));
          }
          if (ahead > -86.f && ahead < 20.f) {
            const float wash = smooth(1.f + ahead*(ahead < 0 ? 1.f/86 : -1.f/20));
            const float tip = ahead*(ahead < 0 ? (broad ? 1.f/43 : 1.f/29) : (broad ? 1.f/10 : 1.f/7));
            const float shine = .43f*wash + .57f*smooth(1.f-tip*tip-d*d*core*core);
            ink = blend(ink, highlight, int(glint.strength*shine));
          }
        }
        if (d > half-.75f) ink = blend(0, ink, int(255.f*smooth((edge-d)/1.5f)));
        const int k = dx-from;
        if (first < 0) first = k;
        while (last >= 0 && last+1 < k) row[++last].raw = 0;
        row[k].raw = ink;
        last = k;
      }
      if (first >= 0) g->pushImage(x+from+first, y+dy, last-first+1, 1, row+first);
    };
    paint(std::max(left,-outer), std::min(right,-std::max(1,inner)));
    paint(std::max(left,inner), std::min(right,outer));
  }
}

// A bundle of phase-shifted curves. Its envelope tapers at both ends. It
// occupies a fixed window so motion never needs to redraw names or buttons.
void Face::wave(uint16_t color, uint32_t now) {
  const bool warm = color == orange || color == red;
  const uint16_t left = warm ? 0xfc6f : color == green ? 0x243d : 0xb29f;
  const uint16_t right = warm ? 0xff4c : color == green ? 0x7714 : 0x4fff;
  const uint16_t middle = warm ? 0xfd44 : color == green ? 0x05da : 0x447f;
  const float phase = (now % 7200) * (360*rad/7200);
  // Each 3px segment and its antialiased caps cover just six columns.
  // Blend the 15 strands locally, flushing three finished columns at a
  // time instead of 960 drawWideLine calls with per-pixel sprite readback.
  constexpr int height = 89, center = height/2;
  lgfx::rgb565_t strips[2][height][3];
  auto clear = [&](int index) {
    for (auto& row : strips[index]) for (auto& pixel : row) pixel.raw = 0;
  };
  clear(0);
  const int leftX = x-97, top = y-70-center;
  g->fillRect(leftX-3, top, 3, height, 0);
  g->fillRect(leftX+195, top, 3, height, 0);
  // Rotation identities keep the trigonometry off the inner pixel loop.
  struct Strand { float a, b, c, d; int prev; } strands[15];
  for (int i = 0; i < 15; ++i) {
    const float v = i/14.f, shift = .8f*sinf(phase+v*1.4f);
    const float u = v*3.8f+shift, w = shift-v*2.9f;
    strands[i] = {cosf(u), sinf(u), cosf(w), sinf(w), center};
  }
  for (int j = 0; j <= 64; ++j) {
    const int next = j & 1, current = next ^ 1;
    if (j) clear(next);
    const float t = (j-32)/32.f;
    const float envelope = (1-t*t)*(1-t*t);
    const float a = 27*sinf(t*5.4f), b = 27*cosf(t*5.4f);
    const float c = 13*cosf(t*8.5f), d = 13*sinf(t*8.5f);
    const auto hue = j <= 32 ? blend(left, middle, j*255/32) : blend(middle, right, (j-32)*255/32);
    for (int i = 0; i < 15; ++i) {
      auto& strand = strands[i];
      const float h = (a*strand.a + b*strand.b + c*strand.c - d*strand.d) * envelope;
      const int yy = center+lroundf(h);
      if (j) {
        const auto ink = blend(0, hue, (129+i*9) * (255-int(135*t*t)) / 255);
        const int dy = yy - strand.prev;
        const float inv = 1.f / (9 + dy*dy);
        const float edge = (i == 14 ? 1.2f : .78f) + .5f;
        // Distance to the finite segment, with the same round caps and
        // one-pixel coverage ramp as drawWideLine. |h| <= 40 leaves 4px.
        for (int py = std::min(yy, strand.prev)-1; py <= std::max(yy, strand.prev)+1; ++py) {
          const int v = py-strand.prev;
          for (int u = -1; u <= 4; ++u) {
            const float f = std::max(0.f, std::min(1.f, (3*u + v*dy)*inv));
            const float ex = u-3*f, ey = v-dy*f;
            const float distance2 = ex*ex + ey*ey;
            if (distance2 >= edge*edge) continue;
            const float alpha = edge - sqrtf(distance2);
            auto& pixel = u < 2 ? strips[current][py][u+1] : strips[next][py][u-2];
            pixel.raw = alpha >= 1.f ? ink : blend(pixel.raw, ink, int(alpha*255));
          }
        }
      }
      strand.prev = yy;
    }
    if (j) g->pushImage(leftX+3*(j-1), top, 3, height, &strips[current][0][0]);
  }
  g->pushImage(leftX+192, top, 3, height, &strips[0][0][0]);
}

void Face::footer(int wifiBars, Battery battery, int page, int pages) {
  const int offset = pages > 1 ? 61 : 45;
  const int baseline = 158;
  const int sx = x-offset-26, sy = y+baseline+6;
  const bool wifi = wifiBars >= 0;
  g->fillCircle(sx, sy, 2, wifi ? cyan : muted);
  for (int i = 1; i <= 3; ++i) {
    const int radius = 3 + 4*i;
    g->fillArc(sx, sy, radius, radius-2, -135, -45, i <= wifiBars ? cyan : 0x424b);
  }
  if (!wifi) g->drawWideLine(sx-9, sy-16, sx+7, sy, 2, orange);
  if (pages < 100) text(wifi ? "已连接" : "未连接", 14-offset, baseline, wifi ? cyan : muted, 54, 17);
  if (pages > 1) {
    char mark[24];
    snprintf(mark, sizeof(mark), "%d/%d", page + 1, pages);
    text(mark, pages < 100 ? 0 : -23, baseline, white, pages < 100 ? 50 : 94, 17);
  }

  const int level = battery.percent;
  const bool valid = level >= 0 && level <= 100;
  const auto ink = !valid ? muted : battery.charging ? green : level <= 20 ? red : white;
  const int left = x+offset-32, top = y+baseline-6;
  g->drawRoundRect(left, top, 20, 12, 3, ink);
  g->fillRect(left+21, top+4, 2, 4, ink);
  if (valid && battery.charging) {
    g->fillRoundRect(left, top, 20, 12, 3, ink);
    g->fillTriangle(left+11, top+1, left+6, top+7, left+11, top+7, panel);
    g->fillTriangle(left+9, top+5, left+14, top+5, left+9, top+11, panel);
  } else if (valid && level) g->fillRect(left+2, top+2, (level*16+99)/100, 8, ink);
  char value[8] = "--%";
  if (valid) snprintf(value, sizeof(value), "%d%%", level);
  text(value, offset+(level == 100 ? 18 : 14), baseline, ink, 46, 17);
}

// The caller has already checked the glyphs. Fit complete UTF-8 characters
// using the same fallback font as text(), never a partial byte sequence.
void Face::slotName(char (&out)[40], const char* name, int width) const {
  size_t n = 0;
  out[0] = 0;
  while (name && name[n]) {
    size_t next = n + 1;
    while ((name[next] & 0xc0) == 0x80) ++next;
    if (next >= sizeof(out)) break;
    memcpy(out+n, name+n, next-n);
    out[next] = 0;
    if (g->textWidth(out, &lgfx::fonts::efontCN_16) > width) break;
    n = next;
  }
  out[n] = 0;
}

void Face::overview(const Slot* slots, int focus, const char* name, const char* status,
                    int wifiBars, int count, uint16_t color, Battery battery,
                    int page, int pages) {
  indexes();
  for (int i = 0; i < motion::count; ++i) {
    const auto& tile = tiles[i];
    const auto& slot = slots[i];
    if (slot.color == vacant) continue;
    char index[12];
    snprintf(index, sizeof(index), "%02d", page * motion::count + i + 1);
    const bool selected = i == focus;
    const int width = tile.w-6;
    char shortName[40];
    slotName(shortName, slot.name, width);
    const int row = tile.y - (*shortName ? 12 : 0);
    char heading[32];
    snprintf(heading, sizeof(heading), "%s %s", index, slot.hint ? slot.hint : "");
    const auto& font = lgfx::fonts::efontCN_16;
    const char* top = *shortName && slot.hint && g->textWidth(heading, &font) <= width-14
                      ? heading : index;
    const int dot = tile.x - g->textWidth(top, &font)/2 - 6;
    g->fillSmoothCircle(x+dot, y+row, selected ? 4 : 3, slot.color);
    text(top, tile.x+6, row, selected ? white : muted, width-12, 17);
    if (*shortName) text(shortName, tile.x, tile.y+10, selected ? white : 0xc658, width, 17);
  }
  text(name, 0, 4, white, 212, 38);
  text(status, 0, 48, color, 224);
  if (count > 0) {
    char badge[24];
    snprintf(badge, sizeof(badge), "%d 待办", count);
    box(pending, 0x28e1, 0x7243);
    text(badge, 0, pending.y, orange, 84, 17);
  }
  footer(wifiBars, battery, page, pages);
}

// Use the actual device font advances, including half-width Latin characters.
// Unsupported glyphs affect only their own position, never the rest of a reply.
ReplyLines wrapReply(const char* text) {
  ReplyLines lines;
  std::string line;
  int width = 0, splitWidth = 0, lastWidth = 0;
  size_t split = 0, last = 0;
  auto p = reinterpret_cast<const uint8_t*>(text);
  while (p && *p) {
    const auto begin = p;
    unsigned cp = *p++;
    if (cp >= 128) {
      if (cp < 0xc2 || cp > 0xf4) return {};
      int n = cp < 0xe0 ? 1 : cp < 0xf0 ? 2 : 3;
      cp &= 0x7f >> (n+1);
      while (n--) {
        if ((*p & 0xc0) != 0x80) return {};
        cp = (cp << 6) | (*p++ & 63);
      }
    }
    lgfx::FontMetrics metric{};
    const bool supported = cp >= 32 && cp <= 0xffff &&
        lgfx::fonts::efontCN_24.updateFontMetric(&metric, cp) && metric.x_advance > 0;
    const int advance = supported ? metric.x_advance : 12;
    const bool closing = cp == u'，' || cp == u'。' || cp == u'、' || cp == u'：' ||
                         cp == u'！' || cp == u'？' || cp == u'；' || cp == u'）' ||
                         cp == u'」' || cp == u'”' || cp == ',' || cp == '.';
    if (width + advance > 288) {
      // Prefer a phrase boundary and avoid starting a line with punctuation.
      const bool useSplit = split && (!closing || split < line.size());
      const size_t end = useSplit ? split : closing ? last : line.size();
      lines.emplace_back(line.substr(0, end));
      line.erase(0, end);
      width -= useSplit ? splitWidth : closing ? lastWidth : width;
      split = 0;
    }
    if (cp == ' ' && !width) continue;
    last = line.size();
    lastWidth = width;
    if (supported) line.append(reinterpret_cast<const char*>(begin), p-begin);
    else line += '?';
    width += advance;
    if (width >= 168 && (closing || cp == ' ')) {
      split = line.size();
      splitWidth = width;
    }
  }
  if (!line.empty()) lines.emplace_back(std::move(line));
  return lines;
}

void Face::scrollbar(int first, int count, int dy, uint16_t color) {
  if (count <= settings::historyRows) return;
  const int height = std::max(4, 124*settings::historyRows/count);
  const int start = y+dy-62;
  const int top = start + (124-height)*first/(count-settings::historyRows);
  g->fillRoundRect(x+151, start, 4, 124, 2, 0x31e8);
  g->fillRoundRect(x+151, top, 4, height, 2, settings::atBottom(first, count) ? cyan : color);
}

void Face::historyBody(const ReplyLines& lines, int pixels, uint16_t color) {
  const int top = y + TaskReader::top;
  const int count = int(lines.size());
  // Reserve half a spare line so an upward pull can't hide a short reply.
  const int inset = count < TaskReader::rows ? TaskReader::shortPull : 0;
  const auto& font = lgfx::fonts::efontCN_24;
  g->setClipRect(x-146, top, 292, TaskReader::height);
  g->fillRect(x-146, top, 292, TaskReader::height, panel);
  // Start at the first partially visible row, including rubber-band travel.
  for (int i = std::max(0, pixels/TaskReader::pitch); i < count; ++i) {
    const int dy = inset + i*TaskReader::pitch - pixels;
    if (dy >= TaskReader::height) break;
    const char* s = lines[i].c_str();
    g->setTextColor(white);
    g->drawString(s, x-146+g->textWidth(s, &font)/2, top+dy+TaskReader::pitch/2, &font);
  }
  g->clearClipRect();
  if (count <= TaskReader::rows) return;
  const int limit = (count-TaskReader::rows)*TaskReader::pitch;
  const int height = std::max(9, 170*TaskReader::rows/count);
  const int pos = std::max(0, std::min(limit, pixels));
  g->fillRoundRect(x+151, y-77, 4, 170, 2, 0x31e8);
  g->fillRoundRect(x+151, y-77+(170-height)*pos/limit, 4, height, 2,
                   pos == limit ? cyan : color);
}

void Face::history(const char* heading, const char* status, uint16_t color,
                   const ReplyLines& lines, int offset, const char* hint, const char* empty) {
  text(heading, 0, -152, white, 196);
  text(status, 0, -118, color, 260, 17);
  box({0, 8, 326, 226, 30}, panel, 0x2147);
  if (lines.empty()) text(empty, 0, 8, muted, 288);
  else historyBody(lines, offset, color);
  text(hint, 0, 146, muted, 240, 17);
}

void Face::detail(int focus, const Slot& slot, const char* activity, bool awaiting) {
  const auto tint = slot.color;
  char index[12];
  snprintf(index, sizeof(index), "%02d", focus + 1);
  text(index, 0, -156, muted, 110, 17);
  const int top = y-99;
  g->fillSmoothCircle(x, top, 32, blend(0, tint, 45));
  auto stroke = [&](int x1, int y1, int x2, int y2) {
    g->drawWideLine(x+x1, top+y1, x+x2, top+y2, 2, tint);
  };
  if (tint == blue) {
    stroke(-14,-10,-4,0);
    stroke(-4,0,-14,10);
    stroke(1,10,14,10);
  } else if (tint == green) {
    stroke(-13,0,-4,9);
    stroke(-4,9,13,-9);
  } else if (tint == red) {
    stroke(0,-13,0,3);
    g->fillSmoothCircle(x, top+12, 3, tint);
  } else {
    for (int i = -1; i <= 1; ++i) g->fillSmoothCircle(x+i*11, top, 3, tint);
  }
  text(slot.name, 0, -30, white, 300, 38);
  text(slot.status, 0, 15, tint, 260);
  text(activity, 0, 50, muted, 332, 17);
  if (!awaiting) text("右滑返回", 0, 112, muted, 186, 17);
}
}  // namespace dial
