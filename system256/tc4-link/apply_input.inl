            auto held=[&](int binding){
                return focused && (binding<0?IsMouseButtonDown(-1-binding):IsKeyDown(binding));
            };
            bool tc4Down=held(shootBinding);
            bool pedal=held(reloadBinding) || (focused && bindingPressed(reloadBinding));
            std::array<bool,2> reload{pedal,false};
            std::array<bool,2> start{focused && bindingPressed(startBinding),false};
            uint32_t coins=focused && !freePlay && bindingPressed(coinBinding)?1u:0u;
            vpn3::Point mouseAimOffset{};
#ifdef PS2X_HAVE_KZGS
            std::array<bool,2> drawSight{};
            const auto now=std::chrono::steady_clock::now();
            const double seconds=std::chrono::duration<double>(now-lastAimPoll).count();
            lastAimPoll=now;
            const bool mouseMoved=std::hypot(pointer.x-priorPointer.x,pointer.y-priorPointer.y)>1.;
            priorPointer=pointer;
            kzgsSetLightGunSetup(device.setup);
            if(rawMode || dedicatedPad){
                enabled[0]=drawSight[0]=device.active;
                padOwnsPlayerOne=dedicatedPad;
                if(dedicatedPad){
                    static vpn3::Point cursor{.5,.5};
                    cursor=vpn3::gyro_aim(vpn3::move_pad_aim(cursor,{device.x,device.y},seconds,tc4wide::wideOutput()),device.turnX,device.turnY,device.center,tc4wide::wideOutput());
                    pointers[0]={viewport.x+cursor.x*viewport.width,viewport.y+cursor.y*viewport.height};
                }
                shoot[0]=(device.pressed&1)!=0;
                tc4Down=(device.held&1)!=0;
                pedal=((device.held|device.pressed)&2)!=0;
                start[0]=(device.pressed&8)!=0;
                coins=(!freePlay && (device.pressed&4))?1u:0u;
            }else{
                auto& pad=pads[0];
                const auto stick=pad.stick(assigned);
                if(!autoPad || pad.index<0 || !focused || mouseMoved || shoot[0] || tc4Down || pedal)
                    padOwnsPlayerOne=false;
                else if(std::hypot(stick.x,stick.y)>.20 || padAction(vpn3::PadShoot,false) ||
                        padAction(vpn3::PadReload,false) || padAction(vpn3::PadStart,true))
                    padOwnsPlayerOne=true;
                if(autoPad && focused){
                    if(!freePlay && padAction(vpn3::PadCoin,true))coins=1;
                    start[0]|=padAction(vpn3::PadStart,true);
                }
                if(padOwnsPlayerOne){
                    pad.aim=vpn3::move_pad_aim(pad.aim,stick,seconds,tc4wide::wideOutput());
                    pointers[0]={viewport.x+pad.aim.x*viewport.width,viewport.y+pad.aim.y*viewport.height};
                    drawSight[0]=true;
                    shoot[0]=padAction(vpn3::PadShoot,true);
                    tc4Down=padAction(vpn3::PadShoot,false);
                    pedal=padAction(vpn3::PadReload,false);
                }
            }
