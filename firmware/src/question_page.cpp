#include "dial.h"
#include <algorithm>
#include <cstdio>

namespace dial {
using questions::Page;
using motion::blend;

static void drawMarquee(Face& face, const lgfx::IFont& font, const std::string& value,
                        const Box& card, int cy, int bandY, int bandH, uint32_t elapsed,
                        int speed, uint16_t color) {
  const int left = card.x - card.w/2 + questionCardTextLeft;
  const int avail = questionTextAvail(card.w);
  std::string flat;
  if (value.find_first_of("\r\n") != std::string::npos) {
    flat = value;
    for (auto& c : flat) if (c == '\r' || c == '\n') c = ' ';
  }
  const char* display = flat.empty() ? value.c_str() : flat.c_str();
  const int tw = face.g->textWidth(display, &font);
  int offset = 0;
  if (tw > avail) offset = marqueeOffset(tw, avail, elapsed, speed);
  face.g->setClipRect(face.x + left, face.y + bandY, avail, bandH);
  face.g->setTextColor(color);
  face.g->drawString(display, face.x + left + tw/2 - offset, face.y + cy, &font);
  face.g->clearClipRect();
}

void Face::questionPage(int slot, const questions::Items& items, const questions::Form& f,
                        bool continued, bool voice, uint32_t now, float confirm) {
  const auto& q = items[f.index];
  const auto& answer = f.answers[f.index];
  const auto page = f.page;
  const int size = int(q.options.size());
  char title[64];
  const char* kind = page == Page::Draft ? "转写" :
                     size == 0 ? "自填" : q.multi ? "多选" : "单选";
  snprintf(title, sizeof(title), "%02d  %s%s  %d/%d", slot+1, continued ? "补答·" : "",
           kind, f.index+1, int(items.size()));
  auto button = [&](Box b, const char* label, bool focused, bool enabled = true, int textSize = 24) {
    box(b, focused ? 0x0947 : panel, focused ? cyan : 0x3149);
    text(label, b.x, b.y, !enabled ? muted : focused ? cyan : white, b.w-12, textSize);
  };
  if (f.reading() && !f.discardDraft) {
    const auto& r = f.reader;
    const bool end = r.atEnd();
    // Reading pages share the task result page's heading/status/body layout.
    text(title, 0, -152, white, 210);
    const char* status = page == Page::Draft ? "请核对转写内容" :
                         "请阅读题目";
    text(status, 0, -118, orange, 240, 17);
    drawReadPanel(r, orange);
    if (page == Page::Draft && end) {
      const bool replace = (!q.multi && answer.mask) || !answer.custom.empty();
      button(draftAction(0), replace ? "替换" : "使用", f.focus == 0, true, 17);
      button(draftAction(1), "重录", f.focus == 1, true, 17);
      button(draftAction(2), "取消", f.focus == 2, true, 17);
#ifdef VIBERING_WS175C
      text("短按切换 · 点按执行", 0, 168, muted, 148, 15);
#else
      text("使用只填入本题", 0, 166, muted, 170, 17);
#endif
      return;
    }
    text(end ? "上滑看选项" : r.scrollable() ? "上下滑动 · 右滑返回" : "右滑返回", 0, 146, muted, 240, 17);
    if (r.scrollable() || end) {
#ifdef VIBERING_WS175C
      text(end ? "短按 PWR 看选项" : "PWR 滚动 · 右滑返回", 0, 169, muted, 148, 17);
#else
      text(end ? "短按 B 看选项" : "B 滚动 · 右滑返回", 0, 169, muted, 148, 17);
#endif
    }
    return;
  }
  text(title, 0, -160, orange, 232, 17);
  if (f.discardDraft) {
    text("放弃语音草稿？", 0, -124, white, 250);
    button(answerRow(0), "继续核对", !f.discardSelected);
    button(answerRow(1), "放弃草稿", f.discardSelected);
#ifdef VIBERING_WS175C
    text("短按切换 · 点按执行", 0, 122, muted, 200, 17);
    text("右滑继续核对", 0, 154, muted, 180, 17);
#else
    text("右滑继续核对", 0, 130, muted, 220, 17);
#endif
    return;
  }
  if (page == Page::Voice) {
    text("语音回答", 0, -87, white, 236);
#ifdef VIBERING_WS175C
    text(voice ? "长按 PWR 0.8 秒录音" : "暂不可录音", 0, -25, voice ? cyan : orange, 298);
    text(f.warning ? f.warning : voice ? "短按 PWR 结束，核对后再提交" : "请核对语音权限或选择其他方式",
         0, 23, muted, 300, 17);
#else
    text(voice ? "按住 B 说话" : "暂不可录音", 0, -25, voice ? cyan : orange, 298);
    text(f.warning ? f.warning : voice ? "松开查看文字，不会直接发送" : "请核对语音权限或选择其他方式",
         0, 23, muted, 300, 17);
#endif
    text("右滑返回", 0, 86, muted, 200, 17);
    return;
  }
  if (page != Page::Choices) {
    text("放弃本批答案？", 0, -124, white, 268);
    const char* actions[] = {"继续作答", "放弃草稿"};
    const int rows = 2;
    for (int i = 0; i < rows; ++i) button(answerRow(i), actions[i], f.focus == i);
#ifdef VIBERING_WS175C
    text("短按切换 · 点按执行", 0, 136, muted, 200, 17);
#else
    text("A 切换  B 选择", 0, 136, muted, 200, 17);
#endif
    text("右滑继续作答", 0, 164, muted, 170, 17);
    return;
  }

  const int left = q.rejectIndex();
  if (left >= 0) {
    text(answer.filled() && !f.last(items) ? "已选中" : "下滑重读题目", 0, -118, orange, 260, 17);
    decisionCards(q.options[left].label, q.options[1-left].label, f.pickedCard(q), confirm, f.last(items));
    return;
  }
  // Choice wheel: one large card per row, centered card is the focus/selection.
  const int rows = f.rowCount(items, q);
  const int pixel = f.wheel.pixel();
  const uint32_t elapsed = now > f.focusAt ? now - f.focusAt : 0;
  const auto& labelFont = lgfx::fonts::efontCN_24;
  const auto& descFont = lgfx::fonts::efontCN_16;
  g->setClipRect(x-160, y-148, 320, 296);
  for (int i = 0; i < rows; ++i) {
    const int dy = i * questionPitch - pixel;
    if (!questionVisible(dy)) continue;
    const Box b = questionRow(dy);
    const bool centered = i == f.focus;
    const bool isOption = i < size;
    const bool isVoice = i == f.voiceRow(q);
    const bool chosen = f.selectedRow(q,i);
    uint16_t fill, edge, ink;
    if (!isOption && !chosen) {
      fill = centered ? 0x0947 : panel;
      edge = centered ? cyan : 0x2147;
      ink = centered ? cyan : muted;
    } else if (centered) {
      fill = chosen ? 0x3121 : 0x0947;
      edge = chosen ? orange : cyan;
      ink = chosen ? orange : white;
    } else {
      fill = panel;
      edge = chosen ? blend(orange, panel, 90) : 0x2147;
      ink = chosen ? orange : muted;
    }
    box(b, fill, edge);
    const int iconX = -b.w/2 + 28;
    if (isVoice && !chosen) {
      const int ix = x + iconX, iy = y + dy;
      g->drawWideLine(ix-3, iy-8, ix+4, iy, 2.5f, ink);
      g->drawWideLine(ix+4, iy, ix-3, iy+8, 2.5f, ink);
    } else if (q.multi) {
      const int ix = x + iconX, iy = y + dy;
      g->drawRoundRect(ix-9, iy-9, 19, 19, 4, chosen ? orange : muted);
      if (chosen) {
        g->drawWideLine(ix-5, iy, ix-1, iy+4, 1.8f, orange);
        g->drawWideLine(ix-1, iy+4, ix+6, iy-5, 1.8f, orange);
      }
    } else {
      const int ix = x + iconX, iy = y + dy;
      g->fillSmoothCircle(ix, iy, 9, chosen ? orange : muted);
      g->fillSmoothCircle(ix, iy, 7, fill);
      if (chosen) g->fillSmoothCircle(ix, iy, 4, orange);
    }
    if (!isOption) {
      const char* label = isVoice ? (voice ? "语音回答" : "语音不可用") : "跳过本题";
      drawMarquee(*this, labelFont, std::string(label), b, dy, dy - 38, 76, 0, marqueeSpeed, ink);
      continue;
    }
    const auto& o = q.options[i];
    const bool hasDesc = !o.description.empty();
    if (hasDesc) {
      drawMarquee(*this, labelFont, o.label, b, dy - 13, dy - 32, 34, centered ? elapsed : 0,
                  marqueeSpeed, ink);
      drawMarquee(*this, descFont, o.description, b, dy + 16, dy + 1, 32, centered ? elapsed : 0,
                  marqueeSlowSpeed, centered ? white : muted);
    } else {
      drawMarquee(*this, labelFont, o.label, b, dy, dy - 38, 76, centered ? elapsed : 0,
                  marqueeSpeed, ink);
    }
  }
  g->clearClipRect();
  if (confirm > 0.f && f.focus >= 0 && f.focus < rows) {
    const Box b = questionRow(f.focus * questionPitch - pixel);
    const int w = b.w - 56;
    const int bx = x - w/2, by = y + b.y + b.h/2 - 11;
    g->fillRoundRect(bx, by, w, 5, 2, blend(panel, white, 60));
    const int fill = int(w * confirm);
    if (fill > 4) g->fillRoundRect(bx, by, fill, 5, 2, white);
  }
#ifdef VIBERING_WS175C
  const char* confirmHint = (items.size() > 1 || q.multi) ? "按住 PWR 0.8 秒提交" : "按住 PWR 0.8 秒确认";
#else
  const char* confirmHint = (items.size() > 1 || q.multi) ? "按住 B 0.8 秒提交" : "按住 B 0.8 秒确认";
#endif
  const char* hint;
  uint16_t hintInk = muted;
#ifdef VIBERING_WS175C
  if (answer.valid(q) && !f.last(items)) {
    hint = "短按 PWR 下一题";
    hintInk = cyan;
  } else
#endif
  if (f.focus == f.skipRow(q)) {
#ifdef VIBERING_WS175C
    hint = "点按跳过";
#else
    hint = "长按 B 跳过";
#endif
    hintInk = cyan;
  } else if (f.focus == f.voiceRow(q)) {
#ifdef VIBERING_WS175C
    hint = "点按语音回答";
#else
    hint = "点按或 B 语音回答";
#endif
    hintInk = cyan;
  } else if (q.multi && f.focus >= 0 && f.focus < size) {
#ifdef VIBERING_WS175C
    hint = f.submitFocus(items) ? confirmHint : "短按切换 · 点按勾选";
#else
    hint = "滑动 · A 切换";
#endif
    hintInk = f.submitFocus(items) ? orange : cyan;
  } else if (f.submitFocus(items)) {
    hint = confirmHint;
    hintInk = orange;
  } else {
    hint = answer.valid(q) && !f.last(items) ? "下滑下一题 · 上滑重读" : "点选 · 边缘上滑重读";
  }
  text(hint, 0, 157, hintInk, 188, 17);
}
}  // namespace dial
