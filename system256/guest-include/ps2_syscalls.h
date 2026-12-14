#pragma once
#include "ps2_runtime.h"
namespace ps2_syscalls {
#define VPN3_FORWARD(name) inline void name(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) { vpn3GuestApi->call_##name(ram, ctx, runtime); }
VPN3_GUEST_SYSCALL_LIST(VPN3_FORWARD)
#undef VPN3_FORWARD
}
