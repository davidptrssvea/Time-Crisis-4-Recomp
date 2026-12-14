// Virtual pad fixture only: open the real menu with Y, choose Input Test with A,
// sample the edited bindings, then let P2 request a return with a long Pause.
if (current>=950) {
    static unsigned samples=0, menu=0, after=0;
    static bool opened=false;
    const auto side=id;
    auto& pad=state->Gamepad;
    pad={};
    if(monitor){
        ++samples;
        pad.sThumbLX=samples<17?(side?17000:-20000):0;
        pad.sThumbLY=samples<17?(side?-18000:13000):0;
        if(samples==2)pad.wButtons=side?XINPUT_GAMEPAD_LEFT_SHOULDER:XINPUT_GAMEPAD_RIGHT_SHOULDER;
        if(samples==4)pad.wButtons=side?XINPUT_GAMEPAD_RIGHT_THUMB:XINPUT_GAMEPAD_LEFT_THUMB;
        if(samples==6)pad.wButtons=XINPUT_GAMEPAD_Y;
        if(samples>=10 && samples<=35)pad.wButtons|=side?XINPUT_GAMEPAD_X:XINPUT_GAMEPAD_LEFT_SHOULDER;
        if(samples==12 || samples==23 || samples==30)pad.wButtons|=side?XINPUT_GAMEPAD_RIGHT_SHOULDER:XINPUT_GAMEPAD_X;
        if(side && samples>=40 && samples<=148)pad.wButtons=XINPUT_GAMEPAD_Y;
    }else if(!side && samples && ++after==18){
        pad.wButtons=XINPUT_GAMEPAD_Y;
    }else if(!side && !samples){
        if(!opened){pad.wButtons=XINPUT_GAMEPAD_Y;opened=true;}
        else if(++menu>=5 && menu<8)pad.wButtons=XINPUT_GAMEPAD_DPAD_UP;
        else if(menu>=16 && menu<20)pad.wButtons=XINPUT_GAMEPAD_A;
    }
    return ERROR_SUCCESS;
}
