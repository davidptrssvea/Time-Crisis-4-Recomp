"""Start real interactive TC4 cabinets with independent profiles and shared link transport."""

import re
import sys
import secrets
from collections import deque
import ctypes as C
import configparser
from ctypes import wintypes as W
from pathlib import Path
import os
import shutil
import socket
import subprocess as sp
import time
import tempfile
import chapters
from linknet import sync_chapter, session, PORT, private_address, authenticate, Relay, RING, U32

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tc4_shader_cache import prepare_cache  # noqa: E402
from tc4_display import SETTINGS, pause_environment, read_settings  # noqa: E402


UPDATE_NOTICE = None
LANGUAGES = {"en": "English", "ja": "Japanese", "es": "Spanish"}
DIFFICULTY = ("A   Very easy", "B   Easy", "C   Medium", "D   Hard", "E   Very hard")
LIVES = tuple(str(i) for i in range(1, 10))


def arcade_choices(prefs):
    def choice(key, options, default):
        value = prefs.get(key)
        return value if value in options else default
    return {
        "game_language": choice("game_language", LANGUAGES, "en"),
        "free_play": choice("free_play", ("0", "1"), "0"),
        "lives": choice("lives", LIVES, "3"),
        "difficulty": choice("difficulty", ("0", "1", "2", "3", "4"), "2"),
    }


def crosshair_png(value):
    """Match the native loader's PNG header and size limits before decoding."""
    path = Path(value)
    if not path.is_absolute() or path.suffix.lower() != ".png":
        return None
    try:
        if not path.is_file():
            return None
        with path.open("rb") as stream:
            header = stream.read(24)
    except (OSError, ValueError):
        return None
    if (len(header) == 24 and header[:16] == b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR"
            and all(1 <= int.from_bytes(header[i:i+4], "big") <= 512 for i in (16, 20))):
        return path
    return None


def installation():
    return ROOT/'disk.chd', ROOT/'chdr.dll', ROOT, ROOT/'resources'


