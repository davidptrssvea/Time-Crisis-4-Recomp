"""Verify the extracted files without calling the compiler or reading any game data."""
from pathlib import Path
import hashlib, json, zipfile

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
if __name__=='__main__':verify()
