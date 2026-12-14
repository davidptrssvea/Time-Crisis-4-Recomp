"""Keep host-backed paths on VFS and send HDD/PFS descriptors to TC4LOAD's FILEIO."""

FD_HOOKS = {
    'sub_00112B78_0x112b78': ('112B78', 'sceClose'),
    'sub_00112CF0_0x112cf0': ('112CF0', 'sceLseek'),
    'sub_00112F30_0x112f30': ('112F30', 'sceRead'),
    'sub_001131A0_0x1131a0': ('1131A0', 'sceWrite'),
    'sub_00113460_0x113460': ('113460', 'sceIoctl'),
    'sub_001137E8_0x1137e8': ('1137E8', None),
    'sub_00114F50_0x114f50': ('114F50', None),
}


def insert(code, anchor, statement):
    assert code.count(anchor) == 1, anchor
    return code.replace(anchor, statement + anchor, 1)


def route_file_io(name, code):
    dispatch = '    switch (ctx->pc) {'
    if name == 'sub_001128E8_0x1128e8':
        code = insert(code, dispatch, '''    if (ctx->pc == 0x1128E8u)
    {
        char device[4]{};
        const uint32_t path = GPR_U32(ctx, 4);
        if (path)
        {
            for (unsigned index = 0; index < 3; ++index)
            {
                device[index] = static_cast<char>(READ8(path + index));
                if (device[index] == '\\0')
                    break;
            }
        }
        const bool onDisk = (device[0] == 'h' && device[1] == 'd' && device[2] == 'd') ||
                            (device[0] == 'p' && device[1] == 'f' && device[2] == 's');
        if (!onDisk)
        {
            ctx->pc = GPR_U32(ctx, 31);
            ps2_stubs::sceOpen(rdram, ctx, runtime);
            return;
        }
        char onDiskPath[128]{};
        for (unsigned index = 0; index + 1 < sizeof(onDiskPath); ++index)
        {
            onDiskPath[index] = static_cast<char>(READ8(path + index));
            if (onDiskPath[index] == '\\0')
                break;
        }
        std::fprintf(stderr, "[TC4 FILEIO] native %.3s open %s\\n", device, onDiskPath);
    }
''')
        return insert(code, '    // 0x112b70: 0x3e00008  jr          $ra', '''    if (GPR_S32(ctx, 2) >= 0)
        SET_GPR_S32(ctx, 2, static_cast<int32_t>(GPR_U32(ctx, 2) | 0x20000000u));
''')
    if name in FD_HOOKS:
        address, service = FD_HOOKS[name]
        fallback = f'''        else
        {{
            ctx->pc = GPR_U32(ctx, 31);
            ps2_stubs::{service}(rdram, ctx, runtime);
            return;
        }}
''' if service else ''
        return insert(code, dispatch, f'''    if (ctx->pc == 0x{address}u)
    {{
        const uint32_t descriptor = GPR_U32(ctx, 4);
        if ((descriptor & 0xE0000000u) == 0x20000000u)
            SET_GPR_U32(ctx, 4, descriptor & ~0x20000000u);
{fallback}    }}
''')
    return code