def profile(side, local, session_name, controls, *, home=None):
    base = ROOT / "system256"
    home = home or base / (("link-local-" if local else "link-lan-") + str(side))
    home.mkdir(exist_ok=True)
    for folder in ("mc0", "rom0"):
        if not (home / folder).exists():
            shutil.copytree(ROOT / folder, home / folder)
    (home / "mc1").mkdir(exist_ok=True)
    for src in (ROOT / "TC4LOAD-with-firmware.elf", base / "vpn3-guest.dll"):
        shutil.copyfile(src, home / src.name)
    settings = home / SETTINGS
    solo = base / "local-play" / SETTINGS
    if not settings.exists():
        values = solo.read_text(encoding="utf-8-sig").splitlines() if solo.exists() else []
        if local:
            values = [line for line in values if not line.startswith("resolution=")]
            values.append("resolution=1080p")
            if side == 2:
                values = [line for line in values if not line.startswith(("master=", "sight=", "keys_", "coin=", "start=", "shoot=", "reload="))]
                values += ["master=100", "sight=red-square"]
        existing = {line.partition("=")[0].strip() for line in values}
        for key, default in (("arcade_safe", 1), ("hd_ui", 0), ("vsync", 1), ("aa", 1), ("af", 16)):
            if key not in existing:
                values.append(f"{key}={default}")
        settings.write_text("\n".join(values) + "\n", encoding="utf-8")
    disk, chdr, bins, resources = installation()
    env = {
        k: v
        for k, v in os.environ.items()
        if not k.startswith(("VPN3_", "KZGS_", "PS2X_", "OVERRIDE_", "TC4_"))
    }
    env.update(pause_environment(settings))
    if UPDATE_NOTICE and not (local and side == 2):
        env["TC4_UPDATE_NOTICE"] = UPDATE_NOTICE
    # The pause menu rewrites cabinet settings. Keep the language with the
    # launcher preferences so both local players always use the same choice.
    options = read_settings(base / "link-controls.ini")
    # Slot zero is the current cabinet, even in a linked P2 window.
    # Solo keeps its P1 controls when playing the right-hand camera.
    for player, variable in ((side, "VPN3_CUSTOM_CROSSHAIR"), (3 - side, "VPN3_P2_CUSTOM_CROSSHAIR")):
        png = crosshair_png(options.get(f"crosshair_p{player}", ""))
        if png:
            env[variable] = str(png)
    if not session_name and not local:
        # Solo and its two-seat Input Test share the local cabinet pairings.
        pairs = base / "link-local-1"
        pairs.mkdir(exist_ok=True)
        use_sinden = options.get("local") == "4"
        if not (pairs / "raw-pair.bin").exists():
            use_sinden = True
        env["TC4_SOLO_PAIR"] = "s" if use_sinden and (pairs / "sinden-pair.bin").exists() else "r"
    if not session_name and options.get("solo_side") == "2":
        env["TC4_SOLO_P2"] = "1"
    if options.get("low_latency") == "1":
        env["TC4_LOW_LATENCY"] = "1"
    if options.get("hide_aim") == "1":
        env["TC4_HIDE_AIM"] = "1"
    prefs = arcade_choices(options)
    env.update({"TC4_" + key.upper(): value for key, value in prefs.items()})
    env.update(
        VPN3_PLAY="1",
        VPN3_ARCADE_SRAM=str(home / "tc4-backup.bin"),
        VPN3_ASPECT_RATIO="4:3",
        VPN3_PAUSE_SETTINGS=str(settings),
        VPN3_SCREENSHOT_DIR=str(home / "screenshots"),
        VPN3_DAEMON_IRX=str(home / "rom0" / "DAEMON"),
        TC4_TEST_INET_BACKOFF="1",
        TC4_TEST_ORIGINAL_FILEIO="1",
        TC4_TEST_HDD=str(disk),
        TC4_TEST_CHDR=str(chdr),
        TC4_TEST_ARCADE_IO="1",
        TC4_SUPER_SYSTEM256="1",
        TC4_TEST_KZVU0="1",
        PS2X_VU1_KZVU="1",
        TC4_TEST_SHARE_VU1="1",
        PS2X_VIF1_THREAD="1",
        PS2X_VIF1_SHARE_VU_RAM="1",
        PS2X_KZGS="1",
        PS2X_KZGS_CACHE=str(prepare_cache(home)),
        PS2X_KZGS_RESOURCES=str(resources),
        PATH=str(bins) + os.pathsep + env["PATH"],
        TC4_LINK_SIDE=str(side),
        TC4_LINK_ID=session_name,
        VPN3_PLAYER_MODE="3",
    )
    if not session_name:
        for key in ("TC4_LINK_SIDE", "TC4_LINK_ID", "VPN3_PLAYER_MODE"):
            env.pop(key, None)
        env.update(pause_environment(settings))
    # Older P1 profiles contain an unused copy of the old P2 keyboard bank.
    # No P1 keyboard bindings could be edited until the four directions existed.
    if side == 1 and (local or not session_name) and "VPN3_KEYS_AIM_LEFT" not in env:
        for key, old in (("SHOOT", "345"), ("RELOAD", "344"), ("COIN", "54"), ("START", "50")):
            name = "VPN3_KEYS_" + key
            if env.get(name) == old:
                del env[name]
    if local and side == 2 and "VPN3_KEYS_START" not in env:
        # Migrate the original shared shortcuts once. Respect later edits.
        for key, default, second in (("COIN","53","54"), ("START","257","50")):
            name = "VPN3_BIND_" + key
            if env.get(name, default) == default and second not in [
                v for k,v in env.items() if k.startswith("VPN3_BIND_")
            ]:
                env[name] = second
    if local:
        env["TC4_LINK_LOCAL"] = "1"
        if controls in ("r", "s"):
            axes = options.get(f"{controls}_axes_{side}", "0")
            if axes in tuple("01234567"):
                env["TC4_GUN_AXES"] = axes
        split = options.get("split_screen")
        if split == "fit":
            image = bezel_path(options.get("bezel_image", ""))
            if image:
                env["TC4_BEZEL"] = str(image)
        if split in ("fit", "fill"):
            env["TC4_SPLIT_SCREEN"] = split
            if options.get("full_raster") == "1":
                env["TC4_FULL_RASTER"] = "1"
        if split in ("fit", "fill") or env["VPN3_WINDOW_MODE"] == "1":
            env["VPN3_WINDOW_MODE"] = "0"
    if controls in ("m", "1", "2", "k", "K", "r", "d", "s"):
        env["TC4_LINK_INPUT"] = controls
    return home, env


