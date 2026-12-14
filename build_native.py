"""Build the shared Windows host, transport and PS2Recomp tool from source.
Run from the x64 Native Tools prompt. No game files are read during this build.
"""
import argparse, concurrent.futures, hashlib, json, os, shutil, subprocess as sp, sys
from pathlib import Path
from collections import defaultdict

root=Path(__file__).resolve().parent
os.chdir(root)
out=Path('out')
out.mkdir(exist_ok=True)
cli=argparse.ArgumentParser()
cli.add_argument('-j',type=int,default=3,help='parallel compilations')
cli.add_argument('--resume',action='store_true',help='reuse successful compilations if sources and flags match, after an interrupted build')
args=cli.parse_args()
for name in ['cl','lib','link','rc','ml64']:
    if not shutil.which(name+'.exe'):
        raise SystemExit('Open the Visual Studio x64 Native Tools Command Prompt first.')
jobs=json.loads(Path('native/jobs.json').read_text())
libs=defaultdict(list)
def unit(j):
    group,source,flags=j
    stem=Path(source).stem
    name=group+'-'+stem+'-'+hashlib.sha256(source.encode()).hexdigest()[:10]
    return out/(name+'.obj')
def execute(command,label):
    log=out/(label+'.log')
    with log.open('wb') as stream:
        r=sp.run(command,stdout=stream,stderr=sp.STDOUT,stdin=sp.DEVNULL)
    if r.returncode:
        print(log.read_text(errors='replace')[-1300:],flush=True)
        raise RuntimeError(f'{label} failed, see {log}')
# SDL is a static build dependency. Users install and update the same runtime files.
import tarfile
archive = Path('dependencies/SDL3-3.4.22.tar.gz')
if not archive.is_file() or hashlib.sha256(archive.read_bytes()).hexdigest() != '60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427':
    raise SystemExit('Missing or incorrect SDL3 source archive. See BUILD.md.')
if not shutil.which('cmake') or not shutil.which('ninja'):
    raise SystemExit('Building SDL3 requires CMake and Ninja. See BUILD.md.')
sdl = out/'SDL3-3.4.22'
if not (sdl/'.extracted').exists():
    with tarfile.open(archive) as package:
        package.extractall(out, filter='data')
    (sdl/'.extracted').touch()
options = '-DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_AUDIO=OFF -DSDL_VIDEO=OFF -DSDL_RENDER=OFF -DSDL_GPU=OFF -DSDL_CAMERA=OFF -DSDL_DIALOG=OFF -DSDL_HAPTIC=OFF -DSDL_POWER=OFF -DSDL_TRAY=OFF -DSDL_OPENGL=OFF -DSDL_VULKAN=OFF -DSDL_JOYSTICK=ON -DSDL_HIDAPI=ON -DSDL_SENSOR=ON -DCMAKE_BUILD_TYPE=Release'.split()
execute(['cmake','-S',str(sdl),'-B','out/sdln','-G','Ninja',*options],'sdl-config')
execute(['cmake','--build','out/sdln','--target','SDL3-static','-j',str(max(1,args.j))],'sdl-build')
for group, source, flags in jobs:
    if group=='tc4link':
        flags.append('/Iout/SDL3-3.4.22/include')
pch={}
def compile_one(j):
    group,source,flags=j
    obj=unit(j)
    stamp=obj.with_suffix('.sha256')
    digest=hashlib.sha256(Path(source).read_bytes()+json.dumps(flags).encode()).hexdigest()
    if args.resume and obj.is_file() and stamp.exists() and stamp.read_text()==digest:
        return
    stamp.write_text('')
    if source.lower().endswith('.asm'):
        execute(['ml64.exe','/nologo','/c','/Fo'+str(obj),source],obj.stem)
    else:
        execute(['cl.exe','/I.',*flags,*pch.get(tuple(flags),[]),'/Fo'+str(obj),source],obj.stem)
    if not obj.is_file():
        raise RuntimeError('No object file for '+source)
    stamp.write_text(digest)
