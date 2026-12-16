"""Verify the extracted files without calling the compiler or reading any game data."""
from pathlib import Path
import hashlib, json, sys, zipfile

root=Path(__file__).resolve().parent
def check(ok, label):
    if not ok:
        raise ValueError(label)
def filehash(f):
    with f.open('rb') as stream:
        return hashlib.file_digest(stream,'sha256').hexdigest()
def verify():
    hashes=(root/'SOURCE-SHA256.txt').read_text(encoding='utf-8').splitlines()
    for line in hashes:
        digest, rel=line.split('  ',1)
        name = rel.lower().replace(chr(92), "/")
        check(not name.endswith((".rgba", "/solo.png", "/tc4_ui_vectors.js")) and "/hd-ui/" not in name, rel)
        p=root/rel
        check(p.resolve().is_relative_to(root) and p.is_file() and filehash(p)==digest,rel)
    jobs=json.loads((root/'native/jobs.json').read_text())
    for group,source,flags in jobs:
        check((root/source).is_file() and not Path(source).is_absolute(),source)
        check(all(':\\' not in flag and ':/' not in flag for flag in flags),source)
    # The VIF1 worker must bind its own VU1 thread when running the hardware backend.
    worker, = [flags for group,source,flags in jobs if source.endswith('/ps2_vif1_worker.cpp')]
    for flag in ['-DPS2X_HAVE_KZGS=1','-DPS2X_HAVE_KZVU=1']:
        check(flag in worker, 'Missing worker flag '+flag)
    with zipfile.ZipFile(root/'dependencies/windows.zip') as z:
        check(z.testzip() is None,'Bad dependency file')
        for s in z.namelist():
            ok=s.startswith(('build/tools/llvm-mingw/','app/python/','app/resources/')) or (
                s.startswith('app/') and s.count('/')==1 and s.endswith('.dll') and s!='app/tc4link.dll')
            check(ok and '..' not in s and ':' not in s and '\\' not in s,s)
            check(not s.lower().endswith(('.chd','.ps2','.elf','.rgba','.8g','.7d','vpn3-guest.dll')),s)
    print(f'Verified {len(hashes)} source files and {len(jobs)} native build jobs.')
def archive():
    # Build only from verified inputs, never the contents of a player folder.
    manifest = root / "SOURCE-SHA256.txt"
    names = [line.split("  ", 1)[1] for line in manifest.read_text().splitlines()]
    check(len(names) == len(set(names)), "Duplicate source path")
    destination = root / "out" / "Time-Crisis-4-Source.zip"
    destination.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(destination, "w", zipfile.ZIP_DEFLATED, compresslevel=5) as z:
        for name in sorted(names + [manifest.name]):
            path = root / name
            check(path.resolve().is_relative_to(root) and not path.is_symlink(), name)
            check(path.suffix.lower() not in {".chd", ".elf", ".8g", ".7d", ".ps2", ".dll",
                  ".exe", ".sav", ".rgba", ".pdb", ".ini", ".dmp", ".log"}, name)
            z.write(path, name, compress_type=zipfile.ZIP_STORED if path.suffix in (".zip", ".gz") else zipfile.ZIP_DEFLATED)
    print(destination)

if __name__ == "__main__":
    verify()
    if sys.argv[1:] == ["--archive"]:
        archive()