user = C.windll.user32
user.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
user.SetWindowPos.argtypes = [W.HWND, W.HWND, C.c_int, C.c_int, C.c_int, C.c_int, W.UINT]
user.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
user.SetForegroundWindow.argtypes = [W.HWND]


def windows(pid):
    found = []

    def visit(hwnd, _):
        p = W.DWORD()
        user.GetWindowThreadProcessId(hwnd, C.byref(p))
        if p.value == pid and user.IsWindowVisible(hwnd):
            title = C.create_unicode_buffer(256)
            user.GetWindowTextW(hwnd, title, 256)
            if "Time Crisis" in title.value:
                found.append(hwnd)
        return True

    user.EnumWindows(C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)(visit), 0)
    return found


user.GetForegroundWindow.restype = W.HWND
user.GetWindowLongW.argtypes = [W.HWND, C.c_int]


def split_rects(width, height):
    middle = width // 2
    return ((0, 0, middle, height), (middle, 0, width - middle, height))


def split_focus(handles, previous):
    # Cover the taskbar only while a cabinet has focus. Alt+Tab releases both.
    active = user.GetForegroundWindow() in handles
    for hwnd in handles:
        # Windows can defer the first z-order change during window creation.
        if previous is None:
            user.SetWindowPos(hwnd, -2, 0, 0, 0, 0, 0x13)
        if bool(user.GetWindowLongW(hwnd, -20) & 8) != active:
            user.SetWindowPos(hwnd, -1 if active else -2, 0, 0, 0, 0, 0x13)
    return active


def arrange(games, borderless=False, split=False):
    if split:
        pair = [windows(game.pid) for game in games]
        if not all(pair):
            return ()
        handles = tuple(group[0] for group in pair)
        rects = split_rects(user.GetSystemMetrics(0), user.GetSystemMetrics(1))
        for hwnd, rect in zip(handles, rects):
            user.SetWindowPos(hwnd, 0, *rect, 0x14)
        user.SetForegroundWindow(handles[0])
        return handles
    work = W.RECT()
    user.SystemParametersInfoW(48, 0, C.byref(work), 0)
    width = (work.right - work.left) // 2
    height = min(work.bottom - work.top, round(width * 9 / 16) + (0 if borderless else 37))
    top = (work.bottom + work.top - height) // 2
    for i, game in enumerate(games):
        for hwnd in windows(game.pid):
            user.SetWindowPos(hwnd, 0, work.left + i * width, top, width, height, 0x14)
    for hwnd in windows(games[0].pid):
        user.SetForegroundWindow(hwnd)


def connect(host, address, code, stop, status):
    address = private_address(address)
    if host:
        with socket.socket() as listener:
            listener.bind((address, PORT))
            listener.listen(1)
            listener.settimeout(0.35)
            status(f"Waiting for player 2 at {address}  ·  TCP {PORT}")
            while not stop.is_set():
                try:
                    conn, _ = listener.accept()
                except socket.timeout:
                    continue
                try:
                    return conn, authenticate(conn, code, True)
                except (OSError, ValueError):
                    conn.close()
                    status("Connection refused. Waiting for player 2.")
            raise InterruptedError()
    sock = socket.create_connection((address, PORT), timeout=7)
    try:
        return sock, authenticate(sock, code, False)
    except Exception:
        sock.close()
        raise


def review_local_audio(prefs, offer):
    """Old releases created local P2 muted. Ask once since a saved zero can be intentional."""
    if read_settings(prefs).get("local_p2_audio_checked") == "1":
        return
    settings = prefs.parent / "link-local-2" / SETTINGS
    if read_settings(settings).get("master") == "0" and offer():
        save_choices(settings, {"master": "100"})
    save_choices(prefs, {"local_p2_audio_checked": "1"})


