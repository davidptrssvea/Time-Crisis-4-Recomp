#pragma once

#include <cstddef>
#include <cstdint>
#include "guest_call_list.h"

struct R5900Context;
class PS2Runtime;
using GuestFunction = void (*)(uint8_t *, R5900Context *, PS2Runtime *);

#define VPN3_SCALAR_ACCESS(X) X(8, uint8_t) X(16, uint16_t) X(32, uint32_t) X(64, uint64_t)
#define VPN3_EE_OPERATIONS(X) X(handleBreak) X(handleTrap) X(handleTLBR) X(handleTLBWI) X(handleTLBWR) X(handleTLBP)

inline constexpr uint32_t vpn3GuestApiVersion = 1;

struct Vpn3GuestApi
{
    uint32_t version;
    uint32_t contextSize;
    uint32_t contextPc;
    uint32_t contextFpu;
    bool (*dispatch)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t, uint32_t, uint32_t, int, const char *);
    bool (*checkpoint)(PS2Runtime *, uint32_t) noexcept;
    bool (*checkpointIdle)(PS2Runtime *, size_t, uint32_t) noexcept;
    void (*waitVSync)(PS2Runtime *, uint32_t, uint32_t);
    void (*signal)(PS2Runtime *, R5900Context *, int);
    void (*clearLLBit)(PS2Runtime *, R5900Context *);
    void (*syscall)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t);
    void (*microprogram)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t);
    void (*startMicroprogram)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t);
    void (*read128)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t, void *);
    void (*write128)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t, const void *);
    void (*error)(const char *);
#define VPN3_ACCESS(bits, type) \
    type (*read##bits)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t); \
    void (*write##bits)(PS2Runtime *, uint8_t *, R5900Context *, uint32_t, type);
    VPN3_SCALAR_ACCESS(VPN3_ACCESS)
#undef VPN3_ACCESS
#define VPN3_OP(name) void (*name)(PS2Runtime *, uint8_t *, R5900Context *);
    VPN3_EE_OPERATIONS(VPN3_OP)
#undef VPN3_OP
#define VPN3_STUB(name) GuestFunction stub_##name;
    VPN3_GUEST_STUB_LIST(VPN3_STUB)
#undef VPN3_STUB
#define VPN3_SYSCALL(name) GuestFunction call_##name;
    VPN3_GUEST_SYSCALL_LIST(VPN3_SYSCALL)
#undef VPN3_SYSCALL
};

struct Vpn3GuestTable
{
    uint32_t base;
    uint32_t end;
    uint32_t count;
    const GuestFunction *functions;
};

using Vpn3AttachGuest = bool (*)(const Vpn3GuestApi *, Vpn3GuestTable *);
