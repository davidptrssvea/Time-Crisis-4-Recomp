"""Time Crisis 4 Link Play launcher for Windows."""

import os
import ctypes
import queue
import secrets
import socket
import threading
import tkinter as tk
from tkinter import ttk, messagebox, filedialog
import play
import chapters
import updates
import subprocess
import sys
from tc4_display import PROFILES, read_resolution, read_settings

PREFS = play.ROOT / "system256" / "link-controls.ini"
ASPECT = (None, "1", "0", "2")
RES = (None, "original", "720p", "1080p", "4k", "6x", "performance", "uw1080", "uw1440")


# Positions are stored in link-controls.ini. Append new modes to preserve old profiles.
SOLO_CONTROLS = (
    ("Use saved solo controls", "a"),
    ("Gamepad (stick / gyro)", "1"),
    ("Light gun (Raw Input)", "r"),
    ("Mouse (Raw Input)", "d"),
    ("Keyboard (P1)", "K"),
)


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


def brand(parent, title, size):
    row = tk.Frame(parent, bg="#0b0c18")
    h = int(size * float(parent.tk.call("tk", "scaling")))
    mark = tk.Canvas(row, width=int(h*1.52), height=h, bg="#0b0c18", highlightthickness=0)
    mark.pack(side="left", padx=(0, 10))
    for i, color in enumerate(("#0076ed", "#00b8ff", "#52daff")):
        x = i * h * .42
        mark.create_polygon(x, 0, x+.33*h, 0, x+.68*h, h/2, x+.33*h, h, x, h,
                            x+.35*h, h/2, fill=color)
    tk.Label(row, text=title, font=("Segoe UI Black", size), bg="#0b0c18", fg="#fefdfa").pack(side="left")
    return row


def apply_theme(root, compact):
    style = ttk.Style(root)
    style.theme_use("clam")
    style.configure(".", background="#0b0c18", foreground="#d4e7f7", bordercolor="#2b5575",
                    lightcolor="#2b5575", darkcolor="#2b5575", troughcolor="#292743")
    style.configure("TCombobox", arrowcolor="#52daff", padding=1 if compact else 5)
    for name in ("TCombobox", "TEntry"):
        style.map(name, fieldbackground=[("disabled", "#292743"), ("!disabled", "#292743")],
                  foreground=[("disabled", "#819bb2"), ("!disabled", "#fefdfa")],
                  background=[("active", "#124d70"), ("!active", "#292743")],
                  bordercolor=[("focus", "#52daff")], selectbackground=[("!disabled", "#124d70")],
                  selectforeground=[("!disabled", "#52daff")])
    for name in ("TCheckbutton", "TRadiobutton"):
        style.map(name, background=[("active", "#292743")], foreground=[("selected", "#52daff")],
                  indicatorbackground=[("selected", "#52daff"), ("!selected", "#d4e7f7")])
    for key, color in (("background", "#292743"), ("foreground", "#fefdfa"),
                       ("selectBackground", "#124d70"), ("selectForeground", "#52daff")):
        root.option_add("*Listbox." + key, color)


# The Windows packager fills this in so older updaters can keep their file list.
AIRPORT_PNG = ""


def _art_file():
    from pathlib import Path
    base = os.environ.get("SVEA_ARTWORK") or Path(os.environ["LOCALAPPDATA"]) / "Sveakungen Arcade" / "Artwork" / "tc4"
    return Path(base) / "launcher.png"


def _art_photo(master, width, height, choose=False, settings=False):
    """Use Windows' image decoder so portable Python needs no Pillow dependency."""
    import subprocess
    import tempfile
    import tkinter as tk
    from tkinter import filedialog, messagebox
    target = _art_file()
    if settings:
        target = target.with_name("settings.png")
    if choose:
        source = filedialog.askopenfilename(parent=master, title="Choose settings artwork" if settings else "Choose launcher artwork",
                                            filetypes=[("Pictures", "*.png *.jpg *.jpeg *.bmp")])
        if not source:
            return None
    elif target.is_file():
        source = str(target)
    else:
        return None
    script = r"""
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$src=[Drawing.Image]::FromFile($env:SVEA_SOURCE)
try {
    if($env:SVEA_COPY){$src.Save($env:SVEA_COPY,[Drawing.Imaging.ImageFormat]::Png)}
    $w=[int]$env:SVEA_W
    $h=[int]$env:SVEA_H
    $out=[Drawing.Bitmap]::new($w,$h)
    $g=[Drawing.Graphics]::FromImage($out)
    $factor=[Math]::Max($w/$src.Width,$h/$src.Height)
    $a=[int]($src.Width*$factor)
    $b=[int]($src.Height*$factor)
    $g.InterpolationMode='HighQualityBicubic'
    $g.DrawImage($src,[int](($w-$a)/2),[int](($h-$b)/2),$a,$b)
    $fade=[Drawing.Drawing2D.LinearGradientBrush]::new([Drawing.Point]::new(0,0),[Drawing.Point]::new([int]($w*.58),0),[Drawing.Color]::FromArgb(245,10,14,24),[Drawing.Color]::Transparent)
    $g.FillRectangle($fade,0,0,[int]($w*.58),$h)
    $g.Dispose()
    $out.Save($env:SVEA_OUT,[Drawing.Imaging.ImageFormat]::Png)
}finally{$src.Dispose()}
"""
    try:
        if choose:
            target.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=target.parent if choose else None) as temp:
            rendered = os.path.join(temp, "render.png")
            copy = os.path.join(temp, "source.png") if choose else ""
            env = dict(os.environ, SVEA_SOURCE=source, SVEA_COPY=copy, SVEA_W=str(width),
                       SVEA_H=str(height), SVEA_OUT=rendered)
            shell = os.path.join(os.environ["SystemRoot"], "System32", "WindowsPowerShell", "v1.0", "powershell.exe")
            subprocess.run([shell, "-NoProfile", "-NonInteractive", "-Command", script], env=env,
                           creationflags=subprocess.CREATE_NO_WINDOW, check=True, timeout=20)
            photo = tk.PhotoImage(master=master, file=rendered)
            if choose:
                os.replace(copy, target)
            return photo
    except (OSError, tk.TclError, subprocess.SubprocessError):
        if choose:
            messagebox.showerror("Artwork", "Could not import that image.", parent=master)
        return None


def _desktop_scale(window):
    """Match the other launchers' 1080 x 694 client area at the current Windows DPI."""
    import ctypes as ct
    user = ct.windll.user32
    dpi = user.GetDpiForWindow(ct.c_void_p(window.winfo_id())) / 96 or 1
    rect = (ct.c_long * 4)()
    user.SystemParametersInfoW(48, 0, ct.byref(rect), 0)
    width = min(window.winfo_screenwidth(), rect[2] - rect[0])
    height = min(window.winfo_screenheight(), rect[3] - rect[1])
    fit = min(dpi, (width - 48*dpi)/1080, (height - 84*dpi)/694)
    scale = max(0.375, int(fit * 16) / 16)
    x = rect[0] + max(0, round((width - 1080*scale - 16*dpi)/2))
    y = rect[1] + max(0, round((height - 694*scale - 38*dpi)/2))
    window.geometry(f"+{x}+{y}")
    window.resizable(False, False)
    hwnd = ct.c_void_p(user.GetParent(ct.c_void_p(window.winfo_id())))
    dark = ct.c_int(1)
    ct.windll.dwmapi.DwmSetWindowAttribute(hwnd, 20, ct.byref(dark), 4)
    return scale