BEZEL_TYPES = (".png", ".jpg", ".jpeg", ".bmp")


def bezel_path(value):
    path = Path(value)
    if not path.is_absolute() or path.drive.startswith("\\\\") or path.suffix.lower() not in BEZEL_TYPES:
        return None
    try:
        return path if path.is_file() else None
    except (OSError, ValueError):
        return None


def save_choices(path, choices):
    """Update just the requested settings. Keep custom keys, comments and controls."""
    if not choices:
        return
    lines = path.read_text(encoding="utf-8-sig").splitlines() if path.exists() else []
    lines = [line for line in lines if line.partition("=")[0].strip() not in choices]
    lines.extend(f"{key}={value}" for key, value in choices.items())
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, mode="w", encoding="utf-8", delete=False) as f:
        tmp = Path(f.name)
        f.write("\n".join(lines) + "\n")
    try:
        tmp.replace(path)
    finally:
        tmp.unlink(missing_ok=True)


def apply_display(home, env, choices):
    valid = {"cabinet_outputs": ("0", "1"), "border": ("0", "50", "100", "150"), "window_mode": ("0", "1", "2"), "arcade_safe": ("0", "1", "2"), "resolution": ("original", "720p", "1080p", "4k", "6x", "uw1080", "uw1440")}
    if not choices:
        return
    # A one-time preset, not a persistent override of the pause menu.
    performance = choices.get("resolution") == "performance"
    if performance:
        choices = dict(choices, resolution="original")
    if any(v not in valid.get(k, ()) for k, v in choices.items()):
        raise ValueError("Invalid display setting")
    if performance:
        save_choices(home / SETTINGS, dict(choices, aa="0", af="0", sharpness="0", crt="0", show_fps="1"))
        env.update(VPN3_AA="off", VPN3_AF="0", VPN3_SHARPNESS="0", VPN3_CRT="off", VPN3_SHOW_FPS="1")
    else:
        save_choices(home / SETTINGS, choices)
    for k, v in choices.items():
        env["VPN3_SINDEN_BORDER" if k == "border" else "VPN3_" + k.upper()] = v


# The launcher runs separately from the native game. Keep reports small and
# reconstruct every field from known values rather than copying the raw log.
class _Counters(C.Structure):
    _fields_ = [("cb", W.DWORD), ("faults", W.DWORD), ("peak", C.c_size_t),
                ("working", C.c_size_t), ("rest", C.c_size_t * 6)]


def _usage(game):
    handle = W.HANDLE(game._handle)
    counters = _Counters()
    counters.cb = C.sizeof(counters)
    times = [C.c_ulonglong() for _ in range(4)]
    if not C.windll.psapi.GetProcessMemoryInfo(handle, C.byref(counters), counters.cb):
        return "memory unavailable"
    text = f"RAM {counters.working >> 20} MiB (peak {counters.peak >> 20})"
    if C.windll.kernel32.GetProcessTimes(handle, *(C.byref(t) for t in times)):
        text += f", cumulative CPU {(times[2].value + times[3].value)/10000000:.1f}s"
    return text


def guest_diagnostic(home, code):
    # Only use the known loader marker or a direct integrity status. A generic
    # exit code of 2 also occurs on unrelated failures.
    error = None
    if code == 2:
        try:
            with (home / "link.log").open("rb") as f:
                marker = re.search(rb"^Could not load the locally compiled guest \(Win32 (\d{1,10})\)\.", f.read(8192), re.M)
            if marker:
                error = int(marker[1])
        except OSError:
            pass
    elif code is not None and code & 0xffffffff == 0xc0e90002:
        error = 4551
    if error is None:
        return ""
    if error in (4551, 1260, 577, 0xc0e90002):
        return (f"Windows blocked or could not verify vpn3-guest.dll (error {error}). "
                "Check Windows Security and the CodeIntegrity Operational log for event 3077. "
                "Smart App Control or an administrator policy may apply. "
                "Keep protections enabled. Share the report only. The DLL contains locally recompiled game code.")
    return (f"Windows could not load vpn3-guest.dll (error {error}). "
            "Check the installation and its dependencies. Do not share the locally compiled DLL.")


