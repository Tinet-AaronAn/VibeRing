#!/usr/bin/env python3
"""Send task events and a bounded visible reply excerpt to the local Bridge."""
import json
import os
from pathlib import Path
import re
import socket
import sys

HOME = Path(os.environ.get("VIBERING_HOME", Path.home() / ".vibering"))
EVENTS = (
    "beforeSubmitPrompt", "preToolUse", "postToolUse", "postToolUseFailure",
    "afterFileEdit", "afterAgentResponse", "stop", "sessionEnd",
)
REPLY_LIMIT = 180

# Ordered from specific features to general activities. This file is also
# installed standalone: the only prompt-derived value allowed out is a key.
TOPICS = {
    "语音回复": ("语音输入", "语音回复", "语音转写", "录音", "voice input", "dictation"),
    "任务详情": ("任务界面", "任务详情", "最近的信息", "活动记录", "上下滚动"),
    "任务简称": ("任务名", "任务的名字", "任务的名称", "任务标题", "任务简称", "会话标题", "task name", "task title"),
    "任务翻页": ("翻页", "分页", "换页", "下一页", "pagination"),
    "任务状态": ("任务状态", "任务保留", "已停止的任务", "运行中的任务"),
    "自动熄屏": ("熄屏", "息屏", "熄灭屏幕", "屏幕休眠", "亮屏", "screen timeout"),
    "电源按键": ("关机", "电源键", "开机键", "power button"),
    "电量显示": ("电量", "电池", "充电", "battery"),
    "无线连接": ("wifi", "wi-fi", "无线网", "热点", "断网", "网络重连"),
    "中继连接": ("中继", "跨网", "局域网", "relay"),
    "授权预选": ("授权选择", "默认授权", "授权预选", "预选授权"),
    "授权测试": ("授权测试", "模拟授权", "测试授权"),
    "授权确认": ("授权", "审批", "approval"),
    "版本管理": ("版本号", "升级版本", "version bump"),
    "固件更新": ("固件", "烧录", "刷机", "刷入", "firmware"),
    "界面布局": ("主界面", "布局", "样式", "界面", "排版", "layout", "css"),
    "登录认证": ("登录", "登陆", "认证", "login", "sign in", "oauth"),
    "数据导出": ("导出", "export"),
    "数据导入": ("导入", "import data"),
    "数据分析": ("数据分析", "统计", "报表", "图表", "analytics"),
    "数据库": ("数据库", "sql", "database"),
    "接口开发": ("接口", "api ", "endpoint"),
    "代码审查": ("代码审查", "代码评审", "review"),
    "性能优化": ("性能", "提速", "优化", "performance"),
    "代码重构": ("重构", "refactor"),
    "故障排查": ("报错", "故障", "排查", "闪退", "debug", "crash"),
    "问题修复": ("修复", "修好", "bug", "fix "),
    "文档更新": ("文档", "说明书", "readme", "documentation"),
    "测试验证": ("测试", "回归", "验证", "pytest", "unit test"),
    "构建发布": ("构建", "编译", "部署", "发布", "deploy", "release"),
}


def topic_for(prompt):
    if not isinstance(prompt, str):
        return None
    sample = prompt[:2048].casefold()
    return next((topic for topic, words in TOPICS.items() if any(w in sample for w in words)), None)


def reply_tail(value):
    if not isinstance(value, str):
        return ""
    # Keep link labels, not their destinations. Bound work even for long replies.
    sample = value[-4096:]
    sample = re.sub(r"!?\[([^\]\n]{0,256})\]\([^\n)]*\)", r"\1", sample)
    sample = re.sub(r"(?m)^\s*(?:#{1,6}|[-*+>])\s+", "", sample)
    sample = sample.replace("**", "").replace("`", "")
    plain = " ".join("".join(c if c.isprintable() else " " for c in sample).split())
    if len(plain) > REPLY_LIMIT:
        return "…" + plain[1-REPLY_LIMIT:].lstrip()
    return plain


def envelope(raw):
    event = raw["hook_event_name"]
    if event not in EVENTS or raw.get("parent_conversation_id"):
        return None
    roots = raw.get("workspace_roots") or []
    # Never use tool output, thoughts or user prompts as the reply.
    tool = raw.get("tool_name")
    result = raw.get("status") or raw.get("final_status") or raw.get("reason")
    msg = {
        "type": "event",
        "event": event,
        "conversation_id": raw["conversation_id"],
        "generation_id": raw.get("generation_id", ""),
        "project": Path(roots[0]).name[:32] if roots else "Cursor",
        "tool": tool if tool in ("Shell", "Read", "Write", "Task", "Grep") else "Tool",
        "result": result if result in ("completed", "aborted", "error") else None,
    }
    if event == "afterAgentResponse":
        preview = reply_tail(raw.get("text"))
        if not preview or not msg["generation_id"]:
            return None
        msg["reply"] = preview
    if event == "beforeSubmitPrompt":
        topic = topic_for(raw.get("prompt"))
        if topic:
            msg["topic"] = topic
    if event == "stop" and msg["result"] == "completed" and msg["generation_id"]:
        msg["voiceHook"] = True
    return msg


def main():
    reply = {}
    try:
        raw = json.load(sys.stdin)
        if raw.get("hook_event_name") == "beforeSubmitPrompt":
            reply = {"continue": True}
        elif raw.get("hook_event_name") == "preToolUse":
            reply = {"permission": "allow"}
        msg = envelope(raw)
        if msg:
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(0.15)
                sock.connect(str(HOME / "events.sock"))
                sock.sendall(json.dumps(msg).encode() + b"\n")
                if msg.get("voiceHook"):
                    # Only this exact successful stop can take a confirmed
                    # follow-up. Do not wait for recognition or retry it.
                    line = sock.makefile("rb").readline(1024)
                    if line.endswith(b"\n"):
                        response = json.loads(line)
                        text = response.get("followup_message") if isinstance(response, dict) else None
                        if (isinstance(text, str) and 0 < len(text) <= 48 and text.strip()
                                and text.isprintable() and len(text.encode()) <= 160):
                            reply = {"followup_message": text}
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        # Observability must not block a user's work if the bridge isn't running.
        pass
    print(json.dumps(reply))


if __name__ == "__main__":
    main()
