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
  const int tw = face.g->textWidth(value.c_str(), &font);
  int offset = 0;
  if (tw > avail) offset = marqueeOffset(tw, avail, elapsed, speed);
  face.g->setClipRect(face.x + left, face.y + bandY, avail, bandH);
  face.g->setTextColor(color);
  face.g->drawString(value.c_str(), face.x + left + tw/2 - offset, face.y + cy, &font);
  face.g->clearClipRect();
}

void Face::questionPage(int slot, const questions::Items& items, const questions::Form& f,
                        bool continued, bool voice, uint32_t now, float confirm) {
  const auto& q = items[f.index];
  const auto& answer = f.answers[f.index];
  const auto page = f.page;
  const int size = int(q.options.size());
  char title[64], meta[72] = {};
  const char* kind = page == Page::Review ? "核对" : page == Page::Draft ? "转写" :
                     page == Page::OptionText ? "选项" :
                     size == 0 ? "自填" : q.multi ? "多选" : "单选";
  if (page == Page::Review)
    snprintf(title, sizeof(title), "%02d  %s核对  %d 题", slot+1, continued ? "补答·" : "",
             int(items.size()));
  else
    snprintf(title, sizeof(title), "%02d  %s%s  %d/%d", slot+1, continued ? "补答·" : "",
             kind, f.index+1, int(items.size()));
  text(title, 0, -160, orange, 232, 17);
  auto button = [&](Box b, const char* label, bool focused, bool enabled = true, int textSize = 24) {
    box(b, focused ? 0x0947 : panel, focused ? cyan : 0x3149);
    text(label, b.x, b.y, !enabled ? muted : focused ? cyan : white, b.w-12, textSize);
  };
  if (f.discardDraft) {
    text("放弃语音草稿？", 0, -124, white, 250);
    button(answerRow(0), "继续核对", !f.discardSelected);
    button(answerRow(1), "放弃草稿", f.discardSelected);
    text("右滑继续核对", 0, 130, muted, 220, 17);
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
  if (f.reading()) {
    const auto& r = f.reader;
    const bool end = r.atEnd();
    drawReadPanel(r);
    if (page == Page::Draft) {
      if (!end) {
        text(r.scrollable() ? "上下滑动阅读" : "请核对转写内容", 0, 128, muted, 252, 17);
#ifdef VIBERING_WS175C
        text("PWR 下滚 · 右滑返回", 0, 158, muted, 208, 17);
#else
        text("B 下滚 · 右滑返回", 0, 158, muted, 208, 17);
#endif
        return;
      }
      const bool replace = (!q.multi && answer.mask) || !answer.custom.empty();
      button(draftAction(0), replace ? "替换" : "使用", f.focus == 0, true, 17);
      button(draftAction(1), "重录", f.focus == 1, true, 17);
      button(draftAction(2), "取消", f.focus == 2, true, 17);
      text(replace ? "替换原答案，暂不发送" : "使用后仍需核对", 0, 164, muted, 190, 17);
      return;
    }
    if (page == Page::Review) {
      const bool final = r.atEnd();
#ifdef VIBERING_WS175C
      if (final) snprintf(meta, sizeof(meta), "按住 PWR 0.8 秒提交 %d 题", int(items.size()));
#else
      if (final) snprintf(meta, sizeof(meta), "按住 B 0.8 秒提交 %d 题", int(items.size()));
#endif
      text(final ? meta : (r.scrollable() ? "下滑阅读核对内容" : "核对无误后提交"),
           0, 128, final ? orange : muted, 268, 17);
      text("右滑修改", 0, 158, muted, 180, 17);
      return;
    }
    text(page == Page::OptionText ? (r.scrollable() ? "上下滑动阅读选项" : "即将选择此项")
                                  : (r.scrollable() ? "上下滑动阅读" : "请阅读题目"),
         0, 128, muted, 252, 17);
#ifdef VIBERING_WS175C
    text("PWR 下滚 · 右滑返回", 0, 158, muted, 208, 17);
#else
    text("B 下滚 · 右滑返回", 0, 158, muted, 208, 17);
#endif
    return;
  }
  if (page != Page::Choices) {
    const char* heading = page == Page::More ? "更多操作" : page == Page::Exit ? "放弃本批答案？" :
                          page == Page::Skip ? "清除答案并跳过？" : "用选项替换语音回答？";
    text(heading, 0, -124, white, 268);
    const char* actions[] = {"重读题目", voice ? "语音回答" : "语音不可用", "跳过本题"};
    if (page != Page::More) {
      actions[0] = "继续作答";
      actions[1] = page == Page::Exit ? "放弃草稿" : page == Page::Skip ? "确认跳过" : "替换";
    }
    const int rows = page == Page::More ? 3 : 2;
    for (int i = 0; i < rows; ++i) button(answerRow(i), actions[i], f.focus == i);
#ifndef VIBERING_WS175C
    text("A 切换  B 选择", 0, 136, muted, 200, 17);
#endif
    text("右滑返回", 0, 164, muted, 170, 17);
    return;
  }

  // Choice wheel: one large card per row, centered card is the focus/selection.
  const int rows = f.rowCount(items, q);
  const int pixel = f.wheel.pixel();
  const bool centeredOption = f.focus >= 0 && f.focus < size;
  const bool expandFocus = centeredOption && q.options[f.focus].expand && !q.multi;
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
    const bool chosen = isOption && answer.selected(i);
    uint16_t fill, edge, ink;
    if (!isOption) {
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
    if (!isOption) {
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
      const char* label = size ? (i == size ? "更多操作" : (f.last(items) ? "核对答案" : "下一题"))
                               : (i == 0 ? (voice ? "语音回答" : "语音不可用") : i == 1 ? "跳过本题" :
                                  i == 2 ? "更多操作" : (f.last(items) ? "核对答案" : "下一题"));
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
  if (confirm > 0.f && centeredOption) {
    const Box b = questionRow(f.focus * questionPitch - pixel);
    const int w = b.w - 56;
    const int bx = x - w/2, by = y + b.y + b.h/2 - 11;
    g->fillRoundRect(bx, by, w, 5, 2, blend(panel, white, 60));
    const int fill = int(w * confirm);
    if (fill > 4) g->fillRoundRect(bx, by, fill, 5, 2, white);
  }
#ifdef VIBERING_WS175C
  const char* confirmHint = "按住 PWR 0.8 秒确认";
#else
  const char* confirmHint = "按住 B 0.8 秒确认";
#endif
  const char* hint;
  uint16_t hintInk = muted;
  if (f.canSubmit(items)) {
    hint = confirmHint;
    hintInk = orange;
  } else if (expandFocus) {
    hint = "点按查看全文";
    hintInk = cyan;
  } else if (size == 0) {
    hint = "点按选择";
  } else if (items.size() == 1 && !q.multi) {
#ifdef VIBERING_WS175C
    hint = "滑动选择 · 点按确认";
#else
    hint = "滑动或 A 选择";
#endif
  } else {
#ifdef VIBERING_WS175C
    hint = "滑动 · 点按勾选";
#else
    hint = "滑动 · A 切换";
#endif
  }
  text(hint, 0, 164, hintInk, 200, 17);
}
}  // namespace dial
