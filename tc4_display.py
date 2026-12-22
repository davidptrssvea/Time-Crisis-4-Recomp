"""TC4 internal raster profiles shared by the pause menu and launcher."""

from pathlib import Path
from tempfile import NamedTemporaryFile

SETTINGS = "tc4-settings.ini"
PROFILES = {
    "original": ("Original", 1),
    "720p": ("720p", 2),
    "1080p": ("1080p", 3),
    "4k": ("4K", 5),
    "6x": ("6x", 6),
    "uw1080": ("2560x1080", 4),
    "uw1440": ("3440x1440", 5),
}


def read_settings(path):
    try:
        lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    except OSError:
        return {}
    values = {}
    for line in lines:
        key, sep, value = line.partition("=")
        if sep:
            values[key.strip()] = value.strip()
    return values


def read_resolution(path):
    value = read_settings(path).get("resolution")
    return value if value in PROFILES else "original"


def pause_environment(path):
    # Old or partial profiles get the same display defaults as a fresh install.
    # Valid saved choices, including explicit zeroes, override them below.
    values = read_settings(path)
    env = {"VPN3_RESOLUTION": read_resolution(path), "VPN3_VSYNC": "1",
           "VPN3_AA": "fxaa", "VPN3_AF": "16", "VPN3_WINDOW_MODE": "0", "VPN3_BLOOM": "0"}
    for name in ("sight", "p2_sight"):
        if values.get(name) in ("standard", "blue-circle", "red-square", "high-contrast", "custom", "off"):
            env["VPN3_" + name.upper()] = values[name]
    crt = ("off", "arcade", "soft", "sharp", "royale", "sd", "dx")
    numeric = {
        "master": range(401), "music": range(101), "voice": range(101),
        "effects": range(101), "crt": range(len(crt)), "aa": (0, 1),
        "bloom": range(3), "sharpness": range(101), "af": (0, 2, 4, 8, 16), "border": (0, 50, 100, 150),
        "window_mode": (0, 1, 2), "show_fps": (0, 1), "vsync": (0, 1), "player_mode": range(5),
        "mouse_aim_offset_x": range(-64, 65), "mouse_aim_offset_y": range(-64, 65),
        "sight_size": range(50, 251), "p2_sight_size": range(50, 251),
        "sight_thickness": range(50, 301), "p2_sight_thickness": range(50, 301),
        "sensitivity": range(10, 301), "cabinet_outputs": (0, 1), "pedal_hide": (0, 1),
        "guide_focus": (0, 1), "hd_ui": (0, 1), "dump_hud": (0, 1), "dump_all_hud": (0, 1), "arcade_safe": (0, 1, 2),
    }
    for action in ("shoot", "reload", "coin", "start", "pause", "next_weapon"):
        numeric["p2_" + action] = numeric["p1_" + action] = range(18)
    for action in ("shoot", "reload", "coin", "start", "fullscreen", "screenshot", "next_weapon"):
        numeric[action] = numeric["keys_" + action] = range(-5, 349)  # runtime validates unique key codes
    for action in ("aim_left", "aim_up", "aim_down", "aim_right"):
        numeric["keys_" + action] = range(1, 349)
    for name, valid in numeric.items():
        try:
            number = int(values[name])
        except (KeyError, ValueError):
            continue
        if number not in valid:
            continue
        dest, value = name.upper(), str(number)
        if name in ("master", "music", "voice", "effects"):
            dest = "VOLUME_" + dest
        elif name in ("shoot", "reload", "coin", "start", "fullscreen", "screenshot", "next_weapon"):
            dest = "BIND_" + dest
        elif name == "border":
            dest = "SINDEN_BORDER"
        elif name == "crt":
            value = crt[number]
        elif name == "aa":
            value = "fxaa" if number else "off"
        env["VPN3_" + dest] = value
    # Both local cabinets and Solo share only explicitly edited binding groups.
    if path.parent.name in ("local-play", "link-local-1", "link-local-2"):
        env["TC4_LOCAL_BINDINGS"] = str(path.resolve().parents[1] / "local-bindings.ini")
    return env


def save_resolution(path, value):
    if value not in PROFILES:
        raise ValueError(value)
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = path.read_text(encoding="utf-8-sig").splitlines() if path.exists() else []
    lines = [line for line in lines if line.partition("=")[0].strip() != "resolution"]
    lines.append("resolution=" + value)
    with NamedTemporaryFile(
        dir=path.parent, mode="w", encoding="utf-8", delete=False
    ) as out:
        temp = Path(out.name)
        out.write("\n".join(lines) + "\n")
    try:
        temp.replace(path)
    finally:
        temp.unlink(missing_ok=True)


def choose(path, *, hidden=False):
    import tkinter as tk
    from tkinter import ttk, messagebox

    app = tk.Tk()
    app.withdraw()
    app.title("Time Crisis 4")
    app.resizable(False, False)
    box = ttk.Frame(app, padding=(24, 18))
    box.grid()
    ttk.Label(box, text="Renderingsupplösning", font=("Segoe UI", 15, "bold")).grid(
        row=0, column=0, columnspan=3, sticky="w"
    )
    ttk.Label(box, text="Ändringen gäller nästa gång spelet startas.").grid(
        row=1, column=0, columnspan=3, sticky="w", pady=(4, 16)
    )
    selected = tk.StringVar(app, value=read_resolution(path))
    for row, (profile, (label, scale)) in enumerate(PROFILES.items(), start=2):
        ttk.Radiobutton(box, text=label, variable=selected, value=profile).grid(
            row=row, column=0, sticky="w", pady=6
        )
        ttk.Label(box, text=f"{scale}×").grid(row=row, column=1, padx=16)
        ttk.Label(
            box, text=f"{scale * 640} × {scale * 448} pixlar", font=("Segoe UI", 10)
        ).grid(row=row, column=2, sticky="e")
    ttk.Separator(box).grid(row=len(PROFILES)+2, column=0, columnspan=3, sticky="ew", pady=12)
    ttk.Label(box, text="I spelet kan du också byta under Esc → Display.").grid(
        row=len(PROFILES)+3, column=0, columnspan=3, sticky="w"
    )

    def save():
        try:
            save_resolution(path, selected.get())
        except (OSError, UnicodeError) as error:
            messagebox.showerror("Kunde inte spara", str(error), parent=app)
            return
        app.destroy()

    buttons = ttk.Frame(box)
    buttons.grid(row=len(PROFILES)+4, column=0, columnspan=3, sticky="e", pady=(20, 0))
    ttk.Button(buttons, text="Avbryt", command=app.destroy).pack(
        side="left", padx=(0, 8)
    )
    ttk.Button(buttons, text="Spara", command=save, default="active").pack(side="left")
    app.bind("<Return>", lambda _: save())
    app.bind("<Escape>", lambda _: app.destroy())
    if hidden:
        return app, selected, save
    app.deiconify()
    app.mainloop()


if __name__ == "__main__":
    choose(Path(__file__).resolve().parent / "system256" / "local-play" / SETTINGS)
