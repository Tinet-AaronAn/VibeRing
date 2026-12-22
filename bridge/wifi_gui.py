"""USB setup and Wi-Fi settings for VibeRing. Only the Tk thread owns widgets."""

from pathlib import Path
from queue import Empty, Queue
import threading

try:
    import tkinter as tk
    from tkinter import font, messagebox, ttk
except ImportError:
    tk = None


def _worker(results, function, args):
    # Never send exceptions (and their traceback/arguments) back to Tk.
    try:
        value = function(*args)
    except ValueError as error:
        results.put((None, str(error) or "手表未能完成操作，请刷新后重试。"))
    except OSError:
        results.put((None, "无法与手表通信。请检查 USB 数据线和端口，关闭其他串口工具后刷新。"))
    except Exception:
        results.put((None, "操作未完成。请检查配网工具与手表固件版本，刷新后重试。"))
    else:
        results.put((value, ""))


def _change(client, home, port, names, action, name, password=None):
    # Indices move after removal. Check again after any time spent in the
    # confirmation dialog. Never retry a write on an ambiguous failure.
    if action != "pair" and tuple(client.saved(home, port)["names"]) != names:
        raise ValueError("手表上的网络列表已改变，本次未操作。请重新选择网络。")
    if action == "pair":
        client.pair(home, port)
        return None
    if action == "join":
        if password is None:
            return client.join(home, port, name)
        return client.join(home, port, name, password)
    client.manage(home, port, action, names.index(name) + 1, name)


INK = "#192c42"
MUTED = "#51687b"
ACCENT = "#19645f"
PAPER = "#ffffff"
BG = "#f0f4f7"


def _style(root):
    style = ttk.Style(root)
    style.theme_use("clam")
    body = font.nametofont("TkDefaultFont")
    line = body.metrics("linespace")
    family, size = body.actual("family"), body.actual("size")
    style.configure(".", background=PAPER, foreground=INK, font="TkDefaultFont")
    style.configure("Page.TFrame", background=BG)
    style.configure("Title.TLabel", background=BG, font=(family, size + 7, "bold"))
    style.configure("Header.TLabel", font=(family, size + 1, "bold"))
    style.configure("Note.TLabel", foreground=MUTED)
    style.configure("Badge.TLabel", foreground=ACCENT, background=BG)
    style.configure("TButton", padding=(10, 6), width=0, background="#eaf0f4",
                    borderwidth=0, focuscolor=ACCENT)
    style.map("TButton", background=[("disabled", BG), ("pressed", "#c9dadf"),
                                     ("active", "#dce8ed")], foreground=[("disabled", "#8796a3")])
    style.configure("Join.TButton", padding=(10, 10), focuscolor=PAPER)
    style.map("Join.TButton", background=[("disabled", "#dce6e9"), ("pressed", "#10413e"),
                                          ("active", "#247b73"), ("!disabled", ACCENT)],
              foreground=[("disabled", MUTED), ("!disabled", PAPER)])
    style.configure("Remove.TButton", foreground="#ab3841")
    style.configure("TEntry", padding=6)
    style.configure("TCombobox", padding=5)
    style.configure("Treeview", rowheight=line + 10, borderwidth=0)
    style.map("Treeview", background=[("selected", "#d9f0eb")],
              foreground=[("selected", "#104a45")])
    style.configure("Treeview.Heading", background=BG, foreground=MUTED,
                    padding=(5, 4), relief="flat")
    style.configure("Horizontal.TProgressbar", background=ACCENT, troughcolor=BG)


def _table(parent, headings, rows):
    frame = ttk.Frame(parent)
    frame.grid(row=1, column=0, columnspan=3, sticky="nsew", pady=(10, 0))
    frame.columnconfigure(0, weight=1)
    frame.rowconfigure(0, weight=1)
    tree = ttk.Treeview(frame, columns=("name", "detail", "state"), show="headings",
                        selectmode="browse", height=rows)
    for column, text, width in zip(tree["columns"], headings, (210, 112, 112)):
        tree.heading(column, text=text, anchor="w")
        tree.column(column, width=width, minwidth=70, stretch=column == "name")
    tree.tag_configure("unsupported", foreground="#84919d")
    scroll = ttk.Scrollbar(frame, command=tree.yview)
    tree.configure(yscrollcommand=scroll.set)
    tree.grid(row=0, column=0, sticky="nsew")
    scroll.grid(row=0, column=1, sticky="ns")
    return tree


