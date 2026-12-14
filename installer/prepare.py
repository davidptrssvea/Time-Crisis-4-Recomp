"""Build the user's private installation. No files are modified in the input folder."""
from pathlib import Path
import hashlib, json, os, shutil, struct, subprocess as sp, sys, zipfile

BASE = Path(__file__).resolve().parent
APP = BASE.parent / "app"
BIOS_HASH = "5ec8cacdc07583691e12d8260be8359c43980429edd455878508faa5d0644ed0"
GAME_HASH = "eae3aed7d74462857b7fe0338beed93979a47aa6d5f4dafa4f9c4ef4096d415c"
BOOT_HASH = "ea0066334b9a83da009faf17f73593326bd954a101b7a36e7006af6a305722e4"
DISK_HASH = "2538a37bc48cf8e83f29781d152b956ca28535278ee081b46e7832bae9c5c82c"

def progress(n, message):
    print(f"{n}|{message}", flush=True)

def sha(data):
    return hashlib.sha256(data).hexdigest()

def validate(folder, bios_path=None):
    if not folder.is_dir():
        raise ValueError("Choose the folder containing the CHD and A49 card.")
    candidates = [p for p in folder.iterdir() if p.is_file()]
    cards = [p for p in candidates if p.suffix.lower()=='.ps2' and p.stat().st_size in (8388608,8650752)]
    # Prefer the international card when both revisions are supplied.
    # The in-game language remains selectable on either card.
    selected = None
    for p in sorted(cards, key=lambda path: path.name.casefold()):
        data = p.read_bytes()
        card = data if len(data)==8388608 else b''.join(data[i:i+512] for i in range(0,len(data),528))
        game = card[277504:5179520]
        if sha(game) != GAME_HASH:
            continue
        digest = sha(card)
        if digest == 'f99419baa7ffa4b699dc2a53f9154516b9480d6697eb153eb200ac3f994d09cf':
            selected = card, game
            break
        if digest == '4d43b76740955a4cb17b17edb6aacb7b9f7f455d16fec33878402a3718de1dd7':
            selected = card, game
    if selected is None:
        raise ValueError("Select a folder with an original TSF1001 or TSF1002 A49 .ps2 card.")
    card, game = selected
    progress(13, "Checking the System 256 BIOS")
    options = [bios_path] if bios_path else [
        p for d in (folder, folder/'bios') if d.is_dir() for p in d.iterdir()
        if p.is_file() and (p.name.lower() in ('sys256.zip','system256.zip') or p.stat().st_size==2097152)]
    for p in options:
        if p.suffix.lower()=='.zip':
            try:
                with zipfile.ZipFile(p) as z:
                    firmware = next((z.read(i) for i in z.infolist() if i.file_size==2097152 and Path(i.filename).name.lower()=='r27v1602f.8g'), b'')
            except (zipfile.BadZipFile,RuntimeError,NotImplementedError):
                continue
        else:
            firmware = p.read_bytes() if p.stat().st_size==2097152 else b''
        if sha(firmware)==BIOS_HASH:
            break
    else:
        raise ValueError("Choose your System 256 BIOS (r27v1602f.8g or sys256.zip).")
    progress(15, "Verifying the hard disk image")
    for p in candidates:
        if p.suffix.lower()=='.chd' and p.stat().st_size==1914678745:
            with p.open('rb') as f:
                if hashlib.file_digest(f,'sha256').hexdigest()==DISK_HASH:
                    return card,game,firmware,p
    raise ValueError("The supported TSF1-HA hard disk image (.chd) is missing or damaged.")