def _desktop_photo(master, photo, scale):
    import tkinter as tk
    from fractions import Fraction
    factor = Fraction(scale / 2)
    result = tk.PhotoImage(master=master)
    result.tk.call(str(result), "copy", str(photo), "-zoom", factor.numerator,
                   "-subsample", factor.denominator)
    return result

class StartPage(tk.Canvas):
    """Arcade home view. The existing controls own all session settings."""
    def __init__(self, owner):
        self.app = owner
        root = owner.root
        self.scale = _desktop_scale(root)
        super().__init__(root, bg="#0b0c18", highlightthickness=0, takefocus=True,
                         width=self.px(1080), height=self.px(694))
        try:
            photo = (tk.PhotoImage(master=root, data=AIRPORT_PNG) if AIRPORT_PNG else
                     tk.PhotoImage(master=root, file=str(os.path.join(os.path.dirname(__file__), "airport.png"))))
            self.art = _desktop_photo(root, photo, self.scale)
        except tk.TclError:
            self.art = None
        if os.environ.get("SVEA_HIDE_DEFAULTS") == "1":
            self.art = None
        self.default_art = self.art
        self.art = _art_photo(self, self.px(1016), self.px(390)) or self.art
        self.bind("<Motion>", self.hover)
        self.bind("<Leave>", lambda e: self.highlight(-1))
        self.bind("<Button-1>", self.press)
        self.bind("<ButtonRelease-1>", self.release)
        for key in ("Tab", "Right", "Down", "Shift-Tab", "Left", "Up"):
            self.bind("<"+key+">", lambda e, step=-1 if key in ("Left", "Up", "Shift-Tab") else 1:
                      self.move_focus(step))
        for key in ("Return", "space"):
            self.bind("<"+key+">", self.activate)
        self.bind("<Escape>", lambda e: owner.close())

    def px(self, value):
        return round(value*self.scale)

    def label(self, x, y, text, size=15, color="#e2effb", font="Segoe UI", anchor="w"):
        return self.create_text(self.px(x), self.px(y), text=text, fill=color, anchor=anchor,
                                font=(font, -max(8, self.px(size))))

    def rect(self, x, y, w, h, fill, edge="", radius=8):
        r = radius
        points = (x+r,y, x+w-r,y, x+w,y, x+w,y+r, x+w,y+h-r, x+w,y+h,
                  x+w-r,y+h, x+r,y+h, x,y+h, x,y+h-r, x,y+r, x,y)
        return self.create_polygon(*map(self.px, points), fill=fill, outline=edge, smooth=True)

    def button(self, x, y, w, h, text, command, fill="", edge="", color="#e2effb", size=15):
        shape = self.rect(x, y, w, h, fill, edge)
        self.label(x+w/2, y+h/2, text, size, color, "Segoe UI Semibold", "center")
        self.targets.append((x, y, x+w, y+h, shape, edge, command))

    def highlight(self, index):
        self.active = index
        self.configure(cursor="hand2" if index >= 0 else "")
        for i, (_, _, _, _, shape, edge, _) in enumerate(self.targets):
            self.itemconfigure(shape, outline="#a4ebff" if i == index else edge)

    def hit(self, event):
        x, y = event.x/self.scale, event.y/self.scale
        return next((i for i, (l, t, r, b, *_) in enumerate(self.targets)
                     if l <= x <= r and t <= y <= b), -1)

    def hover(self, event):
        self.highlight(self.hit(event))

    def press(self, event):
        self.focus_set()
        self.pressed = self.hit(event)

    def release(self, event):
        index = self.hit(event)
        if index >= 0 and index == self.pressed:
            self.targets[index][-1]()
        self.pressed = -1

    def move_focus(self, step):
        self.highlight((self.active+step) % len(self.targets))
        return "break"

    def activate(self, event):
        self.targets[max(0, self.active)][-1]()
        return "break"

    def change_art(self, reset=False):
        if reset:
            _art_file().unlink(missing_ok=True)
            self.art = self.default_art
        else:
            self.art = _art_photo(self, self.px(1016), self.px(390), True) or self.art
        self.render()

    def render(self):
        self.delete("all")
        self.targets = []
        self.active = self.pressed = -1
        app = self.app
        mode = app.mode.get()
        cyan, edge = "#52daff", "#514c70"
        semi = "Segoe UI Semibold"
        self.rect(0, 0, 1080, 73, "#0e0f1d", "#34324c", 0)
        for i, color in enumerate(("#0076ed", "#00b8ff", "#9cebff")):
            x = 31+i*14
            self.create_polygon(*map(self.px, (x,22,x+10,22,x+21,37,x+10,52,x,52,x+11,37)), fill=color)
        self.label(93, 30, "TC4", 20, "#ffffff", "Segoe UI Black")
        self.label(94, 52, "A R C A D E", 11, cyan)
        self.rect(217, 70, 90, 3, cyan, radius=0)
        self.rect(32, 95, 1016, 390, "#0b2137", edge, 17)
        if self.art:
            self.create_image(self.px(540), self.px(290), image=self.art)
            # Round the image corners without requiring a third-party image library.
            for x, dx in ((32, 1), (1048, -1)):
                for y, dy in ((95, 1), (485, -1)):
                    mask = [(0,0), (19,0), (10,2), (5,5), (2,10), (0,19)]
                    self.create_polygon(*[v for a,b in mask for v in (self.px(x+a*dx),self.px(y+b*dy))],
                                        fill="#0b0c18")
            self.rect(32, 95, 1016, 390, "", edge, 17)
        self.label(61, 134, "NETWORK PLAY" if mode in ("host", "join") else "LOCAL PLAY", 12, cyan, semi)
        self.label(59, 168, "Time Crisis 4", 33, "#ffffff", "Segoe UI Black")
        free = app.arcade["free_play"] == "1"
        hint = ("Press the pedal to start." if free else "Press 5 for credit and Enter to start.")
        detail = "Select Solo Play at the title screen."
        if mode == "local":
            detail = "Use one input device per player."
        elif mode in ("host", "join"):
            hint, detail = "Check the link settings on both PCs.", "Start the host before joining."
        self.label(61, 302, hint, 14)
        self.label(61, 323, detail, 14)
        self.button(61, 347, 306, 53, "▷   "+app.go["text"], app.start_session, cyan, "#92eaff", "#0b0c18", 18)
        self.button(61, 410, 148, 44, "Two players" if mode == "solo" else "Solo play",
                    lambda: app.settings("local" if mode == "solo" else "solo"), "#292743", edge)
        self.button(219, 410, 148, 44, "LAN play", lambda: app.settings("join" if mode == "join" else "host"),
                    "#292743", edge)
        self.button(61, 211, 306, 68, "", app.settings, "#151429", edge)
        self.label(81, 244, "▤", 23, cyan)
        self.label(119, 231, "GAME MODE", 11, "#b2cfe7")
        label = {"solo": "Solo  /  Player "+("2" if app.solo_right.get() else "1"),
                 "local": "Local co-op", "host": "LAN co-op  /  Host", "join": "LAN co-op  /  Join"}[mode]
        self.label(119, 254, label, 15, "#ffffff", semi)
        self.label(338, 244, "›", 24)
        self.button(212, 12, 100, 48, "▷   Play", lambda: self.highlight(0), color=cyan)
        self.button(312, 12, 162, 48, "▤   Game mode", app.settings)
        self.button(474, 12, 138, 48, "⚙   Settings", app.settings)
        self.button(612, 12, 105, 48, "?   Help", app.help)
        self.button(370, 504, 132, 32, "Artwork", self.change_art, "#201f36", "#494463", size=14)
        self.button(512, 504, 132, 32, "Reset art", lambda: self.change_art(True), "#201f36", "#494463", size=14)
        self.button(968, 12, 82, 48, "Quit    ×", app.close)
        self.label(32, 522, "Quick guide", 20, "#ffffff", semi)
        self.button(879, 503, 173, 39, "View controls    ↗", app.controls_view, color=cyan)
        for x, w, key, action in ((32,55,"5","Credit"), (219,78,"Enter","Start"), (411,95,"Left click","Shoot"),
                                  (637,110,"Right click","Pedal"), (910,61,"Esc","Pause")):
            self.rect(x, 560, w, 40, "#292743", edge)
            self.label(x+w/2, 580, key, 14, "#ffffff", semi, "center")
            self.label(x+w+12, 580, action, 14)
        self.rect(32, 637, 1016, 1, "#264561", radius=0)
        level = play.DIFFICULTY[int(app.arcade["difficulty"])].split(None, 1)[1]
        resolution = app.res.get() if app.res.current() > 0 else app.saved_resolution
        self.label(32, 664, f"{resolution}    /    {level}    /    "+("Free Play" if free else "Coins"), 13)
        self.label(1048, 664, "TIME CRISIS 4    /    ARCADE", 12, "#a1c3de", anchor="e")
        if hasattr(app.updates, "button"):
            self.button(358, 645, 241, 36, app.updates.button["text"], app.updates.click, size=13)
        if hasattr(app, "coffee"):
            self.button(599, 645, 160, 36, "Buy me a coffee", app.coffee, size=13)
        if app.chapter.current() > 0:
            self.label(32, 617, app.chapter.get(), 13, cyan)



