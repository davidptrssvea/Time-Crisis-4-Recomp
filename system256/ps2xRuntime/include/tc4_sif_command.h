#pragma once

#include "ps2x/iop/iop_types.h"

namespace tc4
{
    // The local runtime extends the synchronous SIF transfer notification with
    // command delivery. sourceAddress points to the EE command packet and
    // destinationAddress is the command ID.
    constexpr auto sifCommandTransfer = static_cast<ps2x::iop::SifTransferKind>(2u);
    constexpr uint32_t sifSetSoftwareRegister = 0x80000001u;
    constexpr uint32_t sifCommandHeaderSize = 16u;
    constexpr uint32_t sifCommandMaxSize = 112u;
}