def materialize(card,game,bios,disk):
    mc,rom = APP/'mc0',APP/'rom0'
    mc.mkdir()
    rom.mkdir()
    for name,(offset,size,digest) in json.loads((BASE/'files.json').read_text()).items():
        data=card[offset:offset+size]
        if sha(data)!=digest:
            raise ValueError("The A49 card does not match the supported revision ("+name+").")
        (mc/name).write_bytes(data)
    # These four files vary between the two A49 cards. Keep each card's own data.
    for name,offset,size in [('PS2AC01',274432,16),('PS2AC02',273408,4),
                            ('PS2AC03',276480,1),('boot.bin',44032,46904)]:
        (mc/name).write_bytes(card[offset:offset+size])
    for name,src,offset,length in [('DAEMON',bios,1466800,9952), ('MCMANO',bios,923776,81733),
                                  ('IOMAN',card,5624560,12545), ('FILEIO',card,5655696,20101)]:
        (rom/name).write_bytes(src[offset:offset+length])
    tail=bios[611248:611248+89528]
    boot=bytearray(game+tail)
    struct.pack_into('<H',boot,44,5)
    struct.pack_into('<8I',boot,180,1,len(game),0,0,len(tail),len(tail),4,16)
    if sha(boot)!=BOOT_HASH:
        raise ValueError("Unable to validate the generated boot image.")
    (APP/'TC4LOAD-with-firmware.elf').write_bytes(boot)
    (BASE/'TC4LOAD.elf').write_bytes(game)
    progress(21,"Copying the verified disk image")
    shutil.copyfile(disk,APP/'disk.chd')

def check_artwork():
    entries=json.loads((BASE/'artwork.json').read_text())
    if len(entries)!=46:
        raise ValueError("Incomplete HD graphics manifest.")
    for name,(size,digest) in entries.items():
        path=APP/'system256'/name
        if not path.is_file() or path.stat().st_size!=size or sha(path.read_bytes())!=digest:
            raise ValueError("Damaged HD graphics. Please check the installer checksum.")

def main():
    os.chdir(BASE)
    validated=validate(Path(sys.argv[1]), Path(sys.argv[2]) if len(sys.argv)>2 else None)
    if shutil.disk_usage(BASE).free < 4_000_000_000:
        raise ValueError("Free at least 4 GB on the destination drive and retry.")
    progress(19,"Checking HD graphics")
    check_artwork()
    materialize(*validated)
    progress(28,"Preparing your arcade dump")
    env=dict(os.environ,PATH=os.pathsep.join(map(str,[APP,Path(os.environ['SystemRoot'])/'System32',os.environ['SystemRoot']])))
    log=BASE/'translation.log'
    with log.open('wb') as out:
        ret=sp.run([BASE/'tools/ps2_recomp.exe','translate.toml'], env=env,stdout=out,stderr=sp.STDOUT,creationflags=sp.CREATE_NO_WINDOW)
    if ret.returncode or not (BASE/'output-system256/register_functions.cpp').is_file():
        print(log.read_bytes()[-1200:].decode(errors='replace'))
        raise ValueError("Translation failed. Open the log for details.")
    progress(36,"Compiling locally. This may take a few minutes.")
    proc=sp.Popen([sys.executable,'-E','-s','-B',BASE/'make_guest.py','guest'],env=env,creationflags=sp.CREATE_NO_WINDOW)
    while proc.poll() is None:
        try:
            proc.wait(timeout=2)
        except sp.TimeoutExpired:
            count=len(list((BASE/'system256/native').glob('*.obj')))
            progress(36+min(57,count*57//165),f"Compiling locally   /   {count} modules complete")
    if proc.returncode:
        raise ValueError("Compilation failed. See the installation log.")
    progress(95,"Verifying the installation")
    dll=BASE/'system256/vpn3-guest.dll'
    if dll.stat().st_size < 1000000:
        raise ValueError("The build did not produce a usable guest library.")
    dll.rename(APP/'system256/vpn3-guest.dll')
    # Import all launcher dependencies with only the packaged environment.
    sys.path.insert(0,str(APP/'system256/tc4-link'))
    import launcher
    for p in launcher.play.installation():
        if not p.exists():
            raise ValueError("Missing runtime component: "+p.name)

if __name__=='__main__':
    try:
        main()
    except ValueError as exc:
        print("ERROR|"+str(exc),flush=True)
        sys.exit(1)
