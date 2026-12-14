#pragma once
#include "ps2_runtime.h"
namespace ps2_stubs {
#define VPN3_FORWARD(name) inline void name(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) { vpn3GuestApi->stub_##name(ram, ctx, runtime); }
VPN3_GUEST_STUB_LIST(VPN3_FORWARD)
#undef VPN3_FORWARD
}
