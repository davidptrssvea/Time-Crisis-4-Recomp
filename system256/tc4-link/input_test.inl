            if(testing){
                if(WindowShouldClose()){requestStop();break;}
                if(!m_eeScheduler->paused()){WaitTime(.002);continue;}
                if(IsWindowResized() && !hiddenProbe)ps2x::hardware_gs::resize(GetScreenWidth(),GetScreenHeight());
                using Clock=std::chrono::steady_clock;
                const auto now=Clock::now();
                const bool focused=IsWindowFocused();
                const bool opening=!wasTesting;
                if(opening)testAim={};
                const auto desktop=GetMousePosition();
                const auto mouse=testAim.update({desktop.x,desktop.y},GetScreenWidth(),GetScreenHeight(),
                    pauseSettings.sensitivity[pauseSettings.secondCabinet],
                    focused && (layout==1 || (!layout && !rawMode && !dedicatedPad)));
                if(opening){
                    wasTesting=true;
                    testFrames=0;
                    syncBorder(layout);
                    for(auto& seat:monitors){
                        seat={};
                        seat.pauseSince=now;
                    }
                    if(layout)peerSight.load(pauseSettings);
                    previousMouse={mouse.x,mouse.y};
                    testPad=false;
                    lastTestPoll=now;
                    kzgsDismissPauseMenu();
                    if(!cursorHidden){HideCursor();cursorHidden=true;}
                    std::fprintf(stderr,"[TC4 input test] enter P%d tick=%llu layout=%d\n",pauseSettings.secondCabinet?2:1,(unsigned long long)frame,layout);
                }
                ++testFrames;
                const double dt=std::chrono::duration<double>(now-lastTestPoll).count();
                lastTestPoll=now;
                auto& d=monitors[0].diagnostic;
                d.wide=pauseSettings.arcadeSafe!=0;
                const double sw=std::max(1,GetScreenWidth()),sh=std::max(1,GetScreenHeight());
                const double rw=std::max(1,GetRenderWidth()),rh=std::max(1,GetRenderHeight());
                // A paused title screen may still be 4:3 while the chosen game mode is wide.
                const int oldAspect=vpn3::lightgunAspectWidth().exchange(d.wide?16:4);
                const auto border=vpn3::lightgunFrame(int(rw),int(rh),vpn3::lightgunBorderStrength());
                vpn3::lightgunAspectWidth().store(oldAspect);
                const double aspect=d.wide?16./9.:4./3.;
                const double h=std::min(sh,sw/aspect),w=h*aspect;
                vpn3::Viewport view{(sw-w)*.5,(sh-h)*.5,w,h};
                if(border.white)view={border.x*sw/rw,border.y*sh/rh,border.width*sw/rw,border.height*sh/rh};
                d.x=float(view.x/sw);d.y=float(view.y/sh);d.w=float(view.width/sw);d.h=float(view.height/sh);
                auto sample=[&](int index, const TC4Input& device, char mode, int rawMode,
                                bool autoPad, bool dedicatedPad, const auto& keys) {
                    auto& seat=monitors[index];
                    auto& d=seat.diagnostic;
                    const auto& pad=pads[0];
                    const auto stick=pad.stick(assigned);
                    const bool padReady=autoPad && focused && pad.index>=0;
                    d.showKeys=mode=='k';
                    d.showMouse=!dedicatedPad;
                    d.showPad=dedicatedPad || autoPad;
                    d.mouse=rawMode?device.physical|device.rawPressed:0;
                    d.pad=dedicatedPad?device.physical:0;
                    if(padReady)for(int b=1;b<vpn3::padButtonCount;++b)
                        if(pad.down(b))d.pad|=1u<<b;
                    if(focused && !rawMode && !dedicatedPad)
                        for(int i=0;i<5;++i)if(IsMouseButtonDown(i)||IsMouseButtonPressed(i))d.mouse|=1u<<i;
                    d.arrows=(device.physical>>18)&15u;
                    if(focused && index==0)for(int k=GetKeyPressed();k;k=GetKeyPressed())d.lastKey=k;
                    // Logical controls use the edited bindings even before Resume.
                    unsigned held=0,edges=0;
                    if(dedicatedPad || rawMode){
                        held=device.held&159u;
                        edges=device.pressed&159u;
                    }
                    if(padReady)for(int i=0;i<vpn3::PadActionCount;++i){
                        const unsigned bit=1u<<(i==vpn3::PadNextWeapon?7:i);
                        if(padAction(i,false))held|=bit;
                        if(padAction(i,true))edges|=bit;
                    }
                    for(int i=0;i<vpn3::ControlCount;++i){
                        if(!keys[i] || ((i<4 || i==vpn3::NextWeapon) && (rawMode || dedicatedPad)))continue;
                        if(layout==2 && i>=4 && keys[i]<0)continue;
                        const int key=keys[i];
                        const unsigned bit=1u<<(i<4?i:i+1);
                        if(rawMode && key<0){
                            const unsigned button=1u<<(-1-key);
                            if(device.physical&button)held|=bit;
                            if(device.rawPressed&button)edges|=bit;
                        }else if(focused){
                            if(key<0?IsMouseButtonDown(-1-key):IsKeyDown(key))held|=bit;
                            if(vpn3::bindingPressed(key))edges|=bit;
                        }
                    }
                    if(!padReady || std::hypot(mouse.x-previousMouse.x,mouse.y-previousMouse.y)>1. ||
                       (d.mouse && !rawMode))testPad=false;
                    else if(std::hypot(stick.x,stick.y)>.19 || d.pad)testPad=true;

                    d.active=(rawMode || dedicatedPad)?device.active:focused;
                    d.source=rawMode==3?"Sinden  /  White frame":rawMode==1?"Raw Input  /  Light gun":rawMode?"Raw Input  /  Mouse":
                        mode=='k'?(device.connected?"Keyboard + XInput":"Keyboard"):
                        dedicatedPad?(device.motion?"Gamepad + gyro":"Gamepad"):testPad?"Gamepad":"Mouse + keyboard";
                    d.setup=device.setup!=0;
                    d.status=device.setup<0?"Raw Input unavailable":
                        device.setup==1?"Pair P1 with left click":device.setup==2?"Pair P2 with left click":
                        !d.active?(rawMode?"Waiting for device":dedicatedPad?"Check controller or focus":"Focus this window"):"Live";
                    vpn3::Point p{mouse.x,mouse.y},offset{};
                    if(dedicatedPad || testPad){
                        seat.point=vpn3::gyro_aim(vpn3::move_pad_aim(seat.point,dedicatedPad?vpn3::Point{device.x,device.y}:stick,dt,d.wide),device.turnX,device.turnY,device.center,d.wide);
                        p={view.x+seat.point.x*view.width,view.y+seat.point.y*view.height};
                    }else{
                        if(rawMode==3)p={view.x+device.x*view.width,view.y+device.y*view.height};
                        else if(rawMode)p={device.x*sw,device.y*sh};
                        offset=index?vpn3::Point{double(peerSight.dx),double(peerSight.dy)}:
                            vpn3::Point{double(pauseSettings.mouseAimOffsetX),double(pauseSettings.mouseAimOffsetY)};
                    }
                    const auto& crt=vpn3::crtProfiles[vpn3::arcadeCrtSetting().load(std::memory_order_relaxed)];
                    const auto aim=tc4wide::sample(p,view,{crt.warpX/1000.,crt.warpY/1000.},offset,d.wide);
                    d.aimX=float(aim.normalized.x);d.aimY=float(aim.normalized.y);
                    d.onScreen=d.active && aim.on_screen;
                    if(d.active && p.x>=0 && p.x<sw && p.y>=0 && p.y<sh)
                        kzgsSetArcadeCrosshair(index,index?peerSight.style:pauseSettings.sight,float(p.x/sw),float(p.y/sh),
                                              index?peerSight.size:pauseSettings.sightSize[0],index?peerSight.thickness:pauseSettings.sightThickness[0]);
                    else kzgsSetArcadeCrosshair(index);
                    edges|=held&~seat.previousHeld;
                    seat.previousHeld=held;
                    d.held=held;
                    d.seen|=edges;
                    d.pulse=0;
                    for(int i=0;i<8;++i){
                        if(edges&(1u<<i)){
                            ++d.count[i];
                            seat.pulseUntil[i]=now+std::chrono::milliseconds(170);
                        }
                        if(now<seat.pulseUntil[i])d.pulse|=1u<<i;
                    }
                    if(edges&1u){
                        d.shotX=d.onScreen?d.aimX:-1;
                        d.shotY=d.onScreen?d.aimY:-1;
                    }
                    if(!(held&16u))seat.pauseSince=now;
                    d.exitProgress=std::min(1.f,std::chrono::duration<float>(now-seat.pauseSince).count()/1.2f);
                };
                if(!layout) {
                    sample(0,device,mode,rawMode,autoPad,dedicatedPad,pauseSettings.bindings);
                } else {
                    for(int i=0;i<2;++i){
                        const auto& buttons=i?pauseSettings.p2Buttons:pauseSettings.p1Buttons;
                        unsigned padMasks[vpn3::PadActionCount]{};
                        for(int j=0;j<vpn3::PadActionCount;++j)
                            padMasks[j]=vpn3::padActionMask(buttons,static_cast<vpn3::PadAction>(j));
                        const auto& keys=pauseSettings.keysFor(i!=0,layout==1 && i==1);
                        TC4Input sampleInput{};
                        tc4testpoll(GetWindowHandle(),layout,i,int(opening),keys.data(),padMasks,pauseSettings.sensitivity[i],&sampleInput);
                        const char type=layout==1?(i?'k':'m'):(i?'2':'1');
                        const int raw=layout>=3?layout-2:0;
                        sample(i,sampleInput,type,raw,false,!raw && type!='m',keys);
                    }
                }
                previousMouse={mouse.x,mouse.y};
                const bool qaDual=pauseTestTick && layout && std::getenv("TC4_TEST_DUAL");
                const auto& second=monitors[1].diagnostic;
                if((focused && IsKeyPressed(KEY_ESCAPE)) || d.exitProgress>=1 || (layout && second.exitProgress>=1) || peerState==3 || (qaDual && testFrames==45)){
                    std::fprintf(stderr,"[TC4 input test] leave tick=%llu seen=%x shots=%u\n",(unsigned long long)frame,d.seen,d.count[0]);
                    if(waiting)leavePeerTest=true;
                    else{
                        // The solo controller wasn't polled during the paired test.
                        // Let a held Pause return to the menu without resuming play.
                        releaseTestPause=layout!=0;
                        pauseState.inputTest=false;
                        wasTesting=false;
                        kzgsSetArcadeCrosshair(0);
                        kzgsSetArcadeCrosshair(1);
                        if(qaDual)pauseTestStep=1;
                        kzgsDismissPauseMenu();
                        syncBorder();
                        if(cursorHidden){ShowCursor();cursorHidden=false;}
                        SetMouseCursor(MOUSE_CURSOR_ARROW);
                    }
                    WaitTime(1./60.);
                    continue;
                }
                KzgsPauseInput live;
                live.test=&d;
                if(layout)live.secondTest=&second;
                // Only the hidden integration fixture requests a GPU readback.
                if((qaDual || (std::getenv("TC4_LINK_WINDOW_TEST") && std::getenv("TC4_TEST_INPUT_CAPTURE"))) && testFrames==32){
                    KzgsPauseCapture capture;
                    kzgsPresentPauseMenu(pauseSettings,pauseState,live,&capture);
                    if(!capture.pixels.empty()){
                        Image image{capture.pixels.data(),capture.width,capture.height,1,PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
                        ExportImage(image,"input-test.png");
                    }
                    std::fprintf(stderr,"[TC4 input test] snapshot seen=%x pos=%.3f %.3f inside=%d\n",
                                 d.seen,d.aimX,d.aimY,d.onScreen);
                    if(layout)std::fprintf(stderr,"[TC4 input test] P2 snapshot seen=%x pos=%.3f %.3f inside=%d shots=%u/%u\n",
                                 second.seen,second.aimX,second.aimY,second.onScreen,d.count[0],second.count[0]);
                }else kzgsPresentPauseMenu(pauseSettings,pauseState,live);
                WaitTime(1./60.);
                continue;
            }
