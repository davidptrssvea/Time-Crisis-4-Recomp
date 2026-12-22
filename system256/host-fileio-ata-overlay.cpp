#include <cstdlib>
#include <cstdlib>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>

#include "ps2_runtime.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "runtime/ee_scheduler.h"
#include "guest_api.h"
#include <windows.h>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x00100000u;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x00840000u;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount =
    (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) / 4u;
GuestFunction g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

static const Vpn3GuestApi guestApi{
    vpn3GuestApiVersion, sizeof(R5900Context), offsetof(R5900Context, pc), offsetof(R5900Context, f),
    [](PS2Runtime *runtime, uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t source,
       uint32_t next, int kind, const char *label) {

        if (target == 0x10e6a0u && std::getenv("TC4_TEST_ARCADE_IO"))
        {
            const int id = static_cast<int>(getRegU32(ctx, 4));
            if (const auto *thread = runtime->eeScheduler().thread(id))
            {
                const bool translated = runtime->hasFunction(thread->entry);
                if (!translated && thread->entry >= 0x100000u && thread->entry < 0x5ac980u)
                    std::fprintf(stderr, "[guest-branch:missing-target] StartThread target=0x%x pc=0x%x\n",
                                 thread->entry, source);
                if (std::getenv("TC4_TRACE_EE_THREADS"))
                    std::fprintf(stderr, "[TC4 EE] StartThread id=%d entry=%08x translated=%d priority=%d\n",
                                 id, thread->entry, translated, thread->currentPriority);
            }
        }
        static bool storageBootstrapped = false;
        if (target == 0x25ee00u && !storageBootstrapped && std::getenv("TC4_TEST_ORIGINAL_FILEIO"))
        {
            storageBootstrapped = true;
            const auto ioman = runtime->loadIopModule("host:rom0/IOMAN");
            std::fprintf(stderr, "[TC4 FILEIO] IOMAN from IOPRP id=%d start=%d\n",
                         ioman.moduleId, ioman.startResult);
            if (ioman.moduleId > 0 && ioman.startResult >= 0)
            {
                const auto fileio = runtime->loadIopModule("host:rom0/FILEIO");
                std::fprintf(stderr, "[TC4 FILEIO] FILEIO from IOPRP id=%d start=%d\n",
                             fileio.moduleId, fileio.startResult);
            }
        }
        static unsigned soundCount = 0;
        static const bool traceAudio = std::getenv("TC4_TRACE_EE_AUDIO") != nullptr;
        const bool interesting = traceAudio && soundCount < 1500 && (target == 0x11af80 || target == 0x11b0d8 || target == 0x11b030 ||
                                 target == 0x1112c8 || target == 0x1114a8 ||
                                 source == 0x26c25c || source == 0x26c2b0 || target == 0x24c770 || target == 0x1a6630 || target == 0x1a5e40 || source == 0x1a6690 || source == 0x23ec88 || target == 0x1a57f0 || target == 0x265460 || target == 0x26b530 ||
                                 source == 0x23e9a0 || source == 0x23ec18 || (source >= 0x25f600 && source < 0x25fa00) || (source >= 0x25ae40 && source < 0x25af50)) && soundCount++ < 1500;
        if (interesting)
            std::fprintf(stderr,"[EE audio] call at %08x to %08x a0=%08x a1=%08x a2=%08x a3=%08x t0=%08x t1=%08x\n",
                         source,target,getRegU32(ctx,4),getRegU32(ctx,5),getRegU32(ctx,6),
                         getRegU32(ctx,7),getRegU32(ctx,8),getRegU32(ctx,9));
        if (traceAudio && source == 0x25f814u)
        {
            char path[128]{};
            const uint32_t address = getRegU32(ctx, 4);
            if (address < 0x01ffff80u)
            {
                for (size_t i = 0; i + 1 < sizeof(path); ++i)
                {
                    path[i] = static_cast<char>(ram[address + i]);
                    if (path[i] == 0) break;
                }
            }
            std::fprintf(stderr, "[TC4 init] open candidate addr=%08x path=%s\n", address, path);
        }

        static unsigned waitTrace = 0;
        if (source == 0x2dc0f0u && waitTrace++ < 24u)
        {
            uint32_t savedRa = 0;
            const uint32_t sp = getRegU32(ctx, 29);
            if (sp < 0x1fffff0u)
                std::memcpy(&savedRa, ram + sp + 8u, sizeof(savedRa));
            std::fprintf(stderr, "[TC4 WAIT TRACE] source=%08x target=%08x s0=%08x a0=%08x saved-ra=%08x\n",
                         source, target, getRegU32(ctx, 16), getRegU32(ctx, 4), savedRa);
        }
        const bool dispatched = runtime->dispatchGuestBranch(ram, ctx, target, source, next,
                                            static_cast<PS2Runtime::GuestBranchKind>(kind), label);

        if (traceAudio && source == 0x26c25c && dispatched)
        {
            const uint32_t base = runtime->Load32(ram,ctx,getRegU32(ctx,28) - 0x77ec);
            const uint32_t flag = runtime->Load32(ram,ctx,base + 0x9c);
            const uint32_t signal = runtime->Load32(ram,ctx,0x00a69ac0u);
            std::fprintf(stderr,"[EE audio] completion flag base=%08x flag=%x DMA signal=%x\n",base,flag,signal);
        }
        if (interesting)
            std::fprintf(stderr,"[EE audio] return from %08x dispatched=%d pc=%08x v0=%08x\n",
                         target,dispatched,ctx->pc,getRegU32(ctx,2));
        return dispatched;
    },
    [](PS2Runtime *runtime, uint32_t cycles) noexcept {
        static const bool trace = std::getenv("TC4_TRACE_EE_THREADS") != nullptr;
        static bool reported = false;
        if (trace && !reported && runtime->memory().gs().vsyncTick.load() >= 180u)
        {
            reported = true;
            const auto snapshot = runtime->eeScheduler().snapshot();
            for (const auto &thread : snapshot.threads)
                std::fprintf(stderr, "[TC4 EE] id=%d entry=%08x pc=%08x ra=%08x priority=%d state=%d wait=%d:%d\n",
                             thread.id, thread.entry, thread.pc, thread.ra, thread.currentPriority,
                             static_cast<int>(thread.status), static_cast<int>(thread.waitReason), thread.waitId);
        }
        static const bool dumpEeFrame = std::getenv("TC4_TEST_DUMP_EE") != nullptr;
        static bool eeRegionDumped = false;
        if (dumpEeFrame && !eeRegionDumped &&
            runtime->memory().gs().vsyncTick.load() >= 187u)
        {
            eeRegionDumped = true;
            if (const uint8_t *ram = runtime->memory().getRDRAM())
            {
                if (FILE *dump = std::fopen("ee-frame-187.bin", "wb"))
                {
                    std::fwrite(ram + 0x150000u, 1, 0x20000u, dump);
                    std::fclose(dump);
                }
            }
            std::fprintf(stderr, "[TC4 debug] dumped RDRAM 0x150000-0x170000 at frame %llu\n",
                         static_cast<unsigned long long>(runtime->memory().gs().vsyncTick.load()));
        }
        return runtime->eeCheckpointDue(cycles);
    },
    [](PS2Runtime *runtime, size_t index, uint32_t ticks) noexcept {
        return runtime->eeScheduler().checkpointIdleTimer(index, ticks);
    },
    [](PS2Runtime *runtime, uint32_t ticks, uint32_t pc) { runtime->eeWaitVSyncTicks(ticks, pc); },
    [](PS2Runtime *runtime, R5900Context *ctx, int exception) {
        runtime->SignalException(ctx, static_cast<PS2Exception>(exception));
    },
    [](PS2Runtime *runtime, R5900Context *ctx) { runtime->clearLLBit(ctx); },
    [](PS2Runtime *runtime, uint8_t *ram, R5900Context *ctx, uint32_t code) {
        static unsigned traceCount = 0;
        const auto id = code ? code : getRegU32(ctx, 3);
        const auto pc = ctx->pc;
        const auto a0 = getRegU32(ctx, 4), a1 = getRegU32(ctx, 5), a2 = getRegU32(ctx, 6);
        const auto ra = getRegU32(ctx, 31);

        static const bool arcadeIo = std::getenv("TC4_TEST_ARCADE_IO") != nullptr;
        if (arcadeIo)
        {
            uint32_t entry = 0u;
            const char *service = nullptr;
            if (id == 0x22u)
            {
                if (const auto *thread = runtime->eeScheduler().thread(static_cast<int>(a0)))
                    entry = thread->entry;
                service = "StartThread";
            }
            else if (id == 0x10u || id == 0x12u || id == 0x18u || id == 0xfcu)
            {
                entry = a1;
                service = "register interrupt callback";
            }
            if (entry >= 0x100000u && entry < 0x5ac980u && !runtime->hasFunction(entry))
                std::fprintf(stderr, "[guest-branch:missing-target] %s target=0x%x pc=0x%x\n",
                             service, entry, pc);
        }
        runtime->handleSyscall(ram, ctx, code);
        if (((ra >= 0x25f600u && ra < 0x25fa00u) || id == 0x40u || id == 0x41u || id == 0x42u || id == 0x44u || id == 0x74u || id == 0x83u) && traceCount++ < 400u)
        {
            uint32_t first = 0, second = 0;
            std::memcpy(&first, ram + 0x1218Cu, 4);
            std::memcpy(&second, ram + 0x120E8u, 4);
            std::fprintf(stderr,"[EE syscall] pc=%08x id=%02x ra=%08x a0=%08x a1=%08x a2=%08x v0=%08x mirror=%08x/%08x\n",
                         pc,id,ra,a0,a1,a2,getRegU32(ctx,2),first,second);
        }
    },
    [](PS2Runtime *runtime, uint8_t *ram, R5900Context *ctx, uint32_t address) {
        runtime->executeVU0Microprogram(ram, ctx, address);
    },
    [](PS2Runtime *runtime, uint8_t *ram, R5900Context *ctx, uint32_t address) {
        runtime->vu0StartMicroProgram(ram, ctx, address);
    },
    [](PS2Runtime *runtime, uint8_t *ram, R5900Context *ctx, uint32_t address, void *target) {
        const auto value = runtime->Load128(ram, ctx, address);
        std::memcpy(target, &value, sizeof(value));
    },
    [](PS2Runtime *runtime, uint8_t *ram, R5900Context *ctx, uint32_t address, const void *source) {
        __m128i value;
        std::memcpy(&value, source, sizeof(value));
        runtime->Store128(ram, ctx, address, value);
    },
    [](const char *message) { throw std::runtime_error(message); },
#define VPN3_ACCESS(bits, type) \
    [](PS2Runtime *r, uint8_t *ram, R5900Context *c, uint32_t a) { return r->Load##bits(ram, c, a); }, \
    [](PS2Runtime *r, uint8_t *ram, R5900Context *c, uint32_t a, type v) { r->Store##bits(ram, c, a, v); },
    VPN3_SCALAR_ACCESS(VPN3_ACCESS)
#undef VPN3_ACCESS
#define VPN3_OP(name) [](PS2Runtime *r, uint8_t *ram, R5900Context *c) { r->name(ram, c); },
    VPN3_EE_OPERATIONS(VPN3_OP)
#undef VPN3_OP
#define VPN3_STUB(name) ps2_stubs::name,
    VPN3_GUEST_STUB_LIST(VPN3_STUB)
#undef VPN3_STUB
#define VPN3_SYSCALL(name) ps2_syscalls::name,
    VPN3_GUEST_SYSCALL_LIST(VPN3_SYSCALL)
#undef VPN3_SYSCALL
};

int vpn3RuntimeMain(int argc, char *argv[]);

int main(int argc, char **argv)
{
    const auto modulePath = std::filesystem::current_path() / L"vpn3-guest.dll";
    const HMODULE module = LoadLibraryExW(modulePath.c_str(), nullptr,
                                         LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!module)
    {
        std::fprintf(stderr, "Could not load the locally compiled guest (Win32 %lu).\n", GetLastError());
        return 2;
    }
    const FARPROC entry = GetProcAddress(module, "vpn3AttachGuest");
    const auto attach = reinterpret_cast<Vpn3AttachGuest>(entry);
    Vpn3GuestTable table{};
    if (!attach || !attach(&guestApi, &table) || !table.functions || table.base % 4u ||
        table.base < g_ps2RecompiledFunctionTableBase || table.end > g_ps2RecompiledFunctionTableEnd ||
        table.end <= table.base || (table.end - table.base) / 4u != table.count)
    {
        std::fputs("The guest module does not match this runtime.\n", stderr);
        return 3;
    }
    const size_t offset = (table.base - g_ps2RecompiledFunctionTableBase) / 4u;
    std::memcpy(g_ps2RecompiledFunctionTable + offset, table.functions, table.count * sizeof(GuestFunction));
    std::fprintf(stderr, "Loaded local guest module (%u address slots).\n", table.count);
    return vpn3RuntimeMain(argc, argv);
}
