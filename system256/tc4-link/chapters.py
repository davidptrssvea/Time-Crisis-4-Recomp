"""Choose a campaign entry in the private System 256 profile, never the source ELF."""
import hashlib
from pathlib import Path
import struct
import tempfile
ROOT=Path(__file__).resolve().parents[2]
GAME="TC4LOAD-with-firmware.elf"
# (stage, area, phase, section before play, scene group, first player resource, end of entry)
ENTRIES=(
    None,
    (1,1,1,7,0x12e,0x72aef,0x42b174),
    (1,2,1,9,0x12f,0x72b07,0x42b210),
    (1,3,1,12,0x130,0x72b29,0x42b2c8),
    (2,1,1,17,0x132,0x72b4b,0x42b3a8),
    (2,2,1,19,0x133,0x72b5d,0x42b44c),
    (2,3,1,21,0x134,0x72b77,0x42b4f0),
    (3,1,1,26,0x136,0x72b9d,0x42b5c8),
    (3,2,1,29,0x137,0x72bb9,0x42b678),
    (3,3,1,32,0x138,0x72bdb,0x42b730),
    (3,3,2,34,0x138,0x72bd9,0x42b788),
)
SCENES=("Terminal", "Vehicle chase", "Outside the terminal",
        "Cave", "Forest", "Laboratory",
        "Vehicle battle", "Hangar", "Silo")
LABELS=("From the beginning  ·  Stage 1 with intro",)+tuple(
    f"Stage {stage}  ·  Area {area}  –  {scene}"
    for (stage,area,*_),scene in zip(ENTRIES[1:10],SCENES,strict=True)
)+("Stage 3  ·  Final battle",)


def select(home, index):
    if not 0 <= index < len(ENTRIES):
        raise ValueError("Invalid chapter")
    if not index:
        return
    src=ROOT/GAME
    dest=Path(home)/GAME
    if not dest.is_file() or dest.is_symlink() or dest.samefile(src):
        raise ValueError("Chapter select requires a private game profile")
    data=bytearray(src.read_bytes())
    if hashlib.sha256(data).hexdigest()!="ea0066334b9a83da009faf17f73593326bd954a101b7a36e7006af6a305722e4":
        raise ValueError("Chapter select is unavailable for this version.")
    stage,area,phase,section,group,pair,end=ENTRIES[index]
    base=0xfff00
    def put(address,*values):
        struct.pack_into("<"+"I"*len(values),data,address-base,*values)
    # Reuse the game's short loading sequence. Align its end with the
    # original play command, leaving the rest of the campaign intact.
    entry=data[0x42b1c4-base:0x42b210-base]
    if struct.unpack_from("<3I",data,end-base-12)!=(stage,area,phase):
        raise ValueError("Invalid chapter entry.")
    if phase==2:
        # The final battle normally starts inside the previous area's script.
        # Include the play barrier for direct entry, then rejoin the ending.
        entry.extend(data[0x42b210-base:0x42b224-base])
        end=0x42b7a4
    begin=end-len(entry)
    for offset,z in ((16,0),(36,phase),(64,phase)):
        struct.pack_into("<3I",entry,offset,stage,area,z)
    data[begin-base:end-base]=entry
    for _ in range(section):
        begin-=8
        put(begin,0x29,0x57)
    struct.pack_into("<H",data,0x42ae16-base,(begin-0x42ae34)//4)
    put(0x42bb7c,((stage-1)<<16)|0x58)
    put(0x435434,0x80000+group)
    put(0x434f88,pair,pair+1,pair,pair+1)
    with tempfile.NamedTemporaryFile(dir=home,delete=False) as f:
        f.write(data)
    temp=Path(f.name)
    try:
        temp.replace(dest)
    finally:
        temp.unlink(missing_ok=True)
