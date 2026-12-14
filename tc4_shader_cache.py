"""Build the campaign shader seed and migrate each cabinet independently."""
from pathlib import Path
import struct
import tempfile

stage = Path(__file__).resolve().parent / "system256"
seed = stage / "shader-seed-r14"
stem = "d3d_shaders_sm50"
entry = struct.Struct("<56sII")


def read_cache(folder):
    raw = (folder / (stem + ".idx")).read_bytes()
    data = (folder / (stem + ".bin")).read_bytes()
    if len(raw) < 68 or (len(raw) - 4) % entry.size:
        raise ValueError(f"Incomplete shader index in {folder}")
    shaders = {}
    for key, offset, length in entry.iter_unpack(raw[4:]):
        blob = data[offset:offset+length]
        if (len(blob) != length or length < 32 or not blob.startswith(b"DXBC")
                or int.from_bytes(blob[24:28], "little") != length):
            raise ValueError(f"Bad shader in {folder}")
        if key in shaders and shaders[key] != blob:
            raise ValueError(f"Conflicting shader in {folder}")
        shaders[key] = blob
    return raw[:4], shaders


def merge(cache, folder):
    header, entries = read_cache(folder)
    version, base = cache
    if header != version or any(k in base and base[k] != v for k, v in entries.items()):
        raise ValueError(f"Incompatible shader cache in {folder}")
    base.update(entries)


def publish(target, cache):
    # The renderer may open this directory from another process. Publish both
    # files at once, and never replace a writable cache created by a peer.
    version, shaders = cache
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        staged = Path(tmp) / "ready"
        staged.mkdir()
        with (staged / (stem + ".idx")).open("wb") as idx, (staged / (stem + ".bin")).open("wb") as data:
            idx.write(version)
            for key, blob in shaders.items():
                idx.write(entry.pack(key, data.tell(), len(blob)))
                data.write(blob)
        try:
            staged.rename(target)
        except OSError:
            if not target.is_dir():
                raise


def prepare_cache(profile):
    target = profile / "shader-cache-r14"
    if target.is_dir():
        return target
    previous = profile / "shader-cache-r6"
    try:
        cache = read_cache(seed)
        if previous.is_dir():
            try:
                merge(cache, previous)
            except (OSError, ValueError):
                # Never alter a corrupt or still-growing previous cache.
                pass
        publish(target, cache)
        return target
    except (OSError, ValueError):
        return previous if previous.is_dir() else profile / "shader-cache"


def build_seed(sources):
    if seed.exists():
        raise FileExistsError(f"Choose a new cache version before replacing {seed}")
    cache = read_cache(stage / "shader-seed-r6")
    for folder in sources:
        if not (folder / (stem + ".idx")).exists():
            folder = folder / ("shader-cache-r6" if (folder / "shader-cache-r6").is_dir() else "shader-cache")
        merge(cache, folder)
        print(folder.parent.name, len(cache[1]), "unique shaders so far")
    publish(seed, cache)


if __name__ == "__main__":
    import sys
    if not sys.argv[1:]:
        raise SystemExit("Pass one or more local TC4 profile directories.")
    build_seed([Path(arg) for arg in sys.argv[1:]])

