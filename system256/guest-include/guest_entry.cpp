#include "ps2_runtime.h"

const Vpn3GuestApi *vpn3GuestApi = nullptr;

#ifdef _WIN32
#define VPN3_EXPORT __declspec(dllexport)
#else
#define VPN3_EXPORT __attribute__((visibility("default")))
#endif

extern "C" VPN3_EXPORT bool vpn3AttachGuest(const Vpn3GuestApi *api, Vpn3GuestTable *table)
{
    if (!api || !table || api->version != vpn3GuestApiVersion ||
        api->contextSize != sizeof(R5900Context) ||
        api->contextPc != offsetof(R5900Context, pc) ||
        api->contextFpu != offsetof(R5900Context, f))
        return false;
    vpn3GuestApi = api;
    *table = {g_ps2RecompiledFunctionTableBase, g_ps2RecompiledFunctionTableEnd,
              g_ps2RecompiledFunctionTableSlotCount, g_ps2RecompiledFunctionTable};
    return true;
}
