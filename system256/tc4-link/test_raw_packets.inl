// Feed synthetic absolute reports at the WM_INPUT decoding boundary. Only
// cabinet 1 owns the receiver. Both cabinets must use the shared state.
if(!link.role){
    static unsigned prev[2]={}, last=~0u;
    unsigned f=current;
    if(f!=last){
        for(int i=0;i<2;++i){
            RAWMOUSE packet{};
            packet.usFlags=MOUSE_MOVE_ABSOLUTE;
            packet.lLastX=LONG(65535*(i?.33:.69));
            packet.lLastY=LONG(65535*.48);
            // 1P uses X1, right, middle, X2. 2P uses right, X2, X1, middle.
            unsigned b=last==~0u ? 1 :
                (coin(f)?(i?8:4):0) | (start(f)?(i?4:16):0) |
                (tap(f)?(i?2:8):0) | (f>3300 && f%120<90?(i?16:2):0);
            for(unsigned j=0;j<5;++j)
                if((prev[i]^b)&(1u<<j))
                    packet.usButtonFlags|=((b&(1u<<j))?1u:2u)<<(j*2);
            prev[i]=b;
            receiver.receive(reinterpret_cast<HANDLE>(uintptr_t(i+1)),packet);
        }
        last=f;
    }
}