def _metrics(home):
    try:
        with (home / "link.log").open("rb") as f:
            start = f.read(131072)
            f.seek(max(0, f.seek(0, 2) - 131072))
            tail = f.read().decode("ascii", "replace")
    except OSError:
        return ["Performance log unavailable"]
    lines = []
    output_log = start.decode("ascii", "replace") + "\n" + tail
    for marker, message in (
        ("Restored arcade save from disk", "Cabinet backup loaded"),
        ("Saved arcade data to disk", "Cabinet backup written"),
        ("Saving is unavailable for this instance", "Cabinet backup is read-only. Check for another session."),
        ("Ignored an invalid arcade save file", "Invalid cabinet backup"),
        ("Could not save arcade data to disk", "Could not write cabinet backup"),
    ):
        if "[VPN3 SRAM] " + marker in output_log:
            lines.append(message)
    if "[GS] Local Low Latency:" in output_log:
        lines.append("Local Low Latency: late gun sampling, two-frame queue")
    if "[TC4 OUTPUT] Listening" in output_log:
        lines.append("Cabinet outputs listening")
    if "[TC4 OUTPUT] TCP client connected." in output_log:
        lines.append("Cabinet TCP client connected")
    if "[TC4 OUTPUT] Could not listen" in output_log:
        lines.append("Cabinet output port unavailable")
    for seat in (1, 2):
        counts = re.findall(rf"(?m)^\[TC4 OUTPUT\] P{seat} events=(\d{{1,10}})\r?$", output_log)
        if counts:
            lines.append(f"P{seat} output events observed >= {max(map(int, counts))}")
    adapter = re.search(rb"(?m)^\[GS\] D3D11: Adapter: ((?:NVIDIA|AMD|Intel|Microsoft|Radeon)[A-Za-z0-9 ().+-]{1,72})\r?$", start)
    if adapter:
        lines.append("D3D11 adapter " + adapter[1].decode("ascii"))
    for m in list(re.finditer(
            r"\[perf\] vsync=(\d+) guest_vps=([\d.]+) host_fps=([\d.]+) black_frames=(\d+)"
            r"[^\n]{0,135}?audio_rate=([\d.]+) audio_underruns=\+(\d+) audio_dropped_frames=\+(\d+)", tail))[-6:]:
        lines.append("tick {} | guest {} | host {} fps | black {} | audio {} Hz | underruns +{} | drops +{}".format(*m.groups()))
    waits = re.findall(r"\[TC4 GS perf\] frame=(\d+) idle_ms=([\d.]+) queue_wait_ms=([\d.]+) ring_wait_ms=([\d.]+)", tail)
    if waits:
        lines.append("GS at tick {} (ms per 300 ticks) | idle {} | queue wait {} | ring wait {}".format(*waits[-1]))
    for component in ("game", "gpu"):
        samples = re.findall(r"\[perf-" + component + r"\] vsync=(\d+) (?:swaps|completed)=(\d+) (?:swap|gs)_fps=([\d.]+)", tail)
        if samples:
            lines.append(component + " tick {} | frames {} | {} fps".format(*samples[-1]))
    for flag in ("DXGI_ERROR_DEVICE_REMOVED", "DXGI_ERROR_DEVICE_HUNG", "DXGI_ERROR_DEVICE_RESET",
                 "[main] fatal exception", "[run] window close requested", "[run] exiting loop"):
        if flag in tail:
            lines.append(flag)
    return lines or ["No frame statistics yet"]


