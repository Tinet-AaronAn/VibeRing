"""Encrypted, pairing-scoped dial state. Never persist actionable capabilities."""
import asyncio
from collections import deque
import contextlib
import json
import logging
import math
import os
import secrets
import tempfile
import time

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

from .desk import Task, text
from .hook import REPLY_LIMIT, TOPICS


FORMAT = b"VibeRing/dial/v1"
STATUSES = {"active", "done", "idle", "error"}


class History:
    def __init__(self, directory, token, desk, *, wall=time.time):
        self.path = directory / "tasks.bin"
        key = HKDF(algorithm=hashes.SHA256(), length=32, salt=None, info=FORMAT).derive(token)
        self.cipher = AESGCM(key)
        self.desk = desk
        self.wall = wall
        self.pending = None

    def restore(self):
        if self.desk.demo:
            return
        try:
            blob = self.path.read_bytes()
            records = json.loads(self.cipher.decrypt(blob[:12], blob[12:], FORMAT))
            if not isinstance(records, list):
                raise ValueError
            now, wall = self.desk.clock(), self.wall()
            tasks = {}
            for row in records:
                cid, gen, name, status = (row[k] for k in ("cid", "generation", "name", "status"))
                reply, topic, retired = row["reply"], row["topic"], row["retired"]
                if (not text(cid, 160) or cid in tasks or not text(gen, 160) or not text(name, 8)
                        or status not in STATUSES or not text(row["activity"], 32)
                        or not math.isfinite(row["updated"])
                        or (reply != "" and not text(reply, REPLY_LIMIT))
                        or (topic is not None and topic not in TOPICS)
                        or not isinstance(retired, list) or len(retired) > 32
                        or not all(text(value, 160) for value in retired)
                        or type(row["previous"]) is not bool or type(row["archived"]) is not bool
                        or (row["archived"] and status == "active")):
                    raise ValueError
                # Monotonic timestamps don't survive a Mac reboot. Include
                # elapsed downtime without letting a clock rollback add time.
                updated = now - max(0, wall - row["updated"])
                tasks[cid] = Task(gen, name, updated, status=status, activity=row["activity"],
                                  slot=len(tasks) + 1, topic=topic, reply=reply,
                                  previous=row["previous"], archived=row["archived"],
                                  retired=deque(retired, maxlen=32))
            self.desk.tasks = tasks
            self.desk.expire()
        except FileNotFoundError:
            return
        except (InvalidTag, OSError, ValueError, KeyError, TypeError, OverflowError):
            logging.warning("任务缓存无法验证，未载入历史任务")

    def changed(self):
        # Coalesce hook bursts; disk I/O is never on the stop-response path.
        if self.pending is None and not self.desk.demo:
            self.pending = asyncio.get_running_loop().call_later(0.25, self.flush)

    def flush(self):
        if self.pending is not None:
            self.pending.cancel()
            self.pending = None
        if self.desk.demo:
            return
        self.desk.expire()
        now, wall = self.desk.clock(), self.wall()
        records = [
            dict(cid=cid, generation=t.generation, name=t.name, status=t.status,
                 activity="运行中" if t.card or t.activity == "等待核验" else t.activity,
                 updated=wall - max(0, now - t.updated), topic=t.topic, reply=t.reply,
                 previous=t.previous, retired=list(t.retired), archived=t.archived)
            for cid, t in self.desk.tasks.items()
        ]
        nonce = secrets.token_bytes(12)
        blob = nonce + self.cipher.encrypt(nonce, json.dumps(records, ensure_ascii=False).encode(), FORMAT)
        try:
            tmp = tempfile.NamedTemporaryFile(dir=self.path.parent, delete=False)
            try:
                with tmp:
                    tmp.write(blob)
                    tmp.flush()
                    os.fsync(tmp.fileno())
                os.replace(tmp.name, self.path)
            finally:
                with contextlib.suppress(FileNotFoundError):
                    os.unlink(tmp.name)
        except OSError:
            logging.warning("任务缓存写入失败，保留上次保存的列表")