class Launcher:
    def __init__(self, root, initial="local"):
        self.root = root
        # Keep the action bar on screen on 640x480 cabinets.
        self.compact = root.winfo_screenheight() <= 720 or root.winfo_screenwidth() <= 800
        if self.compact:
            root.tk.call("tk", "scaling", 1.1)
        apply_theme(root, self.compact)
        self.direct = False
        root.title("Time Crisis 4   •   Solo & Link Play")
        root.configure(background="#0b0c18")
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
        self.home = StartPage(self)
        px = self.home.px
        self.shell = tk.Canvas(root, width=px(1080), height=px(694), bg="#0b0c18", highlightthickness=0)
        shell = self.shell
        def text(x, y, value, size, color, face="Segoe UI Semibold"):
            shell.create_text(px(x), px(y), text=value, anchor="w", fill=color, font=(face, -px(size)))
        shell.create_rectangle(0, 0, px(1080), px(73), fill="#0e0f1d", outline="#34324c")
        for i, color in enumerate(("#0076ed", "#00b8ff", "#9cebff")):
            x = 31+i*14
            shell.create_polygon(*map(px, (x,22,x+10,22,x+21,37,x+10,52,x,52,x+11,37)), fill=color)
        text(93, 30, "TC4", 20, "#ffffff", "Segoe UI Black")
        text(94, 52, "A R C A D E", 11, "#52daff")
        text(349, 36, "Settings", 17, "#52daff")
        shell.create_rectangle(px(330), px(70), px(430), px(73), fill="#52daff", outline="")
        shell.create_rectangle(px(32), px(95), px(306), px(235), fill="#292743", outline="")
        self.thumb = shell.create_image(px(169), px(165), anchor="center")
        text(32, 259, "ARCADE   /   GAME MODE", 13, "#52daff")
        shell.create_rectangle(px(330), px(95), px(1048), px(605), fill="#191a2b", outline="#284965")
        text(354, 124, "Session settings", 23, "#ffffff")
        shell.create_line(px(32), px(622), px(1048), px(622), fill="#514c70")
        self.scroller = scroll = tk.Canvas(shell, highlightthickness=0, bg="#191a2b")
        scroll.place(x=px(353), y=px(150), width=px(658), height=px(440))
        scrollbar = ttk.Scrollbar(shell, orient="vertical", command=scroll.yview)
        def position(first, last):
            scrollbar.set(first, last)
            if float(first) <= 0 and float(last) >= 1:
                scrollbar.place_forget()
            else:
                scrollbar.place(x=px(1018), y=px(150), width=px(17), height=px(440))
        scroll.configure(yscrollcommand=position, yscrollincrement=max(1, px(12)))
        area = tk.Frame(scroll, bg="#191a2b")
        self.form = scroll.create_window(0, 0, anchor="nw", window=area, width=px(658))
        area.bind("<Configure>", lambda e: scroll.configure(scrollregion=scroll.bbox("all")))
        def wheel(event):
            if scroll.winfo_ismapped() and event.widget.winfo_toplevel() == root:
                scroll.yview_scroll(-int(event.delta / 40), "units")
        root.bind("<MouseWheel>", wheel, add="+")
        def reveal(event):
            node = event.widget
            while node is not None and node != area:
                node = getattr(node, "master", None)
            if node == area:
                top = event.widget.winfo_rooty() - scroll.winfo_rooty()
                bottom = top + event.widget.winfo_height() - scroll.winfo_height()
                offset = min(0, top) or max(0, bottom)
                if offset:
                    scroll.yview_moveto((scroll.canvasy(0)+offset)/max(1,area.winfo_height()))
        root.bind("<FocusIn>", reveal, add="+")

        def label(value="", size=11, color="#fefdfa", **opts):
            return tk.Label(
                area,
                text=value,
                font=("Segoe UI", -px(size+5)),
                bg="#191a2b",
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
                font=("Segoe UI Semibold", -px(16)),
                relief="flat",
                bd=0,
                padx=9,
                pady=3 if self.compact else 8,
                fg="#0b0c18" if primary else "#d4e7f7",
                bg="#52daff" if primary else "#292743",
                activebackground="#124d70",
                activeforeground="white",
                cursor="hand2",
            )

        self.updates = updates.UpdateBar(area, self)
        self.arcade = play.arcade_choices(self.preferences)
        self.make_button = button
        def command(x, y, width, title, action):
            control = button(shell, title, action)
            control.configure(font=("Segoe UI Semibold", -px(16)), padx=0, pady=0)
            control.place(x=px(x), y=px(y), width=px(width), height=px(43))
            return control
        self.back = command(207, 15, 98, "‹ Play", self.show_home)
        command(744, 15, 154, "Settings art", lambda: self.settings_art(choose=True))
        command(910, 15, 138, "Reset art", lambda: self.settings_art(reset=True))
        self.arcade_button = command(32, 541, 274, "Arcade settings", self.arcade_settings)
        row = tk.Frame(shell, bg="#0b0c18")
        row.place(x=px(32), y=px(282), width=px(274), height=px(232))
        for i, (mode, name) in enumerate(
            [("solo", "Solo"), ("local", "Local co-op"), ("host", "Host LAN"), ("join", "Join LAN")]
        ):
            row.rowconfigure(i, weight=1, uniform="tabs")
            row.columnconfigure(0, weight=1)
            btn = button(row, name, lambda m=mode: self.select(m))
            btn.grid(row=i, column=0, sticky="nsew", pady=(0, px(8)))
            self.buttons[mode] = btn
        chapter_label = label("Start chapter", 10, "#a1c3de")
        chapter_label.pack(fill="x")
        self.split_button = tk.Button(chapter_label, text="Split-screen & guns...", command=self.split_settings,
            bg="#292743", fg="white", bd=0, pady=0, font=("Segoe UI", -px(13)), cursor="hand2")
        self.preset = False
        self.solo_right = tk.BooleanVar(value=self.preferences.get("solo_side") == "2")
        self.side_toggle = tk.Checkbutton(chapter_label, text="Play as P2", variable=self.solo_right,
            bg="#191a2b", fg="#fefdfa", selectcolor="#124d70", activebackground="#292743",
            activeforeground="white", bd=0, highlightthickness=0, pady=0, font=("Segoe UI", -px(13)))
        self.chapter = ttk.Combobox(area, state="readonly", font=("Segoe UI", -px(15)), values=chapters.LABELS)
        self.chapter.current(0)
        self.chapter.pack(fill="x", pady=(4, 9))
        label("Controls", 10, "#a1c3de").pack(fill="x")
        self.pad = ttk.Combobox(
            area, textvariable=self.controls, state="readonly", font=("Segoe UI", -px(15)), width=56
        )
        self.pad.pack(fill="x", pady=(4, 9))
        self.pad.bind("<<ComboboxSelected>>", self.controls_changed)
        display_label = label("Display", 10, "#a1c3de")
        display_label.pack(fill="x")
        self.output_enabled = tk.BooleanVar()
        self.output_toggle = tk.Checkbutton(display_label, text="MAME / HOTR", variable=self.output_enabled,
            bg="#191a2b", fg="#fefdfa", selectcolor="#124d70", activebackground="#292743",
            activeforeground="white", bd=0, highlightthickness=0, pady=0, font=("Segoe UI", -px(13)))
        self.output_toggle.pack(side="right")
        self.low_latency = tk.BooleanVar(value=self.preferences.get("low_latency") == "1")
        self.latency_toggle = tk.Checkbutton(display_label, text="Low Latency", variable=self.low_latency,
            bg="#191a2b", fg="#fefdfa", selectcolor="#124d70", activebackground="#292743",
            activeforeground="white", bd=0, highlightthickness=0, pady=0, font=("Segoe UI", -px(13)))
        self.latency_toggle.pack(side="right", padx=(0, 10))
        row = tk.Frame(area, bg="#191a2b")
        row.pack(fill="x", pady=(4, 10))
        self.aspect = ttk.Combobox(row, state="readonly", width=16, font=("Segoe UI", -px(14)),
            values=("Current aspect ratio", "16:9 Arcade Safe 2", "4:3 Original", "21:9 Solo (Preview)"))
        self.res = ttk.Combobox(row, state="readonly", width=24, font=("Segoe UI", -px(14)),
            values=("Current resolution", "Original", "720p", "1080p", "4K", "6x (3840 x 2688)", "Performance (Original)", "2560 x 1080", "3440 x 1440"))
        self.aspect.pack(side="left", expand=True, fill="x", padx=(0, 8))
        self.res.pack(side="left", expand=True, fill="x")
        language_row = tk.Frame(area, bg="#191a2b")
        language_row.pack(fill="x", pady=(0, 10))
        tk.Label(language_row, text="Game language", fg="#a1c3de", bg="#191a2b",
                 font=("Segoe UI", -px(14))).pack(side="left", padx=(0, 12))
        self.language = ttk.Combobox(language_row, state="readonly", width=24,
                                     font=("Segoe UI", -px(14)), values=tuple(play.LANGUAGES.values()))
        self.language.current(tuple(play.LANGUAGES).index(self.arcade["game_language"]))
        self.language.configure(width=12)
        self.language.pack(side="left", expand=True, fill="x")
        tk.Label(language_row, text="Window mode", fg="#a1c3de", bg="#191a2b",
                 font=("Segoe UI", -px(14))).pack(side="left", padx=12)
        self.window_mode = ttk.Combobox(language_row, state="readonly", width=14, font=("Segoe UI", -px(14)))
        self.window_mode.configure(width=16)
        self.window_mode.pack(side="right", expand=True, fill="x")
        self.window_mode.bind("<<ComboboxSelected>>", self.show_background)
        self.bezel_row = tk.Frame(area, bg="#191a2b")
        self.bezel_choose = button(self.bezel_row, "Background...", self.choose_background)
        self.bezel_choose.pack(side="left")
        self.bezel_clear = button(self.bezel_row, "Remove", lambda: self.save_background(""))
        self.bezel_clear.pack(side="right")
        self.bezel_label = tk.Label(self.bezel_row, bg="#191a2b", fg="#d4e7f7",
                                    font=("Segoe UI", -px(14)), anchor="w", width=1)
        self.bezel_label.pack(side="left", fill="x", expand=True, padx=10)
        self.network = tk.Frame(area, bg="#191a2b")
        self.host_label = tk.Label(self.network, fg="#a1c3de", bg="#191a2b", font=("Segoe UI", -px(14)))
        self.host_label.grid(row=0, column=0, sticky="w")
        self.address = ttk.Combobox(
            self.network, textvariable=self.ip, values=self.ips, width=17, font=("Consolas", 11)
        )
        self.address.grid(row=1, column=0, sticky="ew", padx=(0, 10))
        tk.Label(
            self.network, text="Connection code", fg="#a1c3de", bg="#191a2b", font=("Segoe UI", -px(14))
        ).grid(row=0, column=1, sticky="w")
        self.token = ttk.Entry(
            self.network, textvariable=self.code, width=26, font=("Consolas", 11)
        )
        self.token.grid(row=1, column=1, sticky="ew")
        self.network.columnconfigure(1, weight=1)
        self.copy = button(self.network, "Copy", self.copy_code)
        self.copy.grid(row=1, column=2, padx=(8, 0))
        self.how = label(size=10, color="#d4e7f7", height=6)
        self.how.pack(fill="x", pady=(8, 8))
        self.notice = label(size=10, color="#7ce5c3", textvariable=self.status, height=2)
        self.notice.pack(fill="x")
        bar = tk.Frame(shell, bg="#0b0c18")
        bar.place(x=px(32), y=px(637), width=px(1016), height=px(46))
        self.go = button(bar, "Start", self.toggle, True)
        self.go.pack(side="left", fill="x", expand=True)
        self.layout = button(bar, "Arrange windows", self.tile.set)
        self.layout.pack(side="left", padx=(8, 0))
        self.layout.configure(state="disabled")
        self.report_button = button(bar, "Report", self.request_report)
        self.report_button.pack(side="left", padx=(8, 0))
        self.width = px(648)
        self.notice.configure(wraplength=self.width, width=1)
        self.how.configure(wraplength=self.width, width=1)
        self.area = area
        self.custom_thumb = _art_photo(shell, px(274), px(140), settings=True)
        self.select(initial)
        root.bind("<Escape>", lambda event: self.show_home() if event.widget.winfo_toplevel() == root else None)
        self.show_home()
        root.after(100, self.poll)

    def show_home(self):
        if self.busy or self.updates.installing:
            return
        self.scroller.itemconfigure(self.form, state="hidden")
        self.shell.pack_forget()
        self.home.render()
        self.home.pack()
        self.home.focus_set()

    def settings_art(self, choose=False, reset=False):
        px = self.home.px
        if reset:
            try:
                _art_file().with_name("settings.png").unlink(missing_ok=True)
            except OSError as exc:
                messagebox.showerror("Settings art", str(exc), parent=self.root)
                return
            self.custom_thumb = None
        if choose:
            self.custom_thumb = _art_photo(self.shell, px(274), px(140), True, True) or self.custom_thumb
        self.thumb_photo = self.custom_thumb
        if not self.thumb_photo and self.home.art:
            self.thumb_photo = self.home.art.subsample(4, 4)
        self.shell.itemconfigure(self.thumb, image=self.thumb_photo or "")

    def settings(self, mode=None):
        if self.updates.installing:
            return
        self.home.pack_forget()
        if mode:
            self.select(mode)
        self.settings_art()
        self.shell.pack()
        self.scroller.itemconfigure(self.form, state="normal")
        self.scroller.yview_moveto(0)
        self.back.focus_set()

    def start_session(self):
        if self.updates.installing:
            return
        self.settings()
        self.toggle()

    def game_modes(self):
        self.settings()
        self.buttons[self.mode.get()].focus_set()

    def controls_view(self):
        self.settings()
        self.pad.focus_set()

    def help(self):
        messagebox.showinfo("Time Crisis 4  /  Quick guide",
            "Choose Game mode for solo, local co-op or LAN. Settings includes chapter select, "
            "input devices, display and arcade options.\n\n"
            "With default mouse controls, left-click to shoot and hold the right button to leave cover. "
            "Release to reload. Press Esc during play for the pause menu and Input Test.", parent=self.root)

    def select(self, m):
        if self.busy or self.last_mode == m:
            return
        if self.last_mode == "host":
            self.last_host = self.ip.get()
        if self.last_mode == "join":
            self.last_other, self.remote_code = self.ip.get(), self.code.get()
        if m == "solo":
            self.side_toggle.place(relx=1, rely=.5, anchor="e")
        else:
            self.side_toggle.place_forget()
        self.preset = False
        self.split_button.place_forget()
        if m == "local":
            self.split_button.place(relx=1, rely=.5, anchor="e")
        self.mode.set(m)
        self.last_mode = m
        for key, b in self.buttons.items():
            b.configure(bg="#52daff" if m == key else "#292743", fg="#0b0c18" if m == key else "#d4e7f7")
        local = m == "local"
        host = m == "host"
        self.chapter["values"] = ("Host chooses the chapter",) if m=="join" else chapters.LABELS
        self.chapter.current(0)
        if m=="solo":
            self.network.pack_forget()
            self.pad["values"] = tuple(name for name, _ in SOLO_CONTROLS)
        elif local:
            self.network.pack_forget()
            self.pad["values"] = (
                "P1 mouse   +   P2 gamepad or keyboard",
                "Two gamepads (stick / gyro)",
                "Two light guns (Raw Input)",
                "Two mice (Raw Input)",
                "Two Sinden light guns (per-window borders)",
                "Shared keyboard (P1 and P2)",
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
        self.pad.current(next((i for i in range(len(self.pad["values"])) if str(i) == choice), 0))
        self.aspect.current(0)
        self.res.current(0)
        self.instructions()
        self.idle()

    def arcade_settings(self):
        if self.busy or self.updates.installing:
            return
        win = tk.Toplevel(self.root)
        win.title("Arcade settings")
        win.transient(self.root)
        win.resizable(False, False)
        bg = "#0b0c18"
        win.configure(bg=bg, padx=12, pady=5 if self.compact else 18)

        def label(text, size=10, color="#fefdfa"):
            return tk.Label(win, text=text, font=("Segoe UI", size), fg=color, bg=bg, justify="left")

        brand(win, "Arcade settings", 14 if self.compact else 19).grid(row=0, columnspan=2, sticky="w")
        label("Applies to Solo and both local players. Match settings on both PCs for LAN.",
              10, "#a1c3de").grid(row=1, columnspan=2, pady=(2, 14), sticky="w")

        card = tk.Frame(win, bg="#292743", highlightbackground="#2b5575", highlightthickness=1,
                        padx=8 if self.compact else 16, pady=4 if self.compact else 10)
        card.grid(row=2, columnspan=2, sticky="ew")
        card.columnconfigure(1, weight=1)

        def field(row, name, values, index):
            tk.Label(card, text=name, font=("Segoe UI", 10), bg="#292743", fg="#d4e7f7").grid(
                row=row, column=0, sticky="w", padx=(0, 12))
            options = tk.Frame(card, bg="#292743")
            options.grid(row=row, column=1, sticky="ew", pady=2 if self.compact else 5)
            selected = tk.IntVar(win, value=index)
            buttons = []

            def refresh(*_):
                for i, button in enumerate(buttons):
                    active = i == selected.get()
                    button.configure(bg="#124d70" if active else "#292743",
                                     fg="#52daff" if active else "#d4e7f7",
                                     highlightbackground="#52daff" if active else "#2b5575")
            for i, value in enumerate(values):
                options.columnconfigure(i, uniform="choices", weight=1)
                button = tk.Button(options, text=value, command=lambda i=i: selected.set(i),
                                   font=("Segoe UI", 9 if self.compact else 10), relief="flat", bd=0,
                                   cursor="hand2", padx=4 if self.compact else 10, pady=1 if self.compact else 6,
                                   highlightthickness=1, highlightcolor="#52daff",
                                   activeforeground="#52daff", activebackground="#124d70")
                button.grid(row=0, column=i, padx=2, sticky="ew")
                buttons.append(button)
            selected.trace_add("write", refresh)
            refresh()
            return selected, buttons[index]

        credit, first = field(0, "Credits", ("Insert coins", "Free Play"), int(self.arcade["free_play"]))
        difficulty, _ = field(1, "Difficulty", [v.split(None, 1)[1] for v in play.DIFFICULTY],
                              int(self.arcade["difficulty"]))
        lives, _ = field(2, "Starting lives", play.LIVES, play.LIVES.index(self.arcade["lives"]))
        hide_aim, _ = field(3, "Crosshairs", ("Show", "Hide for both players"),
                            int(self.preferences.get("hide_aim") == "1"))
        # Keep edits local to this dialog until Save settings.
        sights = {}
        png_row = tk.Frame(card, bg="#292743")
        png_row.grid(row=5, columnspan=2, sticky="ew", pady=2)

        def picker(player):
            key = f"crosshair_p{player}"
            value = tk.StringVar(win, value=self.preferences.get(key, ""))
            sights[key] = value

            def refresh():
                name = os.path.basename(value.get())
                if len(name) > 16:
                    name = name[:9] + "..." + name[-4:]
                choose.configure(text=f"P{player}  {name or 'Choose PNG...'}")
                clear.configure(state="normal" if value.get() else "disabled")

            def select():
                path = filedialog.askopenfilename(parent=win, title=f"Player {player} crosshair",
                                                  filetypes=[("PNG images", "*.png")])
                if not path:
                    return
                png = play.crosshair_png(path)
                try:
                    if png is None:
                        raise ValueError
                    tk.PhotoImage(master=win, file=str(png), format="png")
                except (ValueError, tk.TclError):
                    messagebox.showerror("Invalid crosshair", "Choose a PNG up to 512 \u00d7 512 pixels.", parent=win)
                    return
                value.set(str(png))
                refresh()

            def remove():
                value.set("")
                refresh()

            choose = self.make_button(png_row, "", select)
            choose.pack(side="left", expand=True, fill="x", padx=2)
            clear = self.make_button(png_row, "Clear", remove)
            clear.pack(side="left", padx=(0, 6))
            refresh()

        picker(1)
        picker(2)
        label("After saving, start a game and select Custom PNG under Esc > Controls > Crosshair.",
              9, "#a1c3de").grid(row=6, columnspan=2, sticky="w")
        starts = ("off", "solo", "local")
        startup = self.preferences.get("direct_start", "off")
        direct, _ = field(4, "Startup", ("Launcher", "Solo", "Local co-op"),
                          starts.index(startup) if startup in starts else 0)
        label("Hold Shift at startup to return to the launcher.", 9, "#a1c3de").grid(row=7, columnspan=2, sticky="w")

        def save():
            changes = dict(hide_aim="1" if hide_aim.get() else "0", direct_start=starts[direct.get()],
                           free_play=str(credit.get()), difficulty=str(difficulty.get()),
                           lives=play.LIVES[lives.get()], game_language=tuple(play.LANGUAGES)[self.language.current()])
            changes.update({key: value.get() for key, value in sights.items()
                            if value.get() != self.preferences.get(key, "")})
            try:
                play.save_choices(PREFS, changes)
            except OSError as exc:
                messagebox.showerror("Could not save arcade settings", str(exc), parent=win)
                return
            self.preferences.update(changes)
            self.arcade.update(play.arcade_choices(changes))
            self.instructions()
            win.destroy()

        def service():
            win.destroy()
            self.select("solo")
            self.toggle(operator=True)

        bar = tk.Frame(win, bg=bg)
        bar.grid(row=8, columnspan=2, sticky="ew", pady=4 if self.compact else 14)
        self.make_button(bar, "Save settings", save, True).pack(side="right")
        self.make_button(bar, "Cancel", win.destroy).pack(side="right", padx=8)
        ttk.Separator(win).grid(row=9, columnspan=2, sticky="ew")
        label("Cabinet diagnostics", 13).grid(row=10, columnspan=2, sticky="w", pady=3 if self.compact else 12)
        label("Opens a separate Solo session. Use Up / Down and Enter.\n"
              "Quit via Esc. Changes in Test Menu are temporary.\n"
              "Link and battery warnings can appear on PC.", 10, "#a1c3de").grid(
                  row=11, columnspan=2, sticky="w")
        self.make_button(win, "Open Test Menu", service).grid(row=12, columnspan=2, sticky="w", pady=(10, 0))
        win.bind("<Escape>", lambda event: win.destroy())
        win.update_idletasks()
        x = self.root.winfo_rootx() + (self.root.winfo_width() - win.winfo_width()) // 2
        y = self.root.winfo_rooty() + (self.root.winfo_height() - win.winfo_height()) // 2
        win.geometry(f"+{max(0, x)}+{max(0, y)}")
        win.grab_set()
        first.focus_set()

    def split_settings(self):
        if self.busy or self.updates.installing:
            return
        win = tk.Toplevel(self.root)
        win.title("Local co-op")
        win.transient(self.root)
        win.configure(bg="#0b0c18", padx=12, pady=10)
        win.resizable(False, False)
        def note(text):
            tk.Label(win, text=text, bg="#0b0c18", fg="#fefdfa", justify="left").pack(anchor="w", pady=3)
        def row():
            line = tk.Frame(win, bg="#0b0c18")
            line.pack(fill="x", pady=4)
            return line
        def preset():
            self.pad.current(2)
            self.controls_changed()
            self.aspect.current(2)
            self.window_mode.current(self.window_modes.index("fill"))
            self.show_background()
            self.preset = True
            win.destroy()
            self.status.set("Ready for Raw Input, 4:3 and Fill. Start local co-op to save.")
        brand(win, "Local co-op", 14).pack(anchor="w", pady=(0, 6))
        self.make_button(win, "Use recommended Sinden setup", preset, True).pack(fill="x")
        note("Two raw inputs, 4:3, Fill, no in-game borders. Use a desktop border.")
        full = tk.BooleanVar(value=self.preferences.get("full_raster") == "1")
        ttk.Checkbutton(row(), text="Full 5x raster at 4K (higher GPU load)", variable=full).pack(side="left")
        note("4K defaults to 3x per view. The 6x preset always uses 6x.")
        code = "s" if self.pad.current() == 4 else "r"
        name = "Sinden per-window" if code == "s" else "Raw Input"
        note(f"{name}   /   Edit the selected pair")
        path = PREFS.parent / "link-local-1" / ("sinden-pair.bin" if code == "s" else "raw-pair.bin")
        def pairing(swap):
            try:
                if swap:
                    data = path.read_bytes() if path.is_file() else b""
                    if len(data) != 16:
                        messagebox.showinfo("Pair devices first", "Pair both devices in local co-op first.", parent=win)
                        return
                    temp = path.with_suffix(".tmp")
                    temp.write_bytes(data[8:] + data[:8])
                    temp.replace(path)
                else:
                    path.unlink(missing_ok=True)
            except OSError as exc:
                messagebox.showerror("Could not change pairing", str(exc), parent=win)
                return
            result.set("Players swapped." if swap else "Pair P1 first, then P2 on next start.")
        line = row()
        for title, swap in (("Swap P1 / P2", True), ("Forget pairing", False)):
            self.make_button(line, title, lambda s=swap: pairing(s)).pack(side="left", padx=4)
        result = tk.StringVar(value="Pairing changes take effect immediately for the next game.")
        tk.Label(win, textvariable=result, bg="#0b0c18", fg="#7ce5c3").pack(anchor="w")
        axes = {}
        for side in (1, 2):
            key = f"{code}_axes_{side}"
            value = self.preferences.get(key, "0")
            flags = int(value) if value in tuple("01234567") else 0
            line = row()
            tk.Label(line, text=f"P{side}", bg="#0b0c18", fg="white").pack(side="left", padx=5)
            axes[key] = []
            for bit, title in enumerate(("Swap X/Y", "Invert X", "Invert Y")):
                var = tk.BooleanVar(value=bool(flags & (1 << bit)))
                ttk.Checkbutton(line, text=title, variable=var).pack(side="left", padx=3)
                axes[key].append(var)
        def save():
            changes = {key: str(sum(int(var.get()) << bit for bit, var in enumerate(group)))
                       for key, group in axes.items()}
            changes["full_raster"] = str(int(full.get()))
            try:
                play.save_choices(PREFS, changes)
            except OSError as exc:
                messagebox.showerror("Could not save settings", str(exc), parent=win)
                return
            self.preferences.update(changes)
            win.destroy()
        line = row()
        self.make_button(line, "Save settings", save, True).pack(side="right")
        self.make_button(line, "Close", win.destroy).pack(side="right", padx=5)
        win.bind("<Escape>", lambda event: win.destroy())
        win.grab_set()

    def controls_changed(self, event=None):
        if event:
            self.preset = False
        self.preferences[self.mode.get()] = str(self.pad.current())
        self.instructions()

    def instructions(self):
        local = self.mode.get() == "local"
        pad = self.pad.current() == 1
        mouse = "Mouse    5 to insert coin, Enter to start. Left click to shoot, right click for pedal."
        gamepad = "Gamepad    View for coin, Start to play. Aim with either stick. RT/A to shoot, LT/B for pedal."
        keys = "P2    Arrow keys, right Ctrl and right Shift. 6 to insert coin, 2 to start."
        free = self.arcade["free_play"] == "1"
        if free:
            mouse = "Mouse    Left click to shoot, right click for pedal."
            gamepad = "Gamepad    Aim with either stick. RT/A to shoot, LT/B for pedal."
            keys = "P2    Arrow keys, right Ctrl and right Shift."
        if self.mode.get()=="solo":
            if SOLO_CONTROLS[self.pad.current()][1] == "K":
                start = "Free Play. Press the pedal to start." if free else "5 for coin, Enter to start."
                lines = [start + " Select Solo Play.",
                         "WASD to aim, left Ctrl to shoot, left Shift for the pedal."]
                if not self.compact:
                    lines.extend(["", "Remap keys under Esc > Controls > Player 1 > Bindings > Keyboard.",
                                  "Check your keys under Esc > Input Test > Shared keyboard."])
                self.how.configure(height=2 if self.compact else 6, text="\n".join(lines))
                return
            start = "Free Play is on. Press the pedal alone to start." if free else "Press 5 to insert a coin and Enter to start."
            extra = "Esc for Input Test." if self.compact else "\nPress Esc and choose Input Test to check your controls before playing."
            self.how.configure(height=2 if self.compact else 4, text=f"{start} Select Solo Play in the game.\n{extra}")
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
                "Use the pedal for each player." if free else
                "P1 uses 5 and Enter. P2 uses 6 and 2. Change these in the pause menu.",
            ] if local else [lines[0], mouse])
            if local and self.pad.current() == 4:
                lines[0] = "Aim inside each border. First setup: click P1, then P2."
                lines.append("Use a separate absolute mouse device for each Sinden.")
            if local and self.pad.current() == 2:
                lines[0] = "Click each device. First setup: P1 first, then P2."
            if self.pad.current() == 2:
                lines.append("Use absolute mouse mode and calibrate each window separately.")
        if local and self.pad.current() == 5:
            lines = ["P1    WASD, left Ctrl and left Shift. 5 for coin, Enter to start.",
                     keys, "Remap each player under Esc > Controls > Bindings > Keyboard."]
        if self.compact:
            if not local:
                self.how.configure(text="", height=1)
                return
            self.how.configure(height=2)
            lines = ["Free Play. " + lines[0] if free else lines[0]]
        if free and not self.compact:
            lines.insert(0, "Free Play is on. Press the pedal alone to start.")
        self.how.configure(
            text="\n".join(lines + ["Choose Link Play on the right for P1 and on the left for P2."])
        )

    def copy_code(self):
        self.root.clipboard_clear()
        self.root.clipboard_append(self.code.get())

    def show_background(self, event=None):
        if self.mode.get() != "local" or self.window_modes[self.window_mode.current()] != "fit":
            self.bezel_row.pack_forget()
            return
        self.bezel_row.pack(before=self.how, fill="x", pady=(2 if self.compact else 6, 0))
        value = self.preferences.get("bezel_image", "")
        image = play.bezel_path(value)
        label = image.name if image else ("Image missing or unsupported" if value else "Black bars (default)")
        self.bezel_label.configure(text=label if len(label) <= 32 else label[:16] + "..." + label[-13:])
        self.bezel_choose.configure(state="normal")
        self.bezel_clear.configure(state="normal" if value else "disabled")

    def choose_background(self):
        image = filedialog.askopenfilename(parent=self.root, title="Choose a split-screen background",
                                           filetypes=[("Images", tuple("*" + x for x in play.BEZEL_TYPES))])
        if image:
            path = play.bezel_path(image)
            if path:
                self.save_background(str(path))
            else:
                self.status.set("Choose a PNG, JPEG or BMP file on a local drive.")

    def save_background(self, value):
        choices = {"bezel_image": value, "split_screen": "fit"}
        try:
            play.save_choices(PREFS, choices)
        except OSError:
            self.status.set("Unable to save the background. Check the installation folder permissions.")
            return
        self.preferences.update(choices)
        self.show_background()

    def load_window_mode(self):
        mode = self.mode.get()
        folder = {"solo": "local-play", "local": "link-local-1",
                  "host": "link-lan-1", "join": "link-lan-2"}[mode]
        path = play.ROOT / "system256" / folder / play.SETTINGS
        self.saved_resolution = PROFILES[read_resolution(path)][0]
        saved = read_settings(path).get("window_mode", "0")
        self.output_enabled.set(read_settings(path).get("cabinet_outputs") == "1")
        self.output_toggle.configure(state="normal")
        self.latency_toggle.configure(state="normal")
        self.window_modes = ("0", "2", "fit", "fill") if mode == "local" else ("0", "1", "2")
        split = read_settings(PREFS).get("split_screen")
        if mode == "local" and split in ("fit", "fill"):
            saved = split
        labels = ("Borderless", "Fullscreen", "Windowed")
        self.window_mode.configure(state="readonly", values=[labels[int(n)] if n.isdigit() else f"Fullscreen Split-Screen ({n.title()})" for n in self.window_modes])
        self.window_mode.current(self.window_modes.index(saved) if saved in self.window_modes else 0)

    def idle(self, msg=None):
        self.load_window_mode()
        self.show_background()
        self.report_button.configure(state="normal" if self.last_report else "disabled")
        self.busy = False
        for b in self.buttons.values():
            b.configure(state="normal")
        self.chapter.configure(state="disabled" if self.mode.get()=="join" else "readonly")
        self.pad.configure(state="readonly")
        self.aspect.configure(state="readonly")
        self.res.configure(state="readonly")
        self.language.configure(state="readonly")
        self.arcade_button.configure(state="normal")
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
        window = tk.Toplevel(self.root, bg="#0b0c18")
        window.title("Time Crisis 4   /   Game report")
        window.transient(self.root)
        def label(value, color, size):
            tk.Label(window, text=value, bg="#0b0c18", fg=color, justify="left",
                     font=("Segoe UI", size)).pack(anchor="w", padx=18, pady=(10, 0))
        label("Game report", "white", 17)
        label("Review the details below. Nothing is sent automatically.", "#d4e7f7", 10)
        box = tk.Text(window, bg="#08121f", fg="#dcf3ff", relief="flat", wrap="word",
                      font=("Consolas", 10), width=76, height=16, padx=10, pady=10)
        box.pack(padx=18, pady=(12, 0), fill="both", expand=True)
        box.insert("1.0", text)
        box.configure(state="disabled")
        label("Saved in system256/reports/" + saved if saved else
              "Could not save to disk. Copy the report before closing.", "#7ce5c3", 9)
        bar = tk.Frame(window, bg="#0b0c18")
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
        def action(title, callback, color="#292743"):
            widget = tk.Button(bar, text=title, command=callback, fg="white", bg=color,
                               font=("Segoe UI", 10, "bold"), bd=0, padx=14, pady=8)
            widget.pack(side="left", padx=(0, 8))
            return widget
        btn = action("Copy report", copy, "#124d70")
        if saved:
            action("Open folder", folder)
        action("Close", window.destroy)


    def toggle(self, operator=False):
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
            window = self.window_modes[self.window_mode.current()]
            choices = {"low_latency": str(int(self.low_latency.get())), mode: str(self.pad.current()), "game_language": tuple(play.LANGUAGES)[self.language.current()]}
            if mode == "solo":
                choices["solo_side"] = "2" if self.solo_right.get() else "1"
            if mode == "local":
                choices["split_screen"] = window if window in ("fit", "fill") else "off"
            if mode in ("solo", "local"):
                choices["last_arcade_mode"] = mode
            play.save_choices(PREFS, choices)
        except OSError as exc:
            self.status.set(f"Unable to save input settings. {exc}")
            return
        self.controls_changed()
        display = {k: v for k, v in (("resolution", RES[self.res.current()]),
                   ("arcade_safe", ASPECT[self.aspect.current()])) if v is not None}
        if mode == "local" and self.preset and self.pad.current() == 2:
            display["border"] = "0"
            self.preset = False
        display["cabinet_outputs"] = str(int(self.output_enabled.get()))
        self.output_toggle.configure(state="disabled")
        self.latency_toggle.configure(state="disabled")
        if window.isdigit():
            display["window_mode"] = window
        self.stop.clear()
        self.tile.clear()
        self.report_requested.clear()
        self.report_button.configure(state="normal")
        self.busy = True
        for w in [*self.buttons.values(), self.chapter, self.pad, self.aspect, self.res, self.window_mode, self.language, self.arcade_button, self.address, self.token,
                  self.bezel_choose, self.bezel_clear]:
            w.configure(state="disabled")
        if mode == "solo":
            controls = (SOLO_CONTROLS[self.pad.current()][1],)
        elif mode == "local":
            controls = (("m", "k"), ("1", "2"), ("r", "r"), ("d", "d"), ("s", "s"), ("K", "K"))[self.pad.current()]
            self.layout.configure(state="normal")
        else:
            controls = (("m", "m"), ("1", "1"), ("r", "r"), ("d", "d"))[self.pad.current()]
        self.go.configure(text="End session")
        threading.Thread(
            target=self.worker, args=(mode, controls, address, code, self.chapter.current(), display, operator), daemon=True
        ).start()

    def worker(self, *args):
        msg = "Session ended."
        try:
            play.run(*args[:4], self.stop, lambda s: self.events.put((False, s)), self.tile,
                     chapter=args[4], display=args[5], operator=args[6], report_request=self.report_requested,
                     on_report=lambda data, show: self.events.put(("report", (data, show))))
        except Exception as exc:
            if not self.stop.is_set():
                msg = str(exc) or "Unable to start the game."
        self.events.put((True, msg))

    def poll(self):
        if hasattr(self.updates, "button") and self.home.winfo_ismapped():
            caption = self.updates.button["text"]
            if caption != getattr(self, "_last_update_caption", caption):
                self.home.render()
            self._last_update_caption = caption
        while not self.events.empty():
            done, msg = self.events.get_nowait()
            if done == "report":
                self.last_report, show = msg
                if show and not self.closing:
                    self.status.set("Report ready. You can copy it from the preview.")
                    self.preview_report(self.last_report)
                continue
            if done:
                if self.direct and msg != "Session ended.":
                    self.direct = False
                    self.root.deiconify()
                if self.closing or self.direct:
                    self.root.destroy()
                    return
                if self.mode.get() == "host":
                    self.code.set(secrets.token_urlsafe(18))
                self.chapter.current(0)
                self.aspect.current(0)
                self.res.current(0)
                self.idle(msg)
                if msg == "Session ended.":
                    self.show_home()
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


def startup_mode(preferences, request):
    preferred = preferences.get("direct_start")
    if request == "menu":
        return None
    if request == "direct":
        recent = preferences.get("last_arcade_mode", preferred)
        return recent if recent in ("solo", "local") else "solo"
    return preferred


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
        startup = startup_mode(read_settings(PREFS), os.environ.get("SVEA_LAUNCH_MODE"))
        direct = startup in ("solo", "local") and (os.environ.get("SVEA_LAUNCH_MODE") == "direct"
                  or not ctypes.windll.user32.GetAsyncKeyState(0x10) & 0x8000)
        if direct:
            app.withdraw()
        launcher = Launcher(app, startup if direct else "solo")
        if direct:
            launcher.direct = True
            launcher.toggle()
            if not launcher.busy:
                launcher.direct = False
                app.deiconify()
        app.mainloop()
        if launcher.updates.restart:
            kernel.CloseHandle(ctypes.c_void_p(lock))
            try:
                subprocess.Popen([str(play.ROOT / "Play Time Crisis 4.exe")], cwd=play.ROOT)
            except OSError:
                messagebox.showinfo("Time Crisis 4", "Update installed. Open Play Time Crisis 4.exe again.")