class SessionReport:
    def __init__(self, mode, chapter):
        self.mode, self.chapter = mode, chapter
        self.started = self.next_sample = time.monotonic()
        self.stalled = {}
        self.history = deque(maxlen=6)
        self.flagged = False
        self.last = None

    def snapshot(self, games, jobs, reason):
        version = Path(__file__).with_name("version.txt")
        try:
            build = version.read_text("ascii").strip()
        except (OSError, UnicodeError):
            build = ""
        if not re.fullmatch(r"\d{1,6}\.\d{1,6}\.\d{1,6}", build):
            build = "local build"
        win = sys.getwindowsversion()
        lines = [f"Time Crisis 4 | {build} | {reason}",
                 f"Windows build {win.build} | {self.mode} | {int(time.monotonic()-self.started)}s elapsed",
                 "Start selection: " + chapters.LABELS[self.chapter]]
        for number, (game, (home, env)) in enumerate(zip(games, jobs), 1):
            side = 2 if self.mode == "join" else number
            code = game.returncode
            state = "running" if code is None else f"exit 0x{code & 0xffffffff:08X}"
            lines.extend(["", f"P{side} | {state}"])
            diagnostic = guest_diagnostic(home, code)
            if diagnostic:
                lines.append(diagnostic)
            options = ["LOW_LATENCY=" + ("1" if env.get("TC4_LOW_LATENCY") == "1" else "0")]
            for key in ("TC4_GAME_LANGUAGE", "TC4_FREE_PLAY", "TC4_DIFFICULTY", "TC4_LIVES",
                        "TC4_OPERATOR_TEST", "TC4_SPLIT_SCREEN", "VPN3_CABINET_OUTPUTS", "VPN3_RESOLUTION", "VPN3_WINDOW_MODE", "VPN3_ARCADE_SAFE",
                        "VPN3_VSYNC", "VPN3_AA", "VPN3_AF", "VPN3_SHARPNESS", "VPN3_BLOOM", "VPN3_CRT", "VPN3_HD_UI", "VPN3_PLAYER_MODE"):
                value = env.get(key, "")
                if value in (*LANGUAGES, "fit", "fill", "fxaa", "off", "original", "720p", "1080p", "4k",
                             "6x", "uw1080", "uw1440", "arcade", "soft", "sharp", "royale", "sd", "dx") or re.fullmatch("[0-9]{1,3}", value):
                    options.append(key.split("_", 1)[1] + "=" + value)
            lines.append("Launch: " + " ".join(options))
            lines.extend(_metrics(home))
        lines.extend(["", "Recent process samples"] + list(self.history))
        text = "\n".join(lines)
        saved = None
        try:
            folder = ROOT / "system256" / "reports"
            folder.mkdir(exist_ok=True)
            name = time.strftime("TC4-%Y%m%d-%H%M%S-") + secrets.token_hex(3) + ".txt"
            with (folder / name).open("x", encoding="utf-8") as f:
                f.write(text + "\n")
            saved = name
        except OSError:
            pass  # The preview and clipboard must also work on a read-only disk.
        self.last = (text, saved)

    def sample(self, games, jobs, now):
        if self.flagged or now < self.next_sample:
            return False
        self.next_sample = now + 3
        states = []
        blocked = []
        for i, game in enumerate(games):
            side = 2 if self.mode == "join" else i + 1
            handles = windows(game.pid)
            hung = any(user.IsHungAppWindow(W.HWND(h)) for h in handles)
            if hung:
                if now - self.stalled.setdefault(i, now) >= 12:
                    blocked.append(f"P{side}")
            else:
                self.stalled.pop(i, None)
            state = "not responding" if hung else "responsive" if handles else "no window"
            states.append(f"P{side} {state}, {_usage(game)}")
        self.history.append(f"{int(now-self.started)}s | " + " | ".join(states))
        if blocked:
            self.snapshot(games, jobs, "Window not responding: " + ", ".join(blocked))
            self.flagged = True
            return True
        return False


