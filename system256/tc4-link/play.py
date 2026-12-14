"""Start real interactive TC4 cabinets with independent profiles and shared link transport."""

import ctypes as C
import configparser
from ctypes import wintypes as W
from pathlib import Path
import os
import shutil
import socket
import subprocess as sp
import sys
import time
import tempfile
import chapters
from linknet import sync_chapter, session, PORT, private_address, authenticate, Relay, RING, U32

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tc4_shader_cache import prepare_cache  # noqa: E402
from tc4_display import SETTINGS, pause_environment, read_settings  # noqa: E402


UPDATE_NOTICE = None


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
                values += ["master=0", "sight=red-square"]
        existing = {line.partition("=")[0].strip() for line in values}
        for key, default in (("arcade_safe", 1), ("hd_ui", 1), ("vsync", 1), ("aa", 1), ("af", 16)):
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
    language = read_settings(base / "link-controls.ini").get("game_language")
    env["TC4_GAME_LANGUAGE"] = "ja" if language == "ja" else "en"
    env.update(
        VPN3_PLAY="1",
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
        if env["VPN3_WINDOW_MODE"] == "1":
            env["VPN3_WINDOW_MODE"] = "0"
    if controls in ("m", "1", "2", "k", "r", "d"):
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


def arrange(games, borderless=False):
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
    valid = {"window_mode": ("0", "1", "2"), "arcade_safe": ("0", "1"), "resolution": ("original", "720p", "1080p", "4k")}
    if not choices:
        return
    if any(v not in valid.get(k, ()) for k, v in choices.items()):
        raise ValueError("Invalid display setting")
    save_choices(home / SETTINGS, choices)
    for k, v in choices.items():
        env["VPN3_" + k.upper()] = v


def run(mode, controls, address, code, stop, status, tile, display=None, chapter=0):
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
        status("Starting game  ·  " + chapters.LABELS[chapter])
        for home, _ in jobs:
            chapters.select(home, chapter)
        for home, env in jobs:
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
        tiled = False
        online = solo
        if solo:
            status("Choose Solo Play  ·  " + chapters.LABELS[chapter])
        started = time.monotonic()
        while not stop.wait(0.15):
            if relay and relay.error:
                raise relay.error
            if any(g.poll() is not None for g in games):
                if not exe.is_file():
                    raise RuntimeError("Game file missing. Check Windows Security history.")
                if any(g.returncode not in (0, None) for g in games) or not online:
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
                arrange(games, jobs[0][1].get("VPN3_WINDOW_MODE") == "0")
                tiled = True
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
