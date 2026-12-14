from collections import deque
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re, subprocess, sys
root=Path(__file__).parent
generated=root/"output-audio-rpc"
headers=root/"tools/guest-include"
compiler=root/"tools/llvm-mingw/bin/x86_64-w64-mingw32-clang++.exe"
batch=root/"native"
batch.mkdir(exist_ok=True)
entry=0x100008
flags=subprocess.CREATE_NO_WINDOW|subprocess.BELOW_NORMAL_PRIORITY_CLASS
args=("-std=gnu++20","-msse4.1","-O1","-fno-exceptions","-funwind-tables","-I",headers,"-I",generated)
mapping=re.compile(r"g_ps2RecompiledFunctionTable\[(\d+)\] = (\w+); // 0x([\da-f]+)")
owners={}
rows=[]
with (generated/"register_functions.cpp").open() as table:
    for line in table:
        if found:=mapping.search(line):
            idx,func,pc=found.groups()
            addr=int(pc,16)
            owners[addr]=func
            rows.append((idx,func,addr))
pending=deque((addr,0) for addr in [entry,*(int(value,16) for value in sys.argv[1:])])
direct=re.compile(r"\b(\w+_0x[\da-f]+)\(rdram, ctx, runtime\);")
dispatch=re.compile(r"dispatchGuestBranch\(rdram, ctx, 0x([\da-f]+)u,.*?GuestBranchKind::(DirectCall|DirectJump)",re.I)
chosen={}
while pending:
    target,depth=pending.popleft()
    func=owners.get(target) if isinstance(target,int) else target
    if not func or func in chosen:
        continue
    path=generated/(func+".cpp")
    if not path.is_file():
        continue
    code=path.read_text(encoding="utf-8")
    chosen[func]=code.replace("throw std::runtime_error(", "portableGuestError(")
    pending.extendleft((name,depth) for name in direct.findall(code) if name!=func)
    if depth<5:
        for value,kind in dispatch.findall(code):
            address=int(value,16)
            if 0x100000<=address<0x340000:
                pending.append((address,depth+1))
assert owners[entry] in chosen
print("Building",len(chosen),"functions,",sum(map(len,chosen.values())),"C++ bytes",flush=True)
files=[]
units=[]; size=0
for name,body in sorted(chosen.items()):
    if units and size+len(body)>500000:
        files.append("".join(units)); units=[]; size=0
    units.append(body+"\n"); size+=len(body)
if units:
    files.append("".join(units))

def materialize(name,contents):
    file=batch/name
    if not file.exists() or file.read_text(encoding="utf-8")!=contents:
        file.write_text(contents,encoding="utf-8")
    return file

sources=[materialize(f"guest-{i:02}.cpp",content) for i,content in enumerate(files)]
table=["""#include <cstdio>
#include "ps2_runtime.h"
#include "ps2_recompiled_functions.h"
extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000u;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x5ac980u;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 1225312u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1225312u] = {};
namespace {
void loaderEntry(uint8_t* ram,R5900Context* ctx,PS2Runtime* runtime) {
    std::fputs("[TC4LOAD] Entered translated x64 loader at guest PC 0x00100008.\\n",stderr);
    sub_00100008_0x100008(ram,ctx,runtime);
}
struct Initializer { Initializer() {
"""]
for idx,func,addr in rows:
    if func in chosen:
        table.append(f"g_ps2RecompiledFunctionTable[{idx}] = {'loaderEntry' if addr==entry else func};\n")
table.append("} } initialize;\n}\n")
sources.extend((materialize("function_table.cpp","".join(table)),headers/"guest_entry.cpp"))

def execute(command,label):
    with (batch/label).open("wb") as stream:
        result=subprocess.run(command,cwd=batch,stdin=subprocess.DEVNULL,stdout=stream,
                              stderr=subprocess.STDOUT,creationflags=flags)
    if result.returncode:
        print((batch/label).read_text(errors="replace")[-4500:],flush=True)
        result.check_returncode()

def compile_one(source):
    obj=batch/(source.stem+".obj")
    if not obj.exists() or obj.stat().st_mtime<source.stat().st_mtime:
        execute([compiler,*args,"-c",source,"-o",obj],source.stem+".log")
    return obj

with ThreadPoolExecutor(max_workers=4) as pool:
    objects=list(pool.map(compile_one,sources))
response=materialize("link.rsp","\n".join(f'"{item.name}"' for item in objects))
execute([compiler,"-shared","-static","-o",root/"vpn3-guest.dll","@"+response.name],"link.log")
print("Linked x64 TC4LOAD guest DLL",flush=True)

