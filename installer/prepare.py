"""Build the user's private installation. No files are modified in the input folder."""
from pathlib import Path
import zlib, tempfile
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

# Verify only bytes used by the build. Allocation tables, timestamps and
# spare sectors can change when a card is used in another environment.
CARD_MODULES = [('IOMAN', 5624560, 12545, '2194e7d0eaefaea9d4e4c0c3d2e129cec08481c6c990df9e57048607847aa0d1'), ('FILEIO', 5655696, 20101, '0bd328a99cef842a904e8557e63faeb62583b402cd0bc4101e8f8e87b542c85b')]
CARD_VARIANTS = [('PS2AC01', 274432, 16), ('PS2AC02', 273408, 4), ('PS2AC03', 276480, 1), ('boot.bin', 44032, 46904)]
# Hash the four files together. Never mix the regional boot and card data.
CARD_HASHES = {'187be3e652d71bd722f417ebc073de4b9de5a0a3e43362634f30b0e87ee003db': 'TSF1001', '9ed9a17ba1163b4aa0246c22e08fd1e3a0ea13cbf1b0d1e6c90e1e8ab71284ec': 'TSF1002'}


# MAME timecrs4 / timecrs4j, src/mame/namco/namcops2.cpp.
# Identify the entire catalogued image, never an arbitrary set of region
# bytes. The two sets use different layouts. The SHA-256 checks on TC4LOAD,
# the common files and both modules must pass before this path is reached.
MAME_MAIN = (0x406183a4, "dd6afaa4808254b277c5969d071f1dd0019633a0")
MAME_FULL = (0xe115a2ae, "73cbb166d105809e9454e77e386c5c9b4010719c")
CARD_NAMES = ("tsf1002-na-a.ic002", "tsf1001-na-a.ic002")
REGION_ERROR = "A49 boot or region files"


def catalog_id(data):
    return zlib.crc32(data), hashlib.sha1(data, usedforsecurity=False).hexdigest()


def card_images(data):
    if len(data) == 8388608:
        yield data
    elif len(data) == 8650752:
        # 16,384 pages of 512 data bytes followed by 16 spare bytes.
        yield b''.join(data[i:i+512] for i in range(0, len(data), 528))
        # Also recognize tools that append spare data after the main image.
        yield data[:8388608]


def check_card(card, manifest, original=None):
    game = card[277504:5179520]
    if sha(game) != GAME_HASH:
        return None, "TC4LOAD program or card layout"
    for name, (offset, size, digest) in manifest.items():
        if sha(card[offset:offset+size]) != digest:
            return None, name
    for name, offset, size, digest in CARD_MODULES:
        if sha(card[offset:offset+size]) != digest:
            return None, name
    parts = b''.join(card[o:o+n] for _, o, n in CARD_VARIANTS)
    revision = CARD_HASHES.get(sha(parts))
    if not revision:
        # The World dump catalogs the 8 MiB data separately. Spare bytes
        # are discarded by card_images and never installed. The Japanese
        # dump is catalogued as one complete 0x840000-byte image.
        if len(card) == 8388608 and catalog_id(card) == MAME_MAIN:
            revision = "TSF1002 (MAME World)"
        elif (original is not None and len(original) == 8650752
              and catalog_id(original) == MAME_FULL
              and card in card_images(original)):
            revision = "TSF1001 (MAME Japan)"
        else:
            return None, REGION_ERROR
    return (revision, card, game), None


