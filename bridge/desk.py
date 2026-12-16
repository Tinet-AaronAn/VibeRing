"""Single-event-loop state. Only the native adapter may introduce a real card."""
from collections import Counter, deque
from dataclasses import dataclass, field
from heapq import nlargest
import secrets
import time

from .hook import EVENTS, REPLY_LIMIT, TOPICS

PAGE_SIZE = 5
RETENTION = 30 * 60


@dataclass
class Card:
    source: str
    title: str
    options: tuple[str, ...]
    expires: float
    approval: bool = False
    # A different capability for every presentation, including reconnects.
    ticket: str = field(default_factory=lambda: secrets.token_hex(12))


@dataclass
class Task:
    generation: str
    name: str
    updated: float
    status: str = "active"
    activity: str = "已提交"
    slot: int = 0
    topic: str | None = None
    card: Card | None = None
    ref: str = field(default_factory=lambda: secrets.token_hex(8))
    chat_ref: str = field(default_factory=lambda: secrets.token_hex(8))
    reply: str = field(default="", repr=False)
    previous: bool = False
    archived: bool = False  # Legacy display-only entry without a verified conversation ID.
    retired: deque = field(default_factory=lambda: deque(maxlen=32))

    @property
    def page(self):
        return (self.slot - 1) // PAGE_SIZE + 1

    @property
    def position(self):
        return (self.slot - 1) % PAGE_SIZE + 1


def text(value, limit):
    return isinstance(value, str) and 0 < len(value) <= limit and value.isprintable()


