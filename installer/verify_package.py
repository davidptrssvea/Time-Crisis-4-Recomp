"""Read-only checks on the installer, its embedded archive and per-file manifest."""
import hashlib, json, re
from pathlib import Path
import zipfile

HERE = Path(__file__).resolve().parent
SETUP = HERE / "Time-Crisis-4-Windows-Setup.exe"

def expect(condition, message):
    if not condition:
        raise ValueError(message)

def verify():
    expected = (HERE / "Time-Crisis-4-Windows-Setup.exe.sha256").read_text().split()[0]
    with SETUP.open("rb") as f:
        expect(hashlib.file_digest(f, "sha256").hexdigest() == expected, "Wrong installer digest")
    entries = {}
    for row in (HERE / "payload.sha256").read_text(encoding="utf-8").splitlines():
        digest, name = row.split("  ", 1)
        expect(name not in entries, "Duplicate entry")
        entries[name] = digest
    artwork=json.loads((HERE/'artwork.json').read_text())
    expected_names={'hd-ui/'+name+'.rgba':int(w)*int(h)*100
        for name,w,h in re.findall(r'0x([0-9a-f]{8})u,(\d+),(\d+),',
            (HERE.parent/'system256/royale/tc4_ui_ids.inl').read_text())}
    expect(len(expected_names)==45, "Unexpected HUD count")
    expected_names['arcade-safe-r12/solo.rgba']=1254*1254*4
    expect(set(artwork)==set(expected_names), "Incorrect graphics manifest")
    approved={'app/system256/'+key for key in artwork}
    expect(approved=={k for k in entries if k.lower().endswith('.rgba')}, "Incorrect packaged artwork")
    for key,(size,digest) in artwork.items():
        expect(expected_names[key]==size and entries['app/system256/'+key]==digest, key)
    for name in entries:
        s = name.lower()
        expect(s.startswith(("app/", "build/")), name)
        expect(".." not in s and ":" not in s and "\\" not in s, name)
        expect(not s.endswith((".chd", ".elf", ".8g", ".7d", ".ps2", ".log", ".pdb", ".pyc",
                               "vpn3-guest.dll", "boot.bin", ".bak", ".dmp", ".sav")), name)
        expect(not any(t in s for t in ("/mc0/", "/rom0/", "/mc1/", "/output-system256/", "/local-play/")), name)
    # Verify both the actual installer payload and the allowlisted archive.
    with zipfile.ZipFile(HERE / "beta.zip") as z:
        expect(len(z.namelist()) == len(entries) and set(z.namelist()) == set(entries), "Archive content mismatch")
        for name, digest in entries.items():
            with z.open(name) as f:
                expect(hashlib.file_digest(f, "sha256").hexdigest() == digest, name)
    # Keep runtime patches compatible with the original 0.1.0 updater.
    runtime = {"tc4load-system256-r14.exe", "tc4link.dll", "TC4 Updates.exe",
               "tc4_shader_cache.py", "tc4_display.py"}
    runtime.update("system256/tc4-link/"+name for name in (
        "launcher.py", "play.py", "updates.py", "linknet.py", "chapters.py", "version.txt"))
    version = re.search(r'const string Build = "([0-9]+\.[0-9]+\.[0-9]+)"',
                        (HERE/"Updates.cs").read_text("utf-8"))[1]
    patch = HERE / "Time-Crisis-4-Update.zip"
    expect(patch.stat().st_size <= 64*1024*1024, "Patch exceeds download limit")
    expect(SETUP.stat().st_size <= 512*1024*1024, "Setup exceeds download limit")
    with zipfile.ZipFile(patch) as update:
        expect(len(update.namelist()) == len(runtime)+1 and
               set(update.namelist()) == runtime | {"UPDATE.txt"}, "Wrong patch contents")
        expect(sum(f.file_size for f in update.infolist()) <= 128*1024*1024, "Patch too large")
        expect(update.read("system256/tc4-link/version.txt") == (version+"\n").encode("ascii"),
               "Patch version mismatch")
        expect(update.testzip() is None, "Patch CRC mismatch")
        for name in runtime:
            expect(hashlib.sha256(update.read(name)).hexdigest() == entries["app/"+name],
                   "Patch differs from installer: "+name)
    print(f"PASS   runtime patch v{version}   {len(runtime)} files")
    import mmap
    with SETUP.open("rb") as f, mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as pe:
        with (HERE/"beta.zip").open("rb") as z:
            prefix = z.read(1024)
            offset = pe.find(prefix)
            expect(offset >= 0, "Installer archive missing")
            z.seek(0)
            for block in iter(lambda: z.read(1 << 20), b""):
                expect(block == pe[offset:offset+len(block)], "Installer payload mismatch")
                offset += len(block)
    print(f"PASS   {len(entries)} entries   {SETUP.name}   {expected}")

if __name__ == "__main__":
    verify()
