"""Time Crisis 4 Link Play launcher for Windows."""

import os
import ctypes
import queue
import secrets
import socket
import threading
import tkinter as tk
from tkinter import ttk, messagebox
import play
import chapters
import updates
import subprocess
import sys
from tc4_display import read_settings

PREFS = play.ROOT / "system256" / "link-controls.ini"
ASPECT = (None, "1", "0")
RES = (None, "original", "720p", "1080p", "4k")


def host_ips():
    found = []
    try:
        for record in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            try:
                ip = play.private_address(record[4][0])
            except ValueError:
                continue
            if ip not in found and not ip.startswith("127."):
                found.append(ip)
    except OSError:
        pass
    return found


class Launcher:
    def __init__(self, root, initial="local"):
        self.root = root
        root.title("Time Crisis 4   •   Solo & Link Play")
        root.configure(background="#101928")
        root.resizable(False, False)
        root.protocol("WM_DELETE_WINDOW", self.close)
        self.events = queue.Queue()
        self.stop = threading.Event()
        self.tile = threading.Event()
        self.report_requested = threading.Event()
        self.last_report = None
        self.busy = False
        self.closing = False
        self.mode = tk.StringVar(value="local")
        self.controls = tk.StringVar()
        self.ip = tk.StringVar()
        self.code = tk.StringVar()
        self.status = tk.StringVar()
        self.ips = host_ips()
        self.last_host = self.ips[0] if self.ips else ""
        self.last_other = ""
        self.last_mode = None
        self.preferences = read_settings(PREFS)
        self.remote_code = ""
        self.buttons = {}
        area = tk.Frame(root, bg="#101928", padx=26, pady=22)
        area.pack()

        def label(value="", size=11, color="#dfefff", **opts):
            return tk.Label(
                area,
                text=value,
                font=("Segoe UI", size),
                bg="#101928",
                fg=color,
                anchor="w",
                justify="left",
                **opts,
            )

        def button(parent, text, action, primary=False):
            return tk.Button(
                parent,
                text=text,
                command=action,
                font=("Segoe UI", 11, "bold"),
                relief="flat",
                bd=0,
                padx=9,
                pady=8,
                fg="white",
                bg="#bd3146" if primary else "#25344c",
                activebackground="#3c5676",
                activeforeground="white",
                cursor="hand2",
            )

        self.updates = updates.UpdateBar(area, self)
        title = label("Solo & Link Play", 21)
        title.configure(font=("Segoe UI", 23, "bold"))
        title.pack(fill="x", pady=(0, 12))
        row = tk.Frame(area, bg="#101928")
        row.pack(fill="x", pady=(0, 14))
        for i, (mode, name) in enumerate(
            [("solo", "Solo"), ("local", "Local co-op"), ("host", "Host LAN"), ("join", "Join LAN")]
        ):
            row.columnconfigure(i, weight=1, uniform="tabs")
            btn = button(row, name, lambda m=mode: self.select(m))
            btn.grid(row=0, column=i, sticky="ew", padx=(0, 4))
            self.buttons[mode] = btn
        label("Start chapter", 10, "#9fb6d3").pack(fill="x")
        self.chapter = ttk.Combobox(area, state="readonly", font=("Segoe UI", 11), values=chapters.LABELS)
        self.chapter.current(0)
        self.chapter.pack(fill="x", pady=(4, 9))
        label("Controls", 10, "#9fb6d3").pack(fill="x")
        self.pad = ttk.Combobox(
            area, textvariable=self.controls, state="readonly", font=("Segoe UI", 11), width=56
        )
        self.pad.pack(fill="x", pady=(4, 9))
        self.pad.bind("<<ComboboxSelected>>", self.controls_changed)
        label("Display settings saved at launch", 10, "#9fb6d3").pack(fill="x")
        row = tk.Frame(area, bg="#101928")
        row.pack(fill="x", pady=(4, 10))
        self.aspect = ttk.Combobox(row, state="readonly", width=25, font=("Segoe UI", 10),
            values=("Current aspect ratio", "16:9 Arcade Safe 2", "4:3 Original"))
        self.res = ttk.Combobox(row, state="readonly", width=24, font=("Segoe UI", 10),
            values=("Current resolution", "Original", "720p", "1080p", "4K"))
        self.aspect.pack(side="left", expand=True, fill="x", padx=(0, 8))
        self.res.pack(side="left", expand=True, fill="x")
        language_row = tk.Frame(area, bg="#101928")
        language_row.pack(fill="x", pady=(0, 10))
        tk.Label(language_row, text="Game language", fg="#9fb6d3", bg="#101928",
                 font=("Segoe UI", 10)).pack(side="left", padx=(0, 12))
        self.language = ttk.Combobox(language_row, state="readonly", width=24,
                                     font=("Segoe UI", 10), values=("English", "Japanese"))
        self.language.current(1 if self.preferences.get("game_language") == "ja" else 0)
        self.language.configure(width=12)
        self.language.pack(side="left", expand=True, fill="x")
        tk.Label(language_row, text="Window mode", fg="#9fb6d3", bg="#101928",
                 font=("Segoe UI", 10)).pack(side="left", padx=12)
        self.window_mode = ttk.Combobox(language_row, state="readonly", width=14, font=("Segoe UI", 10))
        self.window_mode.pack(side="right", expand=True, fill="x")
        self.network = tk.Frame(area, bg="#101928")
        self.host_label = tk.Label(self.network, fg="#9fb6d3", bg="#101928", font=("Segoe UI", 10))
        self.host_label.grid(row=0, column=0, sticky="w")
        self.address = ttk.Combobox(
            self.network, textvariable=self.ip, values=self.ips, width=17, font=("Consolas", 11)
        )
        self.address.grid(row=1, column=0, sticky="ew", padx=(0, 10))
        tk.Label(
            self.network, text="Connection code", fg="#9fb6d3", bg="#101928", font=("Segoe UI", 10)
        ).grid(row=0, column=1, sticky="w")
        self.token = ttk.Entry(
            self.network, textvariable=self.code, width=26, font=("Consolas", 11)
        )
        self.token.grid(row=1, column=1, sticky="ew")
        self.network.columnconfigure(1, weight=1)
        self.copy = button(self.network, "Copy", self.copy_code)
        self.copy.grid(row=1, column=2, padx=(8, 0))
        self.how = label(size=10, color="#d9e7f7", height=6)
        self.how.pack(fill="x", pady=(8, 8))
        self.notice = label(size=10, color="#7de2ff", textvariable=self.status, height=2)
        self.notice.pack(fill="x")
        bar = tk.Frame(area, bg="#101928")
        bar.pack(fill="x", pady=(12, 0))
        self.go = button(bar, "Start", self.toggle, True)
        self.go.pack(side="left", fill="x", expand=True)
        self.layout = button(bar, "Arrange windows", self.tile.set)
        self.layout.pack(side="left", padx=(8, 0))
        self.layout.configure(state="disabled")
        self.report_button = button(bar, "Report", self.request_report)
        self.report_button.pack(side="left", padx=(8, 0))
        self.width = self.pad.winfo_reqwidth()
        self.notice.configure(wraplength=self.width, width=1)
        self.how.configure(wraplength=self.width, width=1)
        self.select(initial)
        root.after(100, self.poll)

    def select(self, m):
        if self.busy or self.last_mode == m:
            return
        if self.last_mode == "host":
            self.last_host = self.ip.get()
        if self.last_mode == "join":
            self.last_other, self.remote_code = self.ip.get(), self.code.get()
        self.mode.set(m)
        self.last_mode = m
        for key, b in self.buttons.items():
            b.configure(bg="#126596" if m == key else "#25344c")
        local = m == "local"
        host = m == "host"
        self.chapter["values"] = ("Host chooses the chapter",) if m=="join" else chapters.LABELS
        self.chapter.current(0)
        if m=="solo":
            self.network.pack_forget()
            self.pad["values"] = ("Use saved solo controls", "Gamepad (stick / gyro)", "Light gun (Raw Input)", "Mouse (Raw Input)")
        elif local:
            self.network.pack_forget()
            self.pad["values"] = (
                "P1 mouse   +   P2 gamepad or keyboard",
                "Two gamepads (stick / gyro)",
                "Two light guns (Raw Input)",
                "Two mice (Raw Input)",
                "Two Sinden light guns (per-window borders)",
            )
        else:
            self.pad["values"] = ("Mouse and keyboard", "Gamepad (stick / gyro)", "Light gun (Raw Input)", "Mouse (Raw Input)")
            self.network.pack(before=self.how, fill="x", pady=(0, 5))
            self.host_label.configure(text="My IPv4 address" if host else "Host IPv4 address")
            self.ip.set(self.last_host if host else self.last_other)
            self.code.set(secrets.token_urlsafe(18) if host else self.remote_code)
            self.token.configure(state="readonly" if host else "normal")
            self.copy.grid() if host else self.copy.grid_remove()
        choice = self.preferences.get(m)
        self.pad.current(int(choice) if choice in ("1", "2", "3") or (m == "local" and choice == "4") else 0)
        self.aspect.current(0)
        self.res.current(0)
        self.instructions()
        self.idle()

    def controls_changed(self, event=None):
        self.preferences[self.mode.get()] = str(self.pad.current())
        self.instructions()

    def instructions(self):
        local = self.mode.get() == "local"
        pad = self.pad.current() == 1
        mouse = "Mouse    5 to insert coin, Enter to start. Left click to shoot, right click for pedal."
        gamepad = "Gamepad    View for coin, Start to play. Aim with either stick. RT/A to shoot, LT/B for pedal."
        keys = "P2    Arrow keys, right Ctrl and right Shift. 6 to insert coin, 2 to start."
        if self.mode.get()=="solo":
            self.how.configure(text="Select Solo Play in the game. Press 5 to insert a coin and Enter to start.\n\nPress Esc and choose Input Test to check your controls before playing.")
            return
        if local:
            lines = (
                ["Use one controller per player.", gamepad]
                if pad
                else ["1P    " + mouse, keys, gamepad]
            )
        else:
            lines = [
                (
                    "Share your IPv4 address and connection code with player 2."
                    if self.mode.get() == "host"
                    else "Enter the host's IPv4 address and connection code."
                ),
                gamepad if pad else mouse,
            ]
        if self.pad.current() >= 2:
            lines = ([
                "Left-click with P1 first, then P2 to pair the devices.",
                "P1 uses 5 and Enter. P2 uses 6 and 2. Change these in the pause menu.",
            ] if local else [lines[0], mouse])
            if local and self.pad.current() == 4:
                lines[0] = "Aim inside each white border and pair P1 first, then P2."
                lines.append("Use a separate absolute mouse device for each Sinden.")
            if self.pad.current() == 2:
                lines.append("Use absolute mouse mode and calibrate each window separately.")
        self.how.configure(
            text="\n".join(lines + ["Choose Link Play on the right for P1 and on the left for P2."])
        )

    def copy_code(self):
        self.root.clipboard_clear()
        self.root.clipboard_append(self.code.get())

    def load_window_mode(self):
        mode = self.mode.get()
        folder = {"solo": "local-play", "local": "link-local-1",
                  "host": "link-lan-1", "join": "link-lan-2"}[mode]
        path = play.ROOT / "system256" / folder / play.SETTINGS
        saved = read_settings(path).get("window_mode", "0")
        self.window_modes = ("0", "2") if mode == "local" else ("0", "1", "2")
        labels = ("Borderless", "Fullscreen", "Windowed")
        self.window_mode.configure(state="readonly", values=[labels[int(n)] for n in self.window_modes])
        self.window_mode.current(self.window_modes.index(saved) if saved in self.window_modes else 0)

    def idle(self, msg=None):
        self.load_window_mode()
        self.report_button.configure(state="normal" if self.last_report else "disabled")
        self.busy = False
        for b in self.buttons.values():
            b.configure(state="normal")
        self.chapter.configure(state="disabled" if self.mode.get()=="join" else "readonly")
        self.pad.configure(state="readonly")
        self.aspect.configure(state="readonly")
        self.res.configure(state="readonly")
        self.language.configure(state="readonly")
        self.address.configure(state="normal")
        self.token.configure(state="readonly" if self.mode.get() == "host" else "normal")
        self.layout.configure(state="disabled")
        self.go.configure(
            state="normal",
            text={"solo": "Start solo", "local": "Start local co-op", "host": "Wait for player 2", "join": "Join"}[
                self.mode.get()
            ],
        )
        self.status.set(
            msg
            or (
                "The chapter selection applies to this session." if self.mode.get()=="solo" else
                "Display settings apply to both windows. Keep P1 focused for mouse input."
                if self.mode.get() == "local"
                else "Use the same game version on a trusted local network."
            )
        )

    def request_report(self):
        if self.busy:
            self.report_requested.set()
            self.status.set("Preparing report…")
        elif self.last_report:
            self.preview_report(self.last_report)

    def preview_report(self, report):
        text, saved = report
        window = tk.Toplevel(self.root, bg="#101928")
        window.title("Time Crisis 4   /   Game report")
        window.transient(self.root)
        def label(value, color, size):
            tk.Label(window, text=value, bg="#101928", fg=color, justify="left",
                     font=("Segoe UI", size)).pack(anchor="w", padx=18, pady=(10, 0))
        label("Game report", "white", 17)
        label("Review the details below. Nothing is sent automatically.", "#d9e7f7", 10)
        box = tk.Text(window, bg="#08121f", fg="#dcf3ff", relief="flat", wrap="word",
                      font=("Consolas", 10), width=76, height=16, padx=10, pady=10)
        box.pack(padx=18, pady=(12, 0), fill="both", expand=True)
        box.insert("1.0", text)
        box.configure(state="disabled")
        label("Saved in system256/reports/" + saved if saved else
              "Could not save to disk. Copy the report before closing.", "#7de2ff", 9)
        bar = tk.Frame(window, bg="#101928")
        bar.pack(fill="x", padx=18, pady=14)
        def copy():
            try:
                window.clipboard_clear()
                window.clipboard_append(text)
                btn.configure(text="Copied")
            except tk.TclError:
                btn.configure(text="Retry copy")
        def folder():
            try:
                os.startfile(play.ROOT / "system256" / "reports")
            except OSError:
                messagebox.showwarning("Reports", "Unable to open the reports folder.", parent=window)
        def action(title, callback, color="#25344c"):
            widget = tk.Button(bar, text=title, command=callback, fg="white", bg=color,
                               font=("Segoe UI", 10, "bold"), bd=0, padx=14, pady=8)
            widget.pack(side="left", padx=(0, 8))
            return widget
        btn = action("Copy report", copy, "#126596")
        if saved:
            action("Open folder", folder)
        action("Close", window.destroy)


    def toggle(self):
        if self.updates.installing:
            return
        if self.busy:
            self.stop.set()
            self.go.configure(state="disabled")
            self.status.set("Closing…")
            return
        mode = self.mode.get()
        code = self.code.get().strip()
        address = self.ip.get().strip()
        if mode in ("host", "join"):
            try:
                play.private_address(address)
            except ValueError:
                self.status.set("Enter a valid local IPv4 address.")
                return
            if not (16 <= len(code) <= 80 and code.isascii()):
                self.status.set("Check your connection code.")
                return
        try:
            if mode == "local":
                play.review_local_audio(PREFS, lambda: messagebox.askyesno(
                    "Player 2 audio", "Earlier versions muted Player 2 by default. Turn on Player 2 audio at 100%?",
                    detail="You can change this anytime in the second window under Esc > Audio > Master volume.", parent=self.root))
            play.save_choices(PREFS, {mode: str(self.pad.current()),
                                     "game_language": "ja" if self.language.current() == 1 else "en"})
        except OSError as exc:
            self.status.set(f"Unable to save input settings. {exc}")
            return
        self.controls_changed()
        display = {k: v for k, v in (("resolution", RES[self.res.current()]),
                   ("arcade_safe", ASPECT[self.aspect.current()])) if v is not None}
        display["window_mode"] = self.window_modes[self.window_mode.current()]
        self.stop.clear()
        self.tile.clear()
        self.report_requested.clear()
        self.report_button.configure(state="normal")
        self.busy = True
        for w in [*self.buttons.values(), self.chapter, self.pad, self.aspect, self.res, self.window_mode, self.language, self.address, self.token]:
            w.configure(state="disabled")
        if mode == "solo":
            controls = (("a",), ("1",), ("r",), ("d",))[self.pad.current()]
        elif mode == "local":
            controls = (("m", "k"), ("1", "2"), ("r", "r"), ("d", "d"), ("s", "s"))[self.pad.current()]
            self.layout.configure(state="normal")
        else:
            controls = (("m", "m"), ("1", "1"), ("r", "r"), ("d", "d"))[self.pad.current()]
        self.go.configure(text="End session")
        threading.Thread(
            target=self.worker, args=(mode, controls, address, code, self.chapter.current(), display), daemon=True
        ).start()

    def worker(self, *args):
        msg = "Session ended."
        try:
            play.run(*args[:4], self.stop, lambda s: self.events.put((False, s)), self.tile,
                     chapter=args[4], display=args[5], report_request=self.report_requested,
                     on_report=lambda data, show: self.events.put(("report", (data, show))))
        except Exception as exc:
            if not self.stop.is_set():
                msg = str(exc) or "Unable to start the game."
        self.events.put((True, msg))

    def poll(self):
        while not self.events.empty():
            done, msg = self.events.get_nowait()
            if done == "report":
                self.last_report, show = msg
                if show and not self.closing:
                    self.status.set("Report ready. You can copy it from the preview.")
                    self.preview_report(self.last_report)
                continue
            if done:
                if self.closing:
                    self.root.destroy()
                    return
                if self.mode.get() == "host":
                    self.code.set(secrets.token_urlsafe(18))
                self.chapter.current(0)
                self.aspect.current(0)
                self.res.current(0)
                self.idle(msg)
            elif not self.stop.is_set():
                self.status.set(msg)
        self.root.after(100, self.poll)

    def close(self):
        if self.updates.installing:
            return
        if not self.busy:
            self.root.destroy()
        else:
            self.closing = True
            self.toggle()


if __name__ == "__main__":
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.restype = ctypes.c_void_p
    lock = kernel.CreateMutexW(None, False, "Local\\TC4LinkR12")
    if not lock or ctypes.get_last_error() == 183:
        messagebox.showinfo("Link Play", "Solo & Link Play is already open.")
    else:
        ctypes.windll.user32.SetProcessDPIAware()
        app = tk.Tk()
        logo = play.ROOT / "TC4.ico"
        if logo.is_file(): app.iconbitmap(default=str(logo))
        launcher = Launcher(app, "solo" if "--solo" in sys.argv else "local")
        app.mainloop()
        if launcher.updates.restart:
            kernel.CloseHandle(ctypes.c_void_p(lock))
            try:
                subprocess.Popen([str(play.ROOT / "Play Time Crisis 4.exe")], cwd=play.ROOT)
            except OSError:
                messagebox.showinfo("Time Crisis 4", "Update installed. Open Play Time Crisis 4.exe again.")
