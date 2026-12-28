#include "dial.h"
#include <cstdio>

namespace dial {
using questions::Page;

// Only previews may be shortened. The full reader uses the very same font
// as the layout pass, so a line can never shrink, clip or lose punctuation.
static void preview(Face& face, const std::string& value, int dx, int dy, int width) {
  char label[40];
  face.slotName(label, value.substr(0, value.find_first_of("\r\n")).c_str(), width-24);
  face.text(label, dx, dy, white, width, 17);
}

void Face::questionPage(int slot, const questions::Items& items, const questions::Form& f,
                        bool continued, bool voice) {
  const auto& q = items[f.index];
  const auto& answer = f.answers[f.index];
  const auto page = f.page;
  const bool list = page == Page::Choices;
  const bool fast = list && f.quick(q);
  const int size = q.options.size();
  const int rows = f.rowCount(q);
  const int count = list && size ? size : rows;
  char title[64], meta[72] = {};
  const char* kind = page == Page::Review ? "核对" : page == Page::Draft ? "转写" :
                     size == 0 ? "自填" : q.multi ? "多选" : "单选";
  snprintf(title, sizeof(title), "%02d  %s%s  %d/%d", slot+1, continued ? "补答·" : "",
           kind, f.index+1, int(items.size()));
  text(title, 0, -154, orange, 192, 17);
  auto button = [&](Box b, const char* label, bool focused, bool enabled = true, int size = 17) {
    box(b, focused ? 0x0947 : panel, focused ? cyan : 0x3149);
    text(label, b.x, b.y, !enabled ? muted : focused ? cyan : white, b.w-12, size);
  };
  if (f.discardDraft) {
    text("放弃语音草稿？", 0, -115, white, 242);
    button(answerRow(0), "继续核对", !f.discardSelected);
    button(answerRow(1), "放弃草稿", f.discardSelected);
    text("右滑继续核对", 0, 108, muted, 200, 17);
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
    const bool end = r.atEnd(), review = page == Page::Review;
    const char* section = review ? "题目与答案" : page == Page::Prompt ? "题目详情" :
                          page == Page::Draft ? "语音草稿" : "选项详情";
    snprintf(meta, sizeof(meta), "%s  %d/%d", section, r.page+1, r.pages());
    text(meta, 0, -124, cyan, 232, 17);
    box(answerText, panel, 0x2147);
    const auto& font = lgfx::fonts::efontCN_16;
    const int start = r.page * approval::rows;
    for (int i = 0; i < approval::rows && start+i < int(r.lines.size()); ++i) {
      const char* line = r.lines[start+i].c_str();
      g->setTextColor(white);
      g->drawString(line, x-approval::width/2+g->textWidth(line, &font)/2, y-83+24*i, &font);
    }
    if (page == Page::Draft && end) {
      const bool replace = (!q.multi && answer.mask) || !answer.custom.empty();
      button(readerAction(0,3), replace ? "替换" : "使用", f.focus == 0);
      button(readerAction(1,3), "重录", f.focus == 1);
      button(readerAction(2,3), "取消", f.focus == 2);
      text(f.focus == 3 ? "B 上一页" : replace ? "替换原答案，暂不发送" : "使用后仍需核对提交",
           0, 137, f.focus == 3 ? cyan : muted, 224, 17);
      text("右滑返回", 0, 163, muted, 158, 17);
      return;
    }
    const bool final = review && end && f.last(items);
#ifdef VIBERING_WS175C
    const char* confirm = "长按 PWR";
#else
    const char* confirm = "按住 B";
#endif
    const char* next = !end ? "下一页" : review ? (final ? confirm : "下一题") :
                       page == Page::Prompt ? (size ? "看选项" : "去回答") :
                       answer.selected(f.option) && q.multi ? "取消勾选" : "选择此项";
    if (review) button(readerAction(0), "修改本题", false);
    const auto forward = review ? readerAction(1) : readerNext;
    if (final) {
      box(readerAction(1), 0x3121, orange);
      text(next, readerAction(1).x, readerAction(1).y, orange, 110, 17);
#ifdef VIBERING_WS175C
      snprintf(meta, sizeof(meta), "长按 PWR 提交 %d 题", int(items.size()));
#else
      snprintf(meta, sizeof(meta), "长按 B 提交 %d 题", int(items.size()));
#endif
    } else {
      button(forward, next, true);
#ifdef VIBERING_WS175C
      snprintf(meta, sizeof(meta), "%s", r.pages() > 1 || (review && items.size() > 1) ?
               "上下滑动翻页" : "点按选择");
#else
      snprintf(meta, sizeof(meta), "%s", r.page || (review && f.index) ? "A 回看   B 继续" : "B 继续");
#endif
    }
    text(meta, 0, 135, final ? orange : muted, 222, 17);
    text("右滑返回", 0, 163, muted, 158, 17);
    return;
  }
  if (!list) {
    const char* heading = page == Page::More ? "更多操作" : page == Page::Exit ? "放弃本批答案？" :
                          page == Page::Skip ? "清除答案并跳过？" : "用选项替换语音回答？";
    text(heading, 0, -117, white, 260);
    const char* actions[] = {"重读题目", voice ? "语音回答" : "语音不可用", "跳过本题"};
    if (page != Page::More) {
      actions[0] = "继续作答";
      actions[1] = page == Page::Exit ? "放弃草稿" : page == Page::Skip ? "确认跳过" : "替换";
    }
    for (int i = 0; i < rows; ++i) button(answerRow(i), actions[i], f.focus == i);
#ifndef VIBERING_WS175C
    text("A 切换  B 选择", 0, 121, muted, 188, 17);
#endif
    text("右滑返回", 0, 149, muted, 170, 17);
    return;
  }
  if (q.longPrompt) preview(*this, q.prompt, 0, -125, 230);
  else text(q.prompt.c_str(), 0, -125, white, 232, 24);
  if (answer.skipped) snprintf(meta, sizeof(meta), "已跳过");
  else if (!answer.custom.empty() && !q.multi) snprintf(meta, sizeof(meta), "已填语音回答");
  else if (size > 3 || q.multi) {
    const int selected = __builtin_popcount(answer.mask);
    snprintf(meta, sizeof(meta), "选项 %d-%d/%d   已选 %d%s", f.first+1, f.first+rows, size, selected,
             answer.custom.empty() ? "" : " + 自填");
  } else if (!q.longPrompt && !q.header.empty()) text(q.header.c_str(), 0, -100, cyan, 232, 17);
  else if (!size) snprintf(meta, sizeof(meta), "请选择回答方式");
  else if (q.longPrompt) snprintf(meta, sizeof(meta), "更多 · 重读题目");
  text(meta, 0, -100, cyan, 274, 17);
  for (int i = 0; i < rows; ++i) {
    const Box b = answerRow(i);
    const int k = f.first+i;
    if (!size) {
      button(b, i ? "跳过本题" : voice ? "语音回答" : "语音不可用", f.focus == i, i || voice);
      continue;
    }
    const auto& o = q.options[k];
    const bool chosen = answer.selected(k);
    const uint16_t fill = chosen ? 0x3121 : panel;
    box(b, fill, f.focus == k && !fast ? cyan : chosen ? orange : 0x2147);
    const int px = x-126, py = y+b.y;
    if (q.multi) {
      g->drawRoundRect(px-9, py-9, 19, 19, 4, chosen ? orange : muted);
      if (chosen) {
        g->drawWideLine(px-5, py, px-1, py+4, 1.4f, orange);
        g->drawWideLine(px-1, py+4, px+6, py-5, 1.4f, orange);
      }
    } else {
      g->fillSmoothCircle(px, py, 9, chosen ? orange : muted);
      g->fillSmoothCircle(px, py, 7, fill);
      if (chosen) g->fillSmoothCircle(px, py, 4, orange);
    }
    if (o.expand) {
      preview(*this, o.label, -9, b.y, 196);
      text("展开", 111, b.y, cyan, 42, 17);
    } else {
      const bool more = !o.description.empty();
      text(o.label.c_str(), 12, b.y-(more ? 10 : 0), chosen ? orange : white, 234, more ? 17 : 24);
      if (more) text(o.description.c_str(), 12, b.y+11, muted, 234, 17);
    }
  }
  if (fast) {
    button(singleAction, "更多", f.focus == count);
  } else {
    button(answerAction(0), "更多", f.focus == count);
    button(answerAction(1), f.last(items) ? "核对答案" : "下一题",
           f.focus == count+1, answer.filled());
  }
#ifdef VIBERING_WS175C
  const char* hint = f.canSubmit(items) ? "长按 PWR 确认" : size > 3 ? "上下滑动翻页" : "右滑返回";
#else
  const char* hint = f.canSubmit(items) ? "长按 B 确认" : fast ? "A 切换 · 右滑返回" : "A 切换  B 选择";
#endif
  text(hint, 0, 164, f.canSubmit(items) ? orange : muted, 158, 17);
}
}  // namespace dial
