// The guest uses f21 (half-width) for both the latched hit and the live
// pointer, after validating JVS coordinates against its original bounds.
// Narrow the divisor once per main player update, preserving Y and UI input.
if(sourcePc==0x27c09cu && targetPc==0x26e3d0u && tc4wide::active.load()) {
    ctx->f[21] = tc4wide::aimHalfWidth(ctx->f[21]);
}
if(sourcePc==0x27c298u && targetPc==0x26e3d0u && rdram && tc4wide::active.load()) {
    static const bool traceAim=std::getenv("TC4_TEST_SCREEN_AIM")!=nullptr;
    if(traceAim) {
        const uint32_t p=getRegU32(ctx,19), a=getRegU32(ctx,20);
        if(p>=0x100000u && p<=PS2_RAM_SIZE-0x34u && a>=0x100000u && a<=PS2_RAM_SIZE-0x24u && readVpn3Word(rdram,p+8)) {
            float x,y;
            std::memcpy(&x,rdram+a+12,4);std::memcpy(&y,rdram+a+16,4);
            std::fprintf(stderr,"[TC4 XY] frame=%llu x=%d y=%d half=%.3f dir=%.6f,%.6f\n",
               (unsigned long long)m_memory.gs().vsyncTick.load(),int(readVpn3Word(rdram,p)),int(readVpn3Word(rdram,p+4)),ctx->f[21],x,y);
        }
    }
}
// The standard viewport and clip matrices are refreshed by the game for each view.
// Only change the main view. Do not apply a second transform to alternate passes.
if (rdram && sourcePc == 0x197a3cu && targetPc == 0x1a80b0u &&
    (tc4wide::requested.load(std::memory_order_relaxed) || tc4wide::active.load(std::memory_order_relaxed)))
{
    constexpr size_t proj=0xa2d380, clip=0xa2d680, screen=0xa2d980;
    constexpr size_t viewport=0xa2dc80, lens=0xa2e280, view=0xa2e580;
    auto read=[&](size_t a){ float x; std::memcpy(&x,rdram+a,4); return x; };
    auto write=[&](size_t a,float x){ std::memcpy(rdram+a,&x,4); };
    const uint32_t state=readVpn3Word(rdram,0x5acd1cu);
    const bool game=state>=0x100000u && state<=PS2_RAM_SIZE-0x227cu &&
        tc4wide::gameView(readVpn3Word(rdram,state+0x2260u),readVpn3Word(rdram,state+0x2264u),
                          readVpn3Word(rdram,state+0x2268u));
    const bool valid=read(proj+44)==1.f && read(viewport+44)==-1.f &&
        read(proj+20)<-0.01f && read(proj+20)>-5.f;
    const bool wide=game && valid && tc4wide::requested.load(std::memory_order_relaxed);
    if(wide || (valid && tc4wide::active.load(std::memory_order_relaxed)))
    {
        const float h=read(proj+20)*(wide?tc4wide::horizontalScale():1.0f);
        const float focal=-2000.f*h;
        // The game tests meshes with a second, 640 x 448 projection.
        // Derive both axes from the same unscaled focal length so repeated
        // camera updates never accumulate the horizontal correction.
        constexpr size_t visibility=0xa2d080;
        if(read(visibility+44)==1.f && readVpn3Word(rdram,0xa31eb0)==0x00e00280u)
            write(visibility,h*(2000.f/640.f));
        write(proj,h);
        write(viewport,focal);
        write(lens,focal);
        for(int i=0;i<64;i+=16){
            write(clip+i,read(view+i)*h);
            write(screen+i,read(view+i)*focal+read(screen+i+12)*2048.f);
        }
    }
    const auto frame=m_memory.gs().vsyncTick.load(std::memory_order_relaxed);
    tc4wide::cameraFrame.store(frame,std::memory_order_relaxed);
    if(tc4wide::active.load(std::memory_order_relaxed)!=wide){
        tc4wide::setActive(wide);
        vpn3::lightgunAspectWidth().store(wide?tc4wide::presentationRatio():4);
        std::fprintf(stderr,"[TC4 display] frame %llu active=%s\n",(unsigned long long)frame,wide?(tc4wide::presentationRatio()==16?"16:9 Arcade Safe 2":"21:9 Solo"):"4:3");
    }
}
