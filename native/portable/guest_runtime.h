#pragma once

#include <cstdlib>
#include "guest_api.h"
#include "guest_context.h"
#include "runtime/ps2_address.h"

extern const Vpn3GuestApi *vpn3GuestApi;

class PS2Runtime
{
public:
    using RecompiledFunction = GuestFunction;
    enum class GuestBranchKind {DirectJump, DirectCall, IndirectJump, IndirectCall, Return};

    static bool isSpecialAddress(uint32_t address) { return Ps2IsSpecialAddress(address); }
    bool dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t source,
                             uint32_t fallthrough, GuestBranchKind kind, const char *label)
    {
        return vpn3GuestApi->dispatch(this, ram, ctx, target, source, fallthrough, static_cast<int>(kind), label);
    }

    bool eeCheckpointDue(uint32_t cycles = 32u) noexcept { return vpn3GuestApi->checkpoint(this, cycles); }
    PS2Runtime &eeScheduler() { return *this; }
    bool checkpointIdleTimer(size_t index, uint32_t ticks) noexcept
    {
        return vpn3GuestApi->checkpointIdle(this, index, ticks);
    }
    [[noreturn]] void eeWaitVSyncTicks(uint32_t ticks, uint32_t resumePc)
    {
        vpn3GuestApi->waitVSync(this, ticks, resumePc);
        std::abort();
    }
    void SignalException(R5900Context *ctx, PS2Exception exception)
    {
        vpn3GuestApi->signal(this, ctx, static_cast<int>(exception));
    }
    void clearLLBit(R5900Context *ctx) { vpn3GuestApi->clearLLBit(this, ctx); }
    void handleSyscall(uint8_t *ram, R5900Context *ctx, uint32_t code)
    {
        vpn3GuestApi->syscall(this, ram, ctx, code);
    }
    void executeVU0Microprogram(uint8_t *ram, R5900Context *ctx, uint32_t address)
    {
        vpn3GuestApi->microprogram(this, ram, ctx, address);
    }
    void vu0StartMicroProgram(uint8_t *ram, R5900Context *ctx, uint32_t address)
    {
        vpn3GuestApi->startMicroprogram(this, ram, ctx, address);
    }
    __m128i Load128(uint8_t *ram, R5900Context *ctx, uint32_t address)
    {
        __m128i value;
        vpn3GuestApi->read128(this, ram, ctx, address, &value);
        return value;
    }
    void Store128(uint8_t *ram, R5900Context *ctx, uint32_t address, __m128i value)
    {
        vpn3GuestApi->write128(this, ram, ctx, address, &value);
    }
#define VPN3_ACCESS(bits, type) \
    type Load##bits(uint8_t *ram, R5900Context *ctx, uint32_t address) \
    { return vpn3GuestApi->read##bits(this, ram, ctx, address); } \
    void Store##bits(uint8_t *ram, R5900Context *ctx, uint32_t address, type value) \
    { vpn3GuestApi->write##bits(this, ram, ctx, address, value); }
    VPN3_SCALAR_ACCESS(VPN3_ACCESS)
#undef VPN3_ACCESS
#define VPN3_OP(name) \
    void name(uint8_t *ram, R5900Context *ctx) { vpn3GuestApi->name(this, ram, ctx); }
    VPN3_EE_OPERATIONS(VPN3_OP)
#undef VPN3_OP
};

extern const uint32_t g_ps2RecompiledFunctionTableBase;
extern const uint32_t g_ps2RecompiledFunctionTableEnd;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount;
extern GuestFunction g_ps2RecompiledFunctionTable[];

[[noreturn]] inline void portableGuestError(const char *message)
{
    vpn3GuestApi->error(message);
    std::abort();
}
