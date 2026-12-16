    // Indirect table entry 0x4cf0f8 is a small signed-division thunk
    // missing from the generated table. Tail-call the existing function
    // with its original argument and keep the caller's return address.
    if(sourcePc==0x349404u && rdram && std::getenv("TC4_LINK_ID") && targetPc==0x34ca70u && kind==GuestBranchKind::IndirectCall){
        const unsigned p=getRegU32(ctx,4);
        if(p<=PS2_RAM_SIZE-0x64u){
            const auto arg=int32_t(readVpn3Word(rdram,p+0x60u))/5;
            ctx->r[5]=_mm_cvtsi64_si128(arg);
            targetPc=0x34caa0u;
        }
    }
    if ((targetPc>=0x363700u && targetPc<0x366c40u) || (sourcePc>=0x365600u && sourcePc<0x366c40u) || targetPc==0x346400u || targetPc==0x346dd0u){
        static const bool linked = std::getenv("TC4_LINK_ID")!=nullptr;
        // Solo keeps its own controls and save profile. Only emulate the
        // right cabinet switch, without opening a Link Play transport.
        static const bool soloRight=!linked && std::getenv("TC4_SOLO_P2")!=nullptr;
        if(soloRight && targetPc==0x346400u && rdram &&
           (kind==GuestBranchKind::DirectCall || kind==GuestBranchKind::IndirectCall)){
            ctx->r[2]=_mm_cvtsi64_si128(int(readVpn3Word(rdram,0xc1e11c)|64u));
            ctx->pc=fallthroughPc;
            return true;
        }
        if(linked && rdram && (kind==GuestBranchKind::DirectCall || kind==GuestBranchKind::IndirectCall)){
            unsigned out=0;
            if(tc4link(rdram, targetPc, sourcePc, getRegU32(ctx,4), getRegU32(ctx,5), getRegU32(ctx,6),getRegU32(ctx,28), (unsigned)m_memory.gs().vsyncTick.load(std::memory_order_relaxed), &out)){
                ctx->r[2]=_mm_cvtsi64_si128((int)out);
                ctx->pc=fallthroughPc;
                return true;
            }
        }
    }
