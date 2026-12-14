from pathlib import Path
import sys
root=Path(__file__).resolve().parent
def guest():
    source = (root/"build_guest_audio_rpc.py").read_text(encoding="utf-8")
    native_graphics = "--graphics-native" in sys.argv[2:]
    if native_graphics:
        sys.argv.remove("--graphics-native")
    generated = "system256/graphics-native" if native_graphics else "output-system256"
    output = "vpn3-guest-graphics.dll" if native_graphics else "vpn3-guest.dll"
    source = source.replace('root/"output-audio-rpc"', f'root/"{generated}"')
    source = source.replace('root/"tools/guest-include"', 'root/"system256/guest-include"')
    source = source.replace('root/"native"', 'root/"system256/native"')
    source = source.replace('root/"vpn3-guest.dll"', f'root/"system256/{output}"')
    # TC4LOAD keeps its file, audio and graphics libraries together in the executable.
    bounded_dispatch = '''    if depth<5:
        for value,kind in dispatch.findall(code):
            address=int(value,16)
            if 0x100000<=address<0x340000:
                pending.append((address,depth+1))
'''
    static_dispatch = '''    for value, _kind in dispatch.findall(code):
        address = int(value, 16)
        if 0x100000 <= address < 0x38EC2C:
            pending.append((address, depth + 1))
'''
    assert source.count(bounded_dispatch) == 1
    source = source.replace(bounded_dispatch, static_dispatch)
    # Retain all recognized routines in the EE code region. Scene and media callback
    # tables can install these without any static JAL from the initial loader.
    initial_queue = "pending=deque((addr,0) for addr in [entry,*(int(value,16) for value in sys.argv[1:])])"
    whole_code_queue = """roots = [entry, *(int(value, 16) for value in sys.argv[1:])]
roots.extend(sorted({
    address for address, owner in owners.items()
    if 0x100000 <= address < 0x38EC2C and owner.endswith(f"_0x{address:x}")
}))
pending = deque((address, 0) for address in roots)"""
    assert source.count(initial_queue) == 1
    source = source.replace(initial_queue, whole_code_queue)
    # Keep existing functions in their current compilation units when a probe finds a new entry.
    # Packing the whole sorted list again would rebuild every unit after the insertion.
    begin = source.index("files=[]\nunits=[]; size=0")
    end = source.index("def materialize(", begin)
    source = source[:begin] + r'''unit_by_function = {}
for path in sorted(batch.glob("guest-*.cpp")):
    for function in re.findall(r"^void (\w+_0x[0-9a-fA-F]+)\(", path.read_text(encoding="utf-8"), re.M):
        unit_by_function[function] = path.name
units = {}
for function, body in sorted(chosen.items()):
    bucket = int(function.rsplit("_0x", 1)[1], 16) >> 14
    unit = unit_by_function.get(function, f"guest-segment-{bucket:04x}.cpp")
    units.setdefault(unit, []).append(body + "\n")

''' + source[end:]
    source = source.replace('sources=[materialize(f"guest-{i:02}.cpp",content) for i,content in enumerate(files)]',
                            'sources=[materialize(unit,"".join(bodies)) for unit,bodies in sorted(units.items())]')
    # Report the original disk-status result, before TC4LOAD chooses its boot path.
    source = "from tc4_native_file_routes import route_file_io\n" + source
    assignment = '    code=path.read_text(encoding="utf-8")\n'
    trace = r'''    code = route_file_io(func, code)
    if func == "sub_0038E9F0_0x38e9f0":
        # The last routine returns at 0x38ec20, followed by its delay slot and
        # padding. The translator sees the static data that follows as code.
        code = code.split("\nlabel_38ec2c:", 1)[0] + "\n}\n"
        code = re.sub(r"^ +case 0x([0-9a-f]+)u: goto label_[0-9a-f]+;\n",
                      lambda match: match[0] if int(match[1], 16) < 0x38ec2c else "",
                      code, flags=re.MULTILINE)
    # VCALLMSR reads CMSAR0, a control register outside the 16 general VI registers.
    code = code.replace("ctx->vi[27] & 0x1FF", "ctx->vu0_cmsar0 & 0x1FF")
    # VF0 is hardwired to (0, 0, 0, 1). Keep the source read, including for LQC2.
    code = code.replace("ctx->vu0_vf[0] = ", "(void)")
    # LQ and SQ silently clear the low address bits. COP2 quadword transfers
    # use a separate alignment rule and keep the original address here.
    code = re.sub(r"(// 0x[0-9a-f]+: 0x[0-9a-f]+  (?:lq|sq)\s[^\n]*\n"
                  r"(?: +ctx->pc = 0x[0-9a-f]+u;\n)?[^\n]*?\b(?:READ|WRITE)128\()ADD32\(",
                  r"\g<1>~15u & ADD32(", code)
    if func == "sub_0023FAE0_0x23fae0":
        marker = "label_23fb0c:\n"
        assert code.count(marker) == 1
        code = code.replace(marker, marker +
            '    std::fprintf(stderr, "[TC4 HDD STATUS] devctl result=%d\\n", GPR_S32(ctx, 2));\n')
    if func == "sub_00115190_0x115190":
        marker = "label_1153fc:\n"
        assert code.count(marker) == 1
        code = code.replace(marker, marker +
            '    std::fprintf(stderr, "[TC4 DEVCTL] code=%04x completion=%08x result=%d\\n", GPR_U32(ctx, 21), GPR_U32(ctx, 16), static_cast<int32_t>(READ32(ADD32(GPR_U32(ctx, 29), 52))));\n')
'''
    assert source.count(assignment) == 1
    source = source.replace(assignment, assignment + trace)
    source = source.replace('if func in chosen:\n        table.append',
                            'if func in chosen and (func != "sub_0038E9F0_0x38e9f0" or addr < 0x38ec2c):\n        table.append')
    # Entry points from the original module-initialization dispatch table.
    module_initializers = ['174d70', '174f48', '177660', '185b30', '16f470', '170fd0', '185828']
    base_entries = (root / "boot-seeds.txt").read_text().split()
    audio_entries = ["11b030", "11af80", "11b0d8", "265730"]
    # Original Sofdec channel-open and stream reader callbacks installed at 0x174360/0x170398.
    stream_callbacks = [
        "186680", "1866d0", "186720", "186770",
        "16f2e0", "16f300", "16f320", "16f340", "16f360",
        "187060", "1870d0", "187140", "1871b0", "187220", "187298", "187308", "187390",
        "17db90", "17dc98", "17dd40", "17dd68",
    ]
    sys.argv[1:] = list(dict.fromkeys(base_entries + audio_entries + module_initializers + stream_callbacks + sys.argv[2:]))
    exec(compile(source, "<guest 64 MiB>", "exec"),{"__file__":str(root/"build_guest_audio_rpc.py"),"__name__":"__main__"})


guest()