def select_card(candidates):
    cards = sorted((p for p in candidates if p.suffix.lower() == ".ps2"
                    or p.name.lower() in CARD_NAMES),
                   key=lambda p: p.name.casefold())
    if not cards:
        raise ValueError("Extract the A49 .ps2 or supported .ic002 card beside the .chd file.")
    manifest = json.loads((BASE / "files.json").read_text())
    selected = None
    problem = None
    for index, path in enumerate(cards, start=1):
        try:
            size = path.stat().st_size
            if size not in (8388608, 8650752):
                progress(12, f"Card {index} has an unsupported size ({size} bytes).")
                continue
            with path.open("rb") as f:
                data = f.read(size + 1)
            if len(data) != size:
                raise OSError("Card changed while reading")
        except OSError:
            progress(12, f"Could not read card {index}. Close other apps using the file.")
            problem = problem or "file access"
            continue
        print(f"Card {index} ({size} bytes), SHA-256 {sha(data)}", flush=True)
        for layout, card in enumerate(card_images(data)):
            match, error = check_card(card, manifest, data)
            if match:
                progress(12, f"Card {index} verified, {match[0]} A49 game files")
                if match[0].startswith("TSF1002"):
                    return match[1:]
                selected = match[1:]
                break
            if not problem or error != "TC4LOAD program or card layout":
                problem = error
            if error != "TC4LOAD program or card layout":
                break
        if not match:
            print(f"Card {index} failed at {error}", flush=True)
            if error == REGION_ERROR:
                kind = "512+16" if size == 8650752 and layout == 0 else "512"
                print(f"Card {index} layout {kind}, data SHA-1 {catalog_id(card)[1]}, "
                      f"file SHA-1 {catalog_id(data)[1]}", flush=True)
                for name, offset, length in CARD_VARIANTS:
                    print(f"Card {index} {name} SHA-256 {sha(card[offset:offset+length])}", flush=True)
    if selected:
        return selected
    if not problem:
        raise ValueError("Unsupported card size. Expected 8,388,608 or 8,650,752 bytes.")
    if problem == "file access":
        raise ValueError("Could not read the card file. Close apps using the card and retry.")
    raise ValueError("A49 check failed (" + problem + "). Select Open log for the SHA-256.")


DISK_BYTES = 4_659_200_000
DISK_DATA_HASH = "cf0782bd483b722c643f8f412aac96a122862370bee0ce8e90cd456f690d2c12"

def disk_hunk(path):
    # Match the System 256 ATA reader. Parent-dependent images cannot run alone.
    with path.open("rb") as f:
        header = f.read(124)
    if len(header) != 124 or struct.unpack_from(">8sII", header) != (b"MComprHD", 124, 5):
        return 0
    size, _, _, hunk, sector = struct.unpack_from(">QQQII", header, 32)
    if size != DISK_BYTES or sector != 512 or any(header[104:124]):
        return 0
    return hunk if 512 <= hunk <= 1024*1024 and hunk % 512 == 0 else 0

