"""Run from an x64 Native Tools prompt with dependencies/windows.zip present."""
from pathlib import Path
import subprocess
import tempfile
import zipfile

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix="TC4 HUD ") as temp:
    scratch = Path(temp)
    with zipfile.ZipFile(root / "dependencies/windows.zip") as archive:
        for name in ("libpng16.dll", "z.dll"):
            (scratch / name).write_bytes(archive.read("app/" + name))
    subprocess.run([
        "cl.exe", "/nologo", "/std:c++20", "/EHsc", "/MD", "/I" + str(root),
        str(Path(__file__).with_suffix(".cpp").resolve()),
        str(root / "native/deps/kzgs-deps/deps/lib/libpng16.lib"), "d3d11.lib"
    ], cwd=scratch, check=True)
    subprocess.run([scratch / "test_hud.exe"], cwd=scratch, check=True)
