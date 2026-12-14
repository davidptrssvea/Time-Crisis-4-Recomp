from pathlib import Path
import tempfile, subprocess, shutil

here=Path(__file__).resolve().parent
src=here.parents[1]
if not shutil.which("cl"):
    raise SystemExit("Open an x64 Native Tools Command Prompt first.")
with tempfile.TemporaryDirectory() as d:
    d=Path(d)
    libs=['kernel32','user32','gdi32','winmm','imm32','ole32','oleaut32','version','uuid','advapi32','setupapi','shell32','dinput8','xinput','comctl32']
    subprocess.run(['cl','/nologo','/std:c++20','/EHsc','/utf-8','/MD','/I'+str(src/'out/SDL3-3.4.22/include'),'/I'+str(src/'system256/tc4-link'),'/I'+str(src/'system256/ps2xRuntime/include'),here/'test_gyro.cpp',src/'out/sdln/SDL3-static.lib',*[n+'.lib' for n in libs]],cwd=d, check=True)
    subprocess.run([d/'test_gyro.exe'],cwd=d, check=True)