def check_data(path):
    # Run native decoding in a separate process. Never trust a header digest alone.
    import ctypes as c
    hunk = disk_hunk(path)
    if not hunk:
        return False
    lib = c.CDLL(str(APP / "chdr.dll"))
    lib.chd_open.argtypes = (c.c_char_p, c.c_int, c.c_void_p, c.POINTER(c.c_void_p))
    lib.chd_read.argtypes = (c.c_void_p, c.c_uint32, c.c_void_p)
    lib.chd_close.argtypes = (c.c_void_p,)
    lib.chd_close.restype = None
    handle = c.c_void_p()
    os.chdir(path.parent)
    if lib.chd_open(os.fsencode(path.name), 1, None, c.byref(handle)):
        return False
    try:
        buf = c.create_string_buffer(hunk)
        digest = hashlib.sha256()
        for i, offset in enumerate(range(0, DISK_BYTES, hunk)):
            if lib.chd_read(handle, i, buf):
                return False
            digest.update(buf if offset+hunk <= DISK_BYTES else buf[:DISK_BYTES-offset])
            if offset % (256*1024*1024) < hunk:
                progress(16 + 4*offset//DISK_BYTES, f"Checking TSF1-HA disk data   /   {100*offset//DISK_BYTES}%")
        return digest.hexdigest() == DISK_DATA_HASH
    finally:
        lib.chd_close(handle)

def select_disk(candidates, stage):
    disks = [p for p in candidates if p.suffix.lower() == ".chd" and disk_hunk(p)]
    for p in disks:
        if p.stat().st_size == 1914678745:
            with p.open("rb") as f:
                if hashlib.file_digest(f, "sha256").hexdigest() == DISK_HASH:
                    return p
    for p in disks:
        # Stage once under an ASCII filename, then install the exact bytes verified.
        check = stage / "disk.chd" if stage else p.resolve()
        if stage:
            if shutil.disk_usage(stage).free < p.stat().st_size + 2_000_000_000:
                raise ValueError("Free another 2 GB beyond the CHD size on the installation drive.")
            shutil.copyfile(p, check)
        result = sp.Popen([sys.executable, "-E", "-s", "-B", __file__, "--check-disk", check],
                        stdout=sp.PIPE, text=True, creationflags=sp.CREATE_NO_WINDOW)
        for line in result.stdout:
            print(line, end="", flush=True)
        if result.wait() == 0:
            return check
        if stage:
            check.unlink()
    raise ValueError("No compatible TSF1-HA disk found. Use a complete, undamaged standalone CHD v5 (tsf1-ha.chd).")

def validate(folder, bios_path=None, stage=None):
    if not folder.is_dir():
        raise ValueError("Choose the folder containing the CHD and A49 card.")
    candidates = [p for p in folder.iterdir() if p.is_file()]
    card, game = select_card(candidates)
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
    return card, game, firmware, select_disk(candidates, stage)

def materialize(card,game,bios,disk,stage=None):
    mc,rom = APP/'mc0',APP/'rom0'
    mc.mkdir()
    rom.mkdir()
    for name,(offset,size,digest) in json.loads((BASE/'files.json').read_text()).items():
        data=card[offset:offset+size]
        if sha(data)!=digest:
            raise ValueError("The A49 card does not match the supported revision ("+name+").")
        (mc/name).write_bytes(data)
    # These four files vary between the two A49 cards. Keep each card's own data.
    for name,offset,size in CARD_VARIANTS:
        (mc/name).write_bytes(card[offset:offset+size])
    for name,offset,length in [('DAEMON',1466800,9952), ('MCMANO',923776,81733)]:
        (rom/name).write_bytes(bios[offset:offset+length])
    for name,offset,length,_ in CARD_MODULES:
        (rom/name).write_bytes(card[offset:offset+length])
    tail=bios[611248:611248+89528]
    boot=bytearray(game+tail)
    struct.pack_into('<H',boot,44,5)
    struct.pack_into('<8I',boot,180,1,len(game),0,0,len(tail),len(tail),4,16)
    if sha(boot)!=BOOT_HASH:
        raise ValueError("Unable to validate the generated boot image.")
    (APP/'TC4LOAD-with-firmware.elf').write_bytes(boot)
    (BASE/'TC4LOAD.elf').write_bytes(game)
    progress(21,"Copying the verified disk image")
    if stage and disk.parent == stage:
        disk.replace(APP/'disk.chd')
    else:
        shutil.copyfile(disk,APP/'disk.chd')

def main():
    os.chdir(BASE)
    if shutil.disk_usage(BASE).free < 4_000_000_000:
        raise ValueError("Free at least 4 GB on the destination drive and retry.")
    with tempfile.TemporaryDirectory(dir=APP) as tmp:
        stage = Path(tmp)
        validated = validate(Path(sys.argv[1]), Path(sys.argv[2]) if len(sys.argv)>2 else None, stage)
        materialize(*validated, stage=stage)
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
        if len(sys.argv) == 3 and sys.argv[1] == "--check-disk":
            sys.exit(0 if check_data(Path(sys.argv[2])) else 1)
        main()
    except ValueError as exc:
        print("ERROR|"+str(exc),flush=True)
        sys.exit(1)
