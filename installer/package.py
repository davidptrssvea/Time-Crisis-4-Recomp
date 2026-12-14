"""Developer-only build, using an allowlist. Never collect the prototype directory."""
from pathlib import Path
import os, subprocess as sp, zipfile, hashlib, sys, json, shutil
here=Path(__file__).resolve().parent
root=here.parent
st=root/'system256'
runtime=root/'out'
sdk=root/'dependencies/windows.zip'
csc=Path(os.environ['SystemRoot'])/'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
os.chdir(here)
base=[str(csc),'/nologo','/target:winexe','/platform:x64','/optimize+','/win32icon:TC4.ico']
exe='Time-Crisis-4-Windows-Setup.exe'
artwork=json.loads((here/'artwork.json').read_text())
def build():
    sp.run(base+['/out:Play Time Crisis 4.exe','Play.cs'],check=True)
    import re
    version=re.search(r'const string Build = "([0-9]+\.[0-9]+\.[0-9]+)"',(here/'Updates.cs').read_text('utf-8'))[1]
    cli=[arg if arg!='/target:winexe' else '/target:exe' for arg in base]
    sp.run(cli+['/define:UPDATER_CLI','/r:System.Web.Extensions.dll','/out:TC4 Updates.exe','Updates.cs'],check=True)
    records={}
    with zipfile.ZipFile('beta.zip','w',zipfile.ZIP_DEFLATED,compresslevel=5) as z:
        def add(src,key,blob=None):
            key=str(key).replace('\\','/')
            if key.lower().endswith('.rgba'):
                if not key.startswith('app/system256/') or key[14:] not in artwork:
                    raise ValueError('Unlisted artwork '+key)
            assert not key.lower().endswith(('.ps2','.elf','.chd','.8g','.7d','.ini.bak','.pyc','.log','.pdb','vpn3-guest.dll'))
            assert key not in records and ':' not in key and '..' not in key
            if blob is None: blob=src.read_bytes()
            records[key]=hashlib.sha256(blob).hexdigest()
            z.writestr(key,blob)
        def tree(src,dst):
            assert src.is_dir()
            for f in sorted(src.rglob("*")):
                if f.is_file() and not set(f.parts).intersection({'__pycache__','site-packages','.git'}) and f.suffix not in ('.pyo','.pyc'):
                    add(f,Path(dst)/f.relative_to(src))
        for name in ['Play Time Crisis 4.exe','TC4.ico','TC4 Updates.exe']:
            add(here/name,'app/'+name)
        for name in ['tc4load-system256-r14.exe','tc4link.dll']:
            add(runtime/name,'app/'+name)
        for name in ['tc4_display.py','tc4_shader_cache.py']:
            add(root/name,'app/'+name)
        with zipfile.ZipFile(sdk) as tools:
            for name in tools.namelist():
                add(None,name,tools.read(name))
        tree(here/'notices-review','app/licenses')
        for name,(size,digest) in artwork.items():
            data=(st/name).read_bytes()
            if len(data)!=size or hashlib.sha256(data).hexdigest()!=digest:
                raise ValueError('Artwork does not match manifest: '+name)
            add(st/name,'app/system256/'+name,data)
        for ext in ['bin','idx']:
            name='d3d_shaders_sm50.'+ext
            add(st/'shader-seed-r14'/name,'app/system256/shader-seed-r14/'+name)
        add(st/'tc4-link'/'updates.py','app/system256/tc4-link/updates.py')
        add(None,'app/system256/tc4-link/version.txt',(version+'\n').encode('ascii'))
        for name in ['launcher','play','linknet','chapters']:
            p=st/'tc4-link'/(name+'.py')
            source=p.read_text(encoding='utf-8')
            compile(source,p.name,'exec')
            add(p,'app/system256/tc4-link/'+p.name,source.encode('utf-8'))
        for name in ['prepare.py','artwork.json','make_guest.py','files.json','translate.toml','tc4_native_file_routes.py','build_guest_audio_rpc.py','boot-seeds.txt']:
            add(here/name,'build/'+name)
        tree(st/'guest-include','build/system256/guest-include')
        add(runtime/'ps2_recomp.exe','build/tools/ps2_recomp.exe')
    Path('payload.sha256').write_text(''.join(f'{v}  {k}\n' for k,v in records.items()),encoding='utf-8')
    print(len(records),'entries',Path('beta.zip').stat().st_size,flush=True)
if __name__=='__main__':
    if '--reuse' not in sys.argv: build()
    if '--pack' in sys.argv: sys.exit()
    sp.run(base+['/out:'+exe,'/r:System.IO.Compression.dll','/resource:beta.zip,payload','/resource:TC4.ico,emblem','/r:System.Web.Extensions.dll','Setup.cs','Updates.cs'],check=True)
    from make_update import build_patch
    build_patch()
    with open(exe,'rb') as f: digest=hashlib.file_digest(f,'sha256').hexdigest()
    Path(exe+'.sha256').write_text(digest+'  '+exe+'\n')
    print(digest)