class Window:
    def __init__(self, root, home, client):
        self.root, self.home, self.client = root, home, client
        self.target = ""
        self.data = None
        self.networks = []
        self.busy = self.writing = False
        self.poll_id = None
        self.source = None
        self.name = tk.StringVar(root)
        self.password = tk.StringVar(root)
        root.title("VibeRing · 手表 Wi-Fi")
        root.protocol("WM_DELETE_WINDOW", self.close)
        _style(root)
        page = ttk.Frame(root, padding=(20, 14), style="Page.TFrame")
        page.pack(fill="both", expand=True)
        page.columnconfigure(0, weight=1)
        page.rowconfigure(2, weight=2)
        page.rowconfigure(3, weight=1)
        ttk.Label(page, text="手表 Wi-Fi", style="Title.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(page, text="VibeRing   /   V2.0", style="Badge.TLabel").grid(row=0, column=1, sticky="e")

        bar = ttk.Frame(page, padding=(14, 10))
        bar.grid(row=1, column=0, columnspan=2, sticky="ew", pady=(12, 0))
        bar.columnconfigure(1, weight=1)
        ttk.Label(bar, text="USB 端口", style="Header.TLabel").grid(row=0, column=0)
        self.port = ttk.Combobox(bar, state="readonly", width=24)
        self.port.grid(row=0, column=1, sticky="ew", padx=12)
        self.port.bind("<<ComboboxSelected>>", self.select_port)
        self.refresh_button = ttk.Button(bar, text="刷新端口", command=self.refresh)
        self.refresh_button.grid(row=0, column=2)
        self.read_button = ttk.Button(bar, text="读取手表", command=self.read)
        self.read_button.grid(row=0, column=3, padx=(6, 0))
        self.connection = ttk.Label(bar, text="等待连接", width=24, anchor="e", foreground=ACCENT)
        self.connection.grid(row=0, column=4, padx=(14, 0))

        near = self._card(page, 2)
        ttk.Label(near, text="手表附近", style="Header.TLabel").grid(row=0, column=0, sticky="w")
        self.scan_button = ttk.Button(near, text="重新扫描", command=self.scan)
        self.scan_button.grid(row=0, column=2)
        self.near = _table(near, ("网络名称", "信号 · dBm", "安全性"), 5)
        saved = self._card(page, 3)
        self.count = ttk.Label(saved, text="已保存", style="Header.TLabel")
        self.count.grid(row=0, column=0, sticky="w")
        self.prefer = ttk.Button(saved, text="设为首选", command=lambda: self.manage("prefer"))
        self.prefer.grid(row=0, column=1, padx=6)
        self.remove = ttk.Button(saved, text="删除…", style="Remove.TButton",
                                 command=lambda: self.manage("remove"))
        self.remove.grid(row=0, column=2)
        self.saved = _table(saved, ("网络名称", "连接状态", "启动顺序"), 3)
        for tree in (self.near, self.saved):
            tree.bind("<<TreeviewSelect>>", self._selection)

        form = ttk.Frame(page, padding=18)
        form.grid(row=2, column=1, rowspan=2, sticky="nsew", padx=(12, 0), pady=(12, 0))
        form.columnconfigure(0, weight=1)
        form.rowconfigure(6, weight=1)
        self.heading = ttk.Label(form, style="Header.TLabel")
        self.heading.grid(row=0, column=0, sticky="w")
        ttk.Label(form, text="当前选择").grid(row=1, column=0, sticky="w", pady=(16, 5))
        self.selected = ttk.Label(form, textvariable=self.name, wraplength=260)
        self.selected.grid(row=2, column=0, sticky="w")
        self.hint = ttk.Label(form, style="Note.TLabel", wraplength=260, justify="left")
        self.hint.grid(row=3, column=0, sticky="w", pady=(12, 0))
        ttk.Label(form, text="Wi-Fi 密码（新网络）").grid(row=4, column=0, sticky="w", pady=(12, 5))
        self.entry = ttk.Entry(form, textvariable=self.password, show="•")
        self.entry.grid(row=5, column=0, sticky="ew")
        self.connect = ttk.Button(form, style="Join.TButton", command=self.join)
        self.connect.grid(row=7, column=0, sticky="ew", pady=(16, 10))
        ttk.Label(form, text="已保存的网络直接用表中密码切换。\n新网络的密码只用于本次 USB 连接；请使用 2.4 GHz 个人网络。",
                  style="Note.TLabel").grid(row=8, column=0, sticky="sw")

        self.status = ttk.Label(page, wraplength=720, background=BG, justify="left")
        self.status.grid(row=4, column=0, columnspan=2, sticky="ew", pady=(12, 8))
        self.progress = ttk.Progressbar(page, mode="indeterminate", length=1)
        self.progress.grid(row=5, column=0, columnspan=2, sticky="ew")
        self.name.trace_add("write", lambda *_: self._controls())
        self.password.trace_add("write", lambda *_: self._controls())
        self._controls()
        root.update_idletasks()
        root.minsize(root.winfo_reqwidth(), root.winfo_reqheight())

    @staticmethod
    def _card(page, row):
        card = ttk.Frame(page, padding=(14, 10))
        card.grid(row=row, column=0, sticky="nsew", pady=(12, 0))
        card.columnconfigure(0, weight=1)
        card.rowconfigure(1, weight=1)
        return card

    def _status(self, text, error=False):
        self.status.configure(text=text, foreground="#a5313a" if error else ACCENT)

    def _start(self, text, done, function, *args):
        if self.busy:
            return
        self.busy = True
        self._status(text)
        self._controls()
        self.progress.start(14)
        results = Queue()
        threading.Thread(target=_worker, args=(results, function, args), daemon=True).start()

        def poll():
            try:
                value, error = results.get_nowait()
            except Empty:
                self.poll_id = self.root.after(50, poll)
                return
            self.poll_id = None
            self.progress.stop()
            self.busy = False
            self.port.set(self.target)
            done(value, error)
            self._controls()

        self.poll_id = self.root.after(50, poll)

    def close(self):
        if self.writing:
            self._status("正在向手表写入，请勿拔线。操作结束后即可关闭。")
            return
        if self.poll_id is not None:
            self.root.after_cancel(self.poll_id)
        self.root.destroy()

    def _select(self, source, name):
        for tree in (self.near, self.saved):
            if tree != source:
                tree.selection_remove(*tree.selection())
        self.source = source
        self.name.set(name)
        self.password.set("")

    def _selection(self, event):
        tree = event.widget
        if not self._ready() or not tree.selection():
            return
        index = int(tree.selection()[0])
        name = self.networks[index]["ssid"] if tree == self.near else self.data["names"][index]
        self._select(tree, name)

    def _ready(self):
        return not self.busy and self.data is not None and self.port.get() == self.target

    def _matches_selection(self):
        # A Treeview can change its selection before <<TreeviewSelect>> runs.
        if not self._ready():
            return False
        if self.source is None:
            return not self.near.selection() and not self.saved.selection()
        rows = self.source.selection()
        if not rows:
            return False
        index = int(rows[0])
        if self.source == self.near:
            network = self.networks[index]
            return network["supported"] and network["ssid"] == self.name.get()
        return self.data["names"][index] == self.name.get()

    def _controls(self):
        ready = self._ready()
        names = self.data["names"] if self.data else []
        initial = ready and not self.data.get("configured")
        name = self.name.get()
        known = name in names
        selected = ready and self.source == self.saved and known
        nearby = ready and self.source == self.near and self._matches_selection()
        self.port.configure(state="disabled" if self.busy else "readonly")
        for widget, enabled in (
            (self.read_button, not self.busy and bool(self.target)),
            (self.refresh_button, not self.busy), (self.scan_button, ready and not initial),
            (self.prefer, selected and names.index(name) + 1 != self.data["preferred"]),
            (self.remove, selected),
            (self.entry, ready and not initial and nearby),
            (self.connect, initial or selected or nearby),
        ):
            widget.state(["!disabled" if enabled else "disabled"])
        for tree in (self.saved, self.near):
            tree.configure(selectmode="browse" if ready else "none")
        self.heading.configure(text="USB 初始化" if initial else "已保存网络" if known else "手表上的网络")
        self.connect.configure(text="初始化手表" if initial else "连接到该网络" if nearby else "切换到此网络")
        if self.busy:
            hint = "请保持 USB 连接，等待手表响应。"
        elif not ready:
            hint = "请用 USB 数据线连接手表，确认端口后点击「读取手表」。"
        elif initial:
            hint = "初始化只保存 USB 管理密钥。Wi-Fi 也可以在表上或此处配置。"
        elif nearby:
            hint = "输入 8–63 位 WPA2 密码后连接；密码只用于本次 USB 连接。"
        elif selected:
            hint = "使用手表中已保存的密码切换，无需重新输入密码。"
        elif not names:
            hint = "手表还没有保存网络。请选择附近网络并输入密码，或在表上配置。"
        else:
            hint = "选择附近网络输入密码连接，或选择已保存网络切换。"
        self.hint.configure(text=hint)

    def _reset(self):
        self.data = None
        self.networks = []
        self.password.set("")
        self.saved.delete(*self.saved.get_children())
        self.near.delete(*self.near.get_children())
        self._select(None, "")
        self.count.configure(text="已保存")
        self.connection.configure(text="等待连接")

    def refresh(self):
        if not self.busy:
            self._reset()
            self._start("正在查找 USB 设备…", self._ports, self.client.ports)

    def _ports(self, ports, error):
        self.port.configure(values=ports or ())
        if self.target not in (ports or ()):
            self.target = ports[0] if ports and len(ports) == 1 else ""
        self.port.set(self.target)
        if ports:
            self._status("请确认手表对应的 USB 端口，点击「读取手表」查看已保存和附近的网络。")
        else:
            self._status(error or "未发现 USB 设备。请用数据线连接手表，再点击「刷新端口」。", bool(error))

    def select_port(self, event=None):
        if self.busy:
            self.port.set(self.target)
            return
        if self.target == self.port.get():
            return
        self.target = self.port.get()
        self._reset()
        self._status("确认 USB 端口后，请点击「读取手表」。")

    def read(self):
        if self.busy or not self.target or self.port.get() != self.target:
            return
        self._reset()
        self._start("正在读取手表中的网络…", self._loaded, self.client.saved, self.home, self.target)

    def _loaded(self, data, error, result="", failed=False):
        if error:
            self._reset()
            self._status(f"{result} {error} 请重新读取手表。".strip(), True)
            return
        retry = failed and self.data["names"] == data["names"]
        self.data = data
        self.saved.delete(*self.saved.get_children())
        if not retry:
            self._select(None, "")
        elif self.source == self.saved:
            self.source = None
        self.count.configure(text=f"已保存   {len(data['names'])} / 6")
        self.connection.configure(text="未连接 Wi-Fi")
        if not data.get("configured"):
            self.connection.configure(text="尚未初始化")
            self._status(result or "点击「初始化手表」。Wi-Fi 请在手表上配置。", failed)
            return
        if not data["names"]:
            self.connection.configure(text="尚未保存网络")
            self._status(result or "请在手表上添加 Wi-Fi。", failed)
            if not result:
                self.scan()
            return
        for i, name in enumerate(data["names"], 1):
            current = i == data["current"]
            if current:
                self.connection.configure(text=f"已连接 · {name}")
            self.saved.insert("", "end", iid=str(i - 1),
                              values=(name, "已连接" if current else "—",
                                      "首选" if i == data["preferred"] else "—"))
        if result:
            self._status(result, failed)
        else:
            self.scan()

    def scan(self):
        if not self._ready() or not self.data.get("configured"):
            return
        self._select(None, "")
        self.near.delete(*self.near.get_children())
        self.networks = []
        self._start("手表正在扫描附近的 2.4 GHz 网络…", self._scanned,
                    self.client.scan, self.home, self.target)

    def _scanned(self, networks, error):
        self.networks = sorted(networks or [], key=lambda n: n["rssi"], reverse=True)
        for i, network in enumerate(self.networks):
            strength = network["rssi"]
            signal = "强" if strength >= -60 else "中" if strength >= -75 else "弱"
            security = "加密" if network["secure"] else "开放"
            if not network["supported"]:
                security += " · 不支持"
            self.near.insert("", "end", iid=str(i), tags=() if network["supported"] else ("unsupported",),
                             values=(network["ssid"], f"{signal}  {strength}", security))
        if self.networks:
            self._status("附近网络仅供查看。要加入新网络，请在手表上输入密码。")
        else:
            self._status(error or "手表未发现网络。请靠近热点后，在手表上点刷新。", bool(error))

    def join(self):
        if self.connect.instate(["disabled"]):
            return
        if not self.data.get("configured"):
            snapshot = self.data
            if not messagebox.askyesno(
                    "确认初始化", f"确认 {self.target} 是自己的手表？\n"
                    "初始化只写入 USB 管理密钥，不发送 Wi-Fi 名称或密码。",
                    parent=self.root, default="no"):
                return
            if self.data is snapshot and self._ready() and not self.data.get("configured"):
                self._write("pair", "")
            return
        if self.source == self.saved and self._matches_selection():
            self._write("join", self.name.get())
        elif self.source == self.near and self._matches_selection():
            password = self.password.get()
            try:
                if (not 8 <= len(password.encode("utf-8")) <= 63 or "\0" in password
                        or "\r" in password or "\n" in password):
                    raise ValueError
            except (UnicodeError, ValueError):
                self._status("请输入 8–63 位 WPA2 密码。", True)
                return
            self._write("join", self.name.get(), password)

    def manage(self, action):
        if self.source != self.saved or not self._matches_selection():
            return
        name = self.name.get()
        snapshot = self.data
        if action == "remove":
            if not messagebox.askyesno(
                    "删除已保存网络", f"从 {self.target} 的手表中删除「{name}」？\n"
                    "删除当前网络会断开连接。再次加入时需要密码。", parent=self.root, default="no"):
                return
        elif self.prefer.instate(["disabled"]):
            return
        if self.data is snapshot and self.source == self.saved and self.name.get() == name and self._matches_selection():
            self._write(action, name)

    def _write(self, action, name, password=None):
        self.writing = True
        self.password.set("")

        def written(index, error):
            self.writing = False
            self.password.set("")
            result = error or {"pair": "已完成 USB 初始化。请在手表上配置 Wi-Fi。",
                               "join": f"手表已切换到网络 {index}。",
                               "remove": "已从手表删除网络。",
                               "prefer": "已设为首选，下次连接时优先尝试。"}[action]
            self._start("正在更新连接状态…", lambda data, err: self._loaded(data, err, result, bool(error)),
                        self.client.saved, self.home, self.target)

        self._start("手表正在切换，请勿拔线…" if action == "join" else "正在更新手表，请勿拔线…",
                    written, _change, self.client, self.home, self.target,
                    tuple(self.data["names"]), action, name, password)


def run(home: Path):
    if tk is None:
        raise ValueError("此 Python 缺少 Tk。请安装带 Tcl/Tk 的 Python 3.11+ 并重建项目虚拟环境。")
    try:
        root = tk.Tk()
    except tk.TclError:
        raise ValueError("无法打开图形窗口。请在桌面环境运行，并检查 Python 的 Tcl/Tk 组件。") from None
    from . import wifi_client
    window = Window(root, home, wifi_client)
    window.refresh()
    root.mainloop()