class Desk:
    def __init__(self, *, demo=False, clock=time.monotonic):
        self.clock = clock
        self.demo = demo
        self.tasks: dict[str, Task] = {}
        self.spent: set[str] = set()
        self.message_seq = 0
        self.activity_seq = 0
        self.message_epoch = secrets.randbelow(0xffffffff) + 1
        if demo:
            for n, name in enumerate(("登录", "订单", "回归", "导出", "文档"), 1):
                self.tasks[str(n)] = Task("demo", name, clock(), slot=n, activity="演示任务")
            self.tasks["5"].status = "done"
            self.tasks["5"].reply = "已更新使用说明，补充了配对步骤和常见问题。"
            self.cards([
                dict(conversation_id="2", id="run", title="npm test", options=["Run", "Skip"]),
                dict(conversation_id="4", id="ask", title="导出格式", options=["CSV", "Excel"]),
            ])

    def notify(self):
        self.message_seq = (self.message_seq + 1) & 0xffffffff

    def revoke(self, task):
        if task.card:
            self.spent.add(task.card.source)
            task.card = None

    def event(self, msg):
        if self.demo:
            return
        cid, gen, event = (msg.get(k) for k in ("conversation_id", "generation_id", "event"))
        if not text(cid, 160) or event not in EVENTS:
            return
        now = self.clock()
        task = self.tasks.get(cid)
        if task and task.archived:
            return
        if event == "sessionEnd" and not gen and task:
            gen = task.generation
        if not text(gen, 160):
            return
        if event == "afterAgentResponse" and not text(msg.get("reply"), REPLY_LIMIT):
            return
        new_turn = not task or gen != task.generation
        if not task:
            name = msg.get("project")
            if name == "m5stack":
                name = "VibeRing"
            task = self.tasks[cid] = Task(gen, name[:8] if text(name, 32) else "Cursor",
                                          now, slot=len(self.tasks) + 1)
        elif gen != task.generation:
            if gen in task.retired or event != "beforeSubmitPrompt":
                return
            self.revoke(task)
            task.retired.append(task.generation)
            task.generation = gen
            task.ref = secrets.token_hex(8)
            task.status = "active"
            task.topic = None
            task.previous = bool(task.reply)
        if event == "afterAgentResponse":
            # A final message can arrive after stop. Don't reopen the task,
            # extend its retention or change a pending approval.
            # Some editors deliver stop just before the first reply. A single
            # result should not cause two alerts in either callback order.
            first = task.previous or not task.reply
            already_alerted = first and task.status != "active" and now - task.updated < 5
            if (first or task.reply != msg["reply"]) and not already_alerted:
                self.notify()
            task.reply, task.previous = msg["reply"], False
            return
        if task.status in ("idle", "done", "error"):
            return  # late callbacks can't resurrect an ended turn
        if event == "beforeSubmitPrompt":
            if new_turn:
                self.notify()
            topic = msg.get("topic")
            if isinstance(topic, str) and topic in TOPICS:
                task.topic = topic
        task.updated = now
        task.status = "active"
        if event in ("stop", "sessionEnd"):
            self.revoke(task)
            if task.previous or not task.reply:
                self.notify()
            task.status, task.activity = {
                "completed": ("done", "本轮结束"),
                "error": ("error", "本轮出错"),
            }.get(msg.get("result"), ("idle", "已停止"))
        else:
            if event != "beforeSubmitPrompt":
                # Tool calls, their results and edits may share the same
                # short activity label. Count events, not rendered strings.
                self.activity_seq = (self.activity_seq + 1) & 0xffffffff
            tool = {"Shell": "终端请求", "Read": "读取文件", "Write": "编辑文件",
                    "Task": "子任务", "Grep": "搜索"}.get(msg.get("tool"), "调用工具")
            task.activity = {
                "beforeSubmitPrompt": "已提交", "preToolUse": tool, "postToolUse": "工具返回",
                "postToolUseFailure": "工具失败", "afterFileEdit": "已改文件",
            }[event]

    def cards(self, rows):
        """Adapter sends full snapshots. Fail closed on ambiguity, edits or withdrawal."""
        items = [r for r in rows if isinstance(r, dict) and text(r.get("id"), 256)
                 and text(r.get("conversation_id"), 160)]
        counts = Counter(r["conversation_id"] for r in items)
        ids = Counter(r["id"] for r in items)
        valid = {}
        for r in items:
            cid, source, options = r["conversation_id"], r["id"], r.get("options")
            if (counts[cid] == ids[source] == 1 and text(r.get("title"), 128)
                    and isinstance(options, list) and 2 <= len(options) <= 3
                    and all(text(o, 24) for o in options) and len(set(options)) == len(options)):
                valid[cid] = (source, r["title"], tuple(options), r.get("approval") is True)
        for cid, task in self.tasks.items():
            old = task.card
            if old and valid.get(cid) != (old.source, old.title, old.options, old.approval):
                self.revoke(task)
        for cid, (source, title, options, approval) in valid.items():
            task = self.tasks.get(cid)
            if task and task.status == "active" and not task.card and source not in self.spent:
                task.card = Card(source, title, options, self.clock() + (86400 if self.demo else 90),
                                 approval=approval)
                self.notify()

    def reconnect(self):
        for task in self.tasks.values():
            if task.card:
                task.card.ticket = secrets.token_hex(12)

    def expire(self):
        if self.demo:
            return
        now = self.clock()
        expired = []
        for cid, t in self.tasks.items():
            if t.card and now >= t.card.expires:
                self.revoke(t)
                t.activity = "确认已过期"
            if (len(self.tasks) > PAGE_SIZE and t.status != "active"
                    and (t.archived or now - t.updated >= RETENTION)):
                expired.append(cid)
        if not expired:
            return
        # Protect the last page's worth of activity without reordering the dial.
        # Prefer newer insertions when the clock has equal timestamps.
        latest = set(nlargest(PAGE_SIZE, reversed(self.tasks), key=lambda cid: self.tasks[cid].updated))
        for cid in expired:
            if cid not in latest:
                del self.tasks[cid]
        # Preserve insertion order and close gaps so no page is left empty.
        for slot, task in enumerate(self.tasks.values(), 1):
            task.slot = slot

    def choose(self, ticket, index):
        self.expire()
        for t in self.tasks.values():
            c = t.card
            if c and t.slot and c.ticket == ticket and type(index) is int and 0 <= index < len(c.options):
                self.revoke(t)  # consume before any async I/O
                t.activity = "模拟已响应" if self.demo else "等待核验"
                return c.source
        return None

    def snapshot(self, page=None, *, direct=False):
        self.expire()
        pages = max(1, (len(self.tasks) + PAGE_SIZE - 1) // PAGE_SIZE)
        result = dict(type="snapshot", demo=self.demo, pages=pages, overflow=0)
        if page is not None:
            page = max(1, min(page, pages))
            # Page-independent: a reply on another page still wakes the watch.
            result.update(page=page, otherPending=0, messageSeq=self.message_seq,
                          activitySeq=self.activity_seq, messageEpoch=self.message_epoch)
        first_expiry = float("inf")
        rows = []
        for t in self.tasks.values():
            if page is not None and t.page != page:
                if t.card:
                    result["otherPending"] += 1
                    if t.card.expires < first_expiry:
                        first_expiry = t.card.expires
                        result["pendingPage"] = t.page
                continue
            slot = t.slot if page is None else t.position
            row = dict(slot=slot, name=t.name, status=t.status, activity=t.activity)
            if t.archived:
                row["archived"] = True
            if page is None and t.reply:
                row["hasReply"] = True  # Diagnostics never include the excerpt itself.
            if page is not None:
                row["ref"] = t.ref
                if direct and not t.archived and not t.card and t.status in ("active", "done", "idle", "error"):
                    row["voiceChat"] = t.chat_ref
                if t.reply and not t.card:
                    row["reply"] = t.reply
                    if t.previous:
                        row["previous"] = True
            if t.topic:
                row["topic"] = t.topic
            if t.card:
                row.update(status="waiting", request=dict(id=t.card.ticket, title=t.card.title,
                                                         options=list(t.card.options)))
                if t.card.approval:
                    row["approval"] = True
            rows.append(row)
        return dict(result, tasks=rows)
