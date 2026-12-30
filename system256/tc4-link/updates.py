"""Opt-in download and transactional replacement of the public runtime files."""
import atexit
import io
import os
import queue
import re
import secrets
import shutil
import stat
import subprocess
import tempfile
import threading
import zipfile
from pathlib import Path

FILES = (
    "tc4load-system256-r14.exe", "tc4link.dll", "tc4_display.py",
    "tc4_shader_cache.py", "TC4 Updates.exe",
    "system256/tc4-link/launcher.py", "system256/tc4-link/play.py",
    "system256/tc4-link/updates.py", "system256/tc4-link/linknet.py",
    "system256/tc4-link/chapters.py", "system256/tc4-link/version.txt",
)


def number(version):
    if not re.fullmatch(r"[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}", version):
        raise ValueError("Invalid version")
    return tuple(map(int, version.split(".")))


def apply(root, version, blob):
    root = Path(root).resolve()
    for name in ("system256", "system256/tc4-link", *FILES):
        try:
            info = os.lstat(root / name)
        except FileNotFoundError:
            continue
        if getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError("Unexpected link")
    current = (root / FILES[-1]).read_text("ascii").strip()
    if number(version) <= number(current):
        raise ValueError("Expected a newer version")
    stage = Path(tempfile.mkdtemp(dir=root, prefix=".tc4-patch-"))
    keep = False
    try:
        with zipfile.ZipFile(io.BytesIO(blob)) as archive:
            names = archive.namelist()
            if (len(names) != len(FILES)+1 or set(names) != set(FILES) | {"UPDATE.txt"}
                    or sum(f.file_size for f in archive.infolist()) > 128*1024*1024
                    or archive.read(FILES[-1]) != (version+"\n").encode("ascii")):
                raise ValueError("Unexpected update contents")
            for name in FILES:
                data = archive.read(name)
                if not data or (name.endswith((".dll", ".exe")) and not data.startswith(b"MZ")):
                    raise ValueError("Invalid file")
                if name.endswith(".py"):
                    compile(data, name, "exec")
                target = stage / "new" / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                if (root / name).exists():
                    backup = stage / "old" / name
                    backup.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(root / name, backup)
        changed = []
        try:
            for name in FILES:
                os.replace(stage / "new" / name, root / name)
                changed.append(name)
        except Exception:
            for name in reversed(changed):
                backup = stage / "old" / name
                try:
                    if backup.exists():
                        os.replace(backup, root / name)
                    else:
                        (root / name).unlink()
                except OSError:
                    keep = True
            if keep:
                raise RuntimeError("Restore the backup from " + str(stage / "old"))
            raise
    finally:
        if not keep:
            shutil.rmtree(stage, ignore_errors=True)


def request(root, version=None):
    command = [str(root / "TC4 Updates.exe")]
    command.extend(["--fetch", version] if version else ["--check"])
    result = subprocess.run(command, cwd=root, capture_output=True, timeout=120 if version else 12,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode == 3:
        raise RuntimeError("No public release is available yet.")
    if result.returncode:
        raise RuntimeError("Could not retrieve or verify this release. Please check again later.")
    if version:
        apply(root, version, result.stdout)
    else:
        text = result.stdout.decode("ascii").strip()
        if text != "current":
            number(text)
            return text


def remove_notice(path):
    try:
        path.unlink(missing_ok=True)
    except OSError:
        pass


class UpdateBar:
    def __init__(self, area, owner):
        import play
        import tkinter as tk
        self.owner = owner
        self.root = owner.root
        self.home = play.ROOT
        self.installing = self.restart = self.checking = False
        self.offer = None
        self.results = queue.Queue()
        bg = "#061322"
        bar = tk.Frame(area, bg=bg)
        bar.pack(fill="x")
        title = tk.Label(bar, text="SOLO & LINK PLAY", font=("Segoe UI", 10), bg=bg, fg="#a1c3de")
        title.pack(side="left")
        if not (self.home / "TC4 Updates.exe").is_file():
            return
        try:
            version = (self.home / FILES[-1]).read_text("ascii").strip()
            number(version)
        except (ValueError, OSError):
            return
        title.configure(text="SOLO & LINK PLAY    /    v" + version)
        self.marker = self.home / "system256" / (".tc4-update-" + secrets.token_hex(12))
        play.UPDATE_NOTICE = "../" + self.marker.name
        atexit.register(remove_notice, self.marker)
        self.button = tk.Button(bar, command=self.click, relief="flat", bd=0, padx=9, pady=3,
                                font=("Segoe UI", 10, "bold"), cursor="hand2", fg="white",
                                activeforeground="white", activebackground="#124d70")
        self.button.pack(side="right")
        self.refresh()
        if os.environ.get("SVEAKUNGEN_MANUAL_UPDATES") != "1":
            self.root.after(100, lambda: self.start(False))

    def refresh(self, current=False):
        if self.offer:
            text, color = "Update available   /   v" + self.offer, "#bd3146"
        elif current:
            text, color = "Up to date   /   Check again", "#11634f"
        else:
            text, color = "Check for updates", "#1b3955"
        self.button.configure(state="normal", bg=color, text=text)

    def click(self):
        from tkinter import messagebox
        if self.installing or self.checking:
            return
        if not self.offer:
            self.start(True)
        elif self.owner.busy:
            messagebox.showinfo("Time Crisis 4", "End the game session before updating.", parent=self.root)
        elif messagebox.askyesno("Time Crisis 4", "Download and install v"+self.offer+
                " from GitHub Releases?\n\nThe launcher will restart. Your game data and settings will stay in place.",
                parent=self.root):
            self.start(True, self.offer)

    def start(self, manual, version=None):
        if self.checking or self.owner.closing or (version and self.owner.busy):
            return
        self.checking = True
        self.installing = bool(version)
        if version:
            self.owner.go.configure(state="disabled")
        self.button.configure(state="disabled", text="Updating…" if version else "Checking…")

        def worker():
            try:
                result = request(self.home, version)
            except RuntimeError as err:
                self.results.put((None, str(err)))
            except Exception:
                self.results.put((None, "Update failed. Close any running game and check the installation folder."
                                  if version else "Could not check for updates. Please try again later."))
            else:
                self.results.put((result, None))

        threading.Thread(target=worker, daemon=True).start()
        self.root.after(100, self.finish, manual)

    def finish(self, manual):
        from tkinter import messagebox
        try:
            offer, error = self.results.get_nowait()
        except queue.Empty:
            self.root.after(100, self.finish, manual)
            return
        self.checking = False
        if self.installing:
            if not error:
                self.restart = True
                self.root.destroy()
                return
            self.installing = False
            self.owner.go.configure(state="normal")
        self.offer = offer
        if offer:
            try:
                self.marker.touch()
            except OSError:
                pass
        else:
            remove_notice(self.marker)
        self.refresh(current=not offer and not error)
        if manual and error:
            messagebox.showinfo("Time Crisis 4", error, parent=self.root)