def run(mode, controls, address, code, stop, status, tile, display=None, chapter=0, report_request=None, on_report=None, operator=False):
    solo = mode == "solo"
    local = mode == "local"
    sides = [1, 2] if local else [2 if mode == "join" else 1]
    exe = ROOT / "tc4load-system256-r14.exe"
    for path in (exe, ROOT / "tc4link.dll"):
        if not path.is_file():
            raise FileNotFoundError(f"{path.name} is missing. Check the installation and Windows Security history.")
    name, mm = session()
    games = []
    relay = None
    sock = None
    try:
        status("Preparing game…")
        if solo:
            jobs = [profile(1, False, "", controls[0], home=ROOT/"system256"/"local-play")]
        else:
            jobs = [profile(i, local, name, controls[i - 1]) for i in sides]
        if not local and not solo:
            status("Connecting…")
            sock, keys = connect(mode == "host", address, code, stop, status)
            chapter = sync_chapter(sock, keys, mode=="host", chapter, len(chapters.ENTRIES))
            relay = Relay(sock, keys, mm, sides[0])
            relay.start()
        if operator and solo:
            jobs[0][1].pop("TC4_SOLO_P2", None)
            jobs[0][1]["TC4_OPERATOR_TEST"] = "1"
            chapter = 0
            status("Test Menu   •   Up / Down to select, Enter to confirm. Esc to quit.")
        else:
            status("Starting game  ·  " + chapters.LABELS[chapter])
        for home, _ in jobs:
            chapters.select(home, chapter)
        report = SessionReport(mode, chapter)
        for home, env in jobs:
            env["PS2X_PERF_LOG"] = "1"
            if stop.is_set():
                return
            apply_display(home, env, display)
            with (home / "link.log").open("wb") as log:
                p = sp.Popen(
                    [exe, home / "TC4LOAD-with-firmware.elf"],
                    cwd=home,
                    env=env,
                    stdout=log,
                    stderr=sp.STDOUT,
                    stdin=sp.DEVNULL,
                    creationflags=sp.CREATE_NO_WINDOW,
                )
                games.append(p)
        handles = ()
        raised = None
        split = local and "TC4_SPLIT_SCREEN" in jobs[0][1]
        tiled = False
        online = solo
        if solo and not operator:
            status("Choose Solo Play  ·  " + chapters.LABELS[chapter])
        started = time.monotonic()
        while not stop.wait(0.15):
            exits = [g.poll() for g in games]
            if any(code not in (0, None) for code in exits):
                report.snapshot(games, jobs, "Unexpected game exit")
                if on_report:
                    on_report(report.last, True)
                for (home, _), exit_code in zip(jobs, exits):
                    if guest_diagnostic(home, exit_code):
                        raise RuntimeError("Windows could not load vpn3-guest.dll. See Report for details.")
                raise RuntimeError("Game exited unexpectedly. Select Report for details.")
            if report_request is not None and report_request.is_set():
                report_request.clear()
                report.snapshot(games, jobs, "Player snapshot")
                if on_report:
                    on_report(report.last, True)
            if report.sample(games, jobs, time.monotonic()):
                if on_report:
                    on_report(report.last, False)
                status("Game not responding. Report captured. The game is still running.")
            if relay and relay.error:
                raise relay.error
            if any(code is not None for code in exits):
                if not exe.is_file():
                    raise RuntimeError("Game file missing. Check Windows Security history.")
                if not online:
                    raise RuntimeError("Game closed. See link.log in " + str(jobs[0][0]))
                break
            if local and (
                tile.is_set()
                or (
                    not tiled
                    and time.monotonic() - started > 2
                    and all(windows(g.pid) for g in games)
                )
            ):
                tile.clear()
                handles = arrange(games, jobs[0][1].get("VPN3_WINDOW_MODE") == "0", split)
                raised = None
                tiled = not split or bool(handles)
            if handles:
                raised = split_focus(handles, raised)
            if not online and all(U32.unpack_from(mm, i * RING + 4)[0] > 5 for i in range(2)):
                online = True
                status(chapters.LABELS[chapter] + "  ·  Select Link Play in both windows.")
            if not online and time.monotonic() - started > 80:
                raise TimeoutError("The two windows failed to connect.")
    finally:
        for g in games:
            if g.poll() is None:
                for hwnd in windows(g.pid):
                    pid = W.DWORD()
                    user.GetWindowThreadProcessId(hwnd, C.byref(pid))
                    if pid.value == g.pid:
                        user.PostMessageW(hwnd, 0x10, 0, 0)
        if relay:
            relay.close()
        elif sock:
            sock.close()
        for g in games:
            try:
                g.wait(timeout=6)
            except sp.TimeoutExpired:
                g.terminate()
                g.wait()
        mm.close()