if len(set(map(unit,jobs)))!=len(jobs):
    raise ValueError('Duplicate build target')
for j in jobs: libs[j[0]].append(str(unit(j)))
for group,source,flags in jobs:
    key=tuple(flags)
    header=next((x[3:] for x in flags if x.startswith('/FI') and x.endswith('/PrecompiledHeader.h')),None)
    if not header or key in pch:continue
    stem='pch-'+str(len(pch))
    src=out/(stem+'.cpp')
    src.write_text('// Includes are supplied by /FI in jobs.json.\n')
    fp='/Fpout/'+stem+'.pch'
    obj='out/'+stem+'.obj'
    execute(['cl.exe','/I.',*flags,fp,'/Yc'+header,'/Fo'+obj,str(src)],stem)
    libs[group].append(obj)
    pch[key]=[fp,'/Yu'+header]
errors=[]
# Start one file per compilation group early to expose missing dependencies quickly.
first=[next(j for j in jobs if j[0]==g) for g in libs]
ordered=first+[j for j in jobs if j not in first]
with concurrent.futures.ThreadPoolExecutor(max(1,args.j)) as pool:
    todo={pool.submit(compile_one,j):j for j in ordered}
    for count,future in enumerate(concurrent.futures.as_completed(todo),1):
        try: future.result()
        except RuntimeError as err:
            print(err,flush=True)
            errors.append(str(err))
        if count%30==0:print(count,'of',len(jobs),'compiled or checked',flush=True)
if errors: raise SystemExit(f'{len(errors)} compilation failures')
def invoke(tool,items,label):
    rsp=out/(label+'.rsp')
    rsp.write_text('\n'.join(items)+'\n',encoding='ascii')
    execute([tool+'.exe','/NOLOGO','@'+str(rsp)],label)
for g,objects in libs.items():
    if g in ['tc4link','host','ps2_recomp']:continue
    invoke('lib',['/OUT:out/'+g+'.lib',*objects],g)
execute(['rc.exe','/nologo','/i','installer','/fo','out/host-icon.res','installer/host-icon.rc'],'icon')
def link(name,items):
    invoke('link',['/LTCG','/OUT:out/'+name,*items],name)
link('tc4link.dll',['/DLL','/IMPLIB:out/tc4link.lib',*libs['tc4link'], 'out/sdln/SDL3-static.lib',
    *[n+'.lib' for n in 'kernel32 user32 gdi32 winmm imm32 ole32 oleaut32 version uuid advapi32 setupapi shell32 dinput8 xinput'.split()]])
link('ps2_recomp.exe',[*libs['ps2_recomp'],*[f'out/{g}.lib' for g in ['ps2_recomp_lib','fmt','dwarf','rabbitizer']],
    *[n+'.lib' for n in 'kernel32 user32 gdi32 winspool shell32 ole32 oleaut32 uuid comdlg32 advapi32'.split()]])
link('tc4load-system256-r14.exe',[*libs['host'],'out/host-icon.res',
    *['/DELAYLOAD:'+n+'.dll' for n in 'zstd libpng16 libwebp jpeg62 dxcompiler'.split()],
    *['out/'+n+'.lib' for n in 'tc4link ps2_runtime ps2_iop raylib kzvu kzgs'.split()],
    *['native/deps/kzgs-deps/deps/lib/'+n+'.lib' for n in 'zstd libpng16 libwebp jpeg dxcompiler DirectX-Guids'.split()],
    *[n+'.lib' for n in 'd3d11 d3d12 dxgi d3dcompiler dxguid pathcch shlwapi dwmapi PowrProf OneCore comsuppw delayimp opengl32 glu32 winmm user32 gdi32 shell32 ole32 oleaut32 advapi32 ws2_32 comctl32'.split()]])
print('Built the Windows host, transport and recompiler in out.')
