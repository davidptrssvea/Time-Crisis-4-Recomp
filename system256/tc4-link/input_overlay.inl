    void DrawInputTest(PauseFrame& frame)
    {
        const auto& d=*frame.input.test;
        const auto& settings=frame.settings;
        const auto size=ImGui::GetIO().DisplaySize;
        if(size.x<1 || size.y<1)return;
        auto* draw=ImGui::GetBackgroundDrawList();
        const auto border=vpn3::lightgunFrame(int(size.x),int(size.y),vpn3::lightgunBorderStrength());
        const float left=d.x*size.x,top=d.y*size.y,width=d.w*size.x,height=d.h*size.y;
        const float s=std::min(width/740.f,height/550.f);
        if(s<=0)return;
        const ImU32 white=IM_COL32(241,248,255,255), dim=IM_COL32(164,188,213,255),
            teal=IM_COL32(77,240,186,255), gold=IM_COL32(255,200,92,255),
            accent=settings.secondCabinet?IM_COL32(255,112,131,255):IM_COL32(85,203,255,255),
            panel=IM_COL32(19,31,49,255),edge=IM_COL32(57,78,101,255);
        auto at=[&](float x,float y){return ImVec2(left+x*s,top+y*s);};
        const float W=width/s,H=height/s;
        auto label=[&](float x,float y,float pt,ImU32 col,const char* text,float anchor=0.f,float maxWidth=0.f){
            ImFont* font=s_pause_font?s_pause_font:ImGui::GetFont();
            const auto ext=font->CalcTextSizeA(pt*s,1e6f,0,text);
            const float scale=maxWidth>0 && ext.x>maxWidth*s?maxWidth*s/ext.x:1.f;
            draw->AddText(font,pt*s*scale,at(x-anchor*ext.x*scale/s,y+pt*(1-scale)*.5f),col,text);
        };
        draw->AddRectFilled({0,0},size,IM_COL32(4,8,15,255));
        if(border.white)
            draw->AddRectFilled({left-border.white,top-border.white},
                {left+width+border.white,top+height+border.white},IM_COL32(255,255,255,255));
        draw->AddRectFilled(at(0,0),at(W,H),IM_COL32(10,19,32,255));
        if(d.waiting){
            label(W*.5f,H*.5f-17,28,white,"Paused by the other player",.5f);
            return;
        }
        draw->PushClipRect(at(0,0),at(W,H),true);
        // Keep the grid aligned to the full input viewport, including behind the cards.
        for(int i=1;i<20;++i){
            const auto c=i==10?IM_COL32(59,90,116,255):IM_COL32(25,43,61,255);
            draw->AddLine(at(W*i/20,0),at(W*i/20,H),c,std::max(1.f,s*.65f));
            draw->AddLine(at(0,H*i/20),at(W,H*i/20),c,std::max(1.f,s*.65f));
        }
        for(float u:{.12f,.5f,.88f})for(float v:{.22f,.5f,.68f}){
            const auto p=at(W*u,H*v);
            const auto c=u==.5f && v==.5f?white:IM_COL32(104,143,171,255);
            draw->AddCircle(p,14*s,c,40,1.4f*s);
            draw->AddCircleFilled(p,2.4f*s,c);
            for(float sign:{-1.f,1.f}){
                draw->AddLine({p.x+sign*9*s,p.y},{p.x+sign*21*s,p.y},c,1.2f*s);
                draw->AddLine({p.x,p.y+sign*9*s},{p.x,p.y+sign*21*s},c,1.2f*s);
            }
        }
        if(frame.input.secondTest){
            const auto& p2=*frame.input.secondTest;
            const float half=W*.5f, bottom=H-136;
            const ImU32 colors[]={IM_COL32(85,203,255,255),IM_COL32(255,112,131,255)};
            draw->AddRectFilled(at(12,12),at(W-12,80),panel,8*s);
            label(half,24,20,white,"INPUT TEST",.5f);
            label(half,50,15,dim,"Esc   Back",.5f);
            const float progress=std::max(d.exitProgress,p2.exitProgress);
            if(progress>0)draw->AddRectFilled(at(half-52,69),at(half-52+104*progress,72),teal);
            const char* names[]={"Shoot","Pedal","Coin","Start","Pause","Fullscr.","Capture"};
            for(int i=0;i<2;++i){
                const auto& p=i?p2:d;
                const auto color=colors[i];
                const float a=i?half+4:12, b=i?W-12:half-4;
                const float x=i?half+76:22;
                char buf[128];
                draw->AddRectFilled(at(x,23),at(x+42,68),color,6*s);
                label(x+21,34,21,panel,i?"P2":"P1",.5f);
                const float room=half-157;
                label(x+52,21,19,white,p.source,0,room);
                if(p.onScreen)std::snprintf(buf,sizeof(buf),"X %.1f%%     Y %.1f%%",100*p.aimX,100*p.aimY);
                label(x+52,48,16,p.onScreen?teal:gold,p.onScreen?buf:p.active?"OFF SCREEN":p.setup?"Not paired":p.status,0,room);
                draw->AddRectFilled(at(a,bottom),at(b,H-12),panel,8*s);
                draw->AddRectFilled(at(a+10,bottom+10),at(a+14,bottom+27),color,2*s);
                label(a+22,bottom+10,16,color,i?"PLAYER 2":"PLAYER 1");
                label(b-11,bottom+10,15,dim,p.showPad?"Hold Pause  1.2 s to exit":p.showMouse?"Mouse buttons":"",1);
                const float cell=(b-a-16)/7;
                for(int j=0;j<7;++j){
                    const bool held=p.held&(1u<<j),pulse=p.pulse&(1u<<j),seen=p.seen&(1u<<j);
                    const float x0=a+8+cell*j,mid=x0+cell*.5f;
                    draw->AddRectFilled(at(x0+2,bottom+34),at(x0+cell-2,bottom+81),
                        held?teal:pulse?color:IM_COL32(33,50,71,255),4*s);
                    label(mid,bottom+38,15,held||pulse?panel:white,names[j],.5f,cell-7);
                    std::snprintf(buf,sizeof(buf),"%s %u",held?"ON":seen?"OK":"--",p.count[j]);
                    label(mid,bottom+60,14,held||pulse?panel:seen?teal:dim,buf,.5f,cell-7);
                }
                constexpr const char* buttons[]={"U","R","D","L","Y","B","A","X","LB","LT","RB","RT","V","S","L3","R3"};
                constexpr const char* mice[]={"Left","Right","Mid","4","5"};
                constexpr const char* keys[]={"L","U","D","R"};
                const int count=(p.showMouse?5:p.showKeys?4:0)+(p.showPad?16:0);
                const float step=(b-a-16)/std::max(count,1);
                int slot=0;
                auto row=[&](const char*const* text,int n,unsigned mask){
                    for(int j=0;j<n;++j,++slot){
                        const float x0=a+8+step*slot;
                        const bool on=mask&(1u<<j);
                        draw->AddRectFilled(at(x0+1,bottom+89),at(x0+step-1,bottom+114),
                            on?color:edge,3*s);
                        label(x0+step*.5f,bottom+94,14,on?panel:white,text[j],.5f,step-4);
                    }
                };
                if(p.showMouse)row(mice,5,p.mouse);
                if(p.showKeys)row(keys,4,p.arrows);
                if(p.showPad)row(buttons,16,((p.pad>>1)&8191u)|((p.pad>>2)&0xe000u));
                if(p.shotX>=0){
                    auto hit=at(W*p.shotX,H*p.shotY);
                    draw->AddCircle(hit,19*s,panel,48,5*s);
                    draw->AddCircle(hit,19*s,color,48,2.4f*s);
                }
            }
            if(d.setup || p2.setup){
                draw->AddRectFilled(at(half-147,92),at(half+147,129),panel,6*s);
                label(half,100,20,gold,d.setup?d.status:p2.status,.5f);
            }
            label(half,bottom-24,15,dim,"Green dot   Aim       Colored ring   Last shot",.5f);
            draw->PopClipRect();
            DrawArcadeCrosshairs();
            auto* fg=ImGui::GetForegroundDrawList();
            for(int i=0;i<2;++i){
                const auto& p=i?p2:d;
                if(!p.onScreen)continue;
                const auto pos=at(W*p.aimX,H*p.aimY);
                fg->AddCircleFilled(pos,4.6f*s,panel);
                fg->AddCircleFilled(pos,3.1f*s,teal);
                const float badgeX=std::clamp(W*p.aimX+(i?27.f:-27.f),17.f,W-17.f);
                const float badgeY=std::clamp(H*p.aimY-21,12.f,H-12.f);
                fg->AddRectFilled(at(badgeX-14,badgeY-10),at(badgeX+14,badgeY+10),panel,4*s);
                fg->AddText(s_pause_font?s_pause_font:ImGui::GetFont(),14*s,at(badgeX-8,badgeY-7),colors[i],i?"P2":"P1");
            }
            return;
        }
        draw->AddRectFilled(at(12,12),at(W-12,79),panel,8*s);
        draw->AddRectFilled(at(23,23),at(70,68),accent,5*s);
        label(46,34,22,panel,settings.secondCabinet?"P2":"P1",.5f);
        label(84,20,23,white,"INPUT TEST");
        label(84,48,16,dim,d.source);
        label(W*.5f,22,18,d.onScreen && !d.setup?teal:gold,
            d.setup?d.status:d.onScreen?"ON SCREEN":d.active?"OFF SCREEN":d.status,.5f,W*.34f);
        char buf[128];
        if(d.onScreen)std::snprintf(buf,sizeof(buf),"X  %5.1f%%     Y  %5.1f%%",100*d.aimX,100*d.aimY);
        else std::snprintf(buf,sizeof(buf),"X  --      Y  --");
        label(W*.5f,48,16,white,buf,.5f);
        label(W-26,21,17,white,"Esc   Back to pause",1);
        label(W-26,48,15,dim,d.showPad?"or hold pad Pause  1.2 s":"Test only",1);
        if(d.exitProgress>0)draw->AddRectFilled(at(W-195,70),at(W-195+d.exitProgress*169,73),teal);
        const float bottom=H-140;
        draw->AddRectFilled(at(12,bottom),at(W-12,H-12),panel,8*s);
        constexpr const char* names[]={"Shoot","Pedal","Coin","Start","Pause","Fullscreen","Screenshot"};
        const float cell=(W-40)/7;
        for(int i=0;i<7;++i){
            bool held=d.held&(1u<<i), pulse=d.pulse&(1u<<i), seen=d.seen&(1u<<i);
            const float x=20+i*cell,mid=x+cell*.5f;
            draw->AddRectFilled(at(x+3,bottom+9),at(x+cell-3,bottom+64),
                held?teal:pulse?accent:IM_COL32(33,50,71,255),5*s);
            label(mid,bottom+15,16,held||pulse?panel:white,names[i],.5f,cell-12);
            std::snprintf(buf,sizeof(buf),"%s  %u",held?"DOWN":seen?"OK":"--",d.count[i]);
            label(mid,bottom+39,15,held||pulse?panel:seen?teal:dim,buf,.5f);
        }
        auto strip=[&](float a,float b,const char* title,const char* const* names,int n,unsigned mask){
            label(a,bottom+77,14,dim,title);
            const float step=(b-a-58)/n;
            for(int i=0;i<n;++i){
                const bool on=mask&(1u<<i);
                const float x=a+58+step*i;
                draw->AddRectFilled(at(x+2,bottom+71),at(x+step-2,bottom+98),on?accent:edge,4*s);
                label(x+step*.5f,bottom+77,14,on?panel:white,names[i],.5f,step-7);
            }
        };
        constexpr const char* buttons[]={"U","R","D","L","Y","B","A","X","LB","LT","RB","RT","View","Start","L3","R3"};
        constexpr const char* mice[]={"L","R","M","4","5"};
        constexpr const char* keys[]={"L","U","D","R"};
        const bool extra=d.showMouse||d.showKeys;
        const float split=d.showPad?W*.285f:W*.45f;
        if(extra)strip(24,split,d.showMouse?"Mouse":"Arrows",d.showMouse?mice:keys,d.showMouse?5:4,d.showMouse?d.mouse:d.arrows);
        if(d.showPad)strip(extra?split+8:24,W-22,"Pad",buttons,16,((d.pad>>1)&8191u)|((d.pad>>2)&0xe000u));
        else if(d.lastKey)label(W-25,bottom+76,16,white,("Key    "+BindingName(d.lastKey)).c_str(),1);
        label(24,H-34,14,dim,d.wide?"16:9   Arcade Safe 2":"4:3   Original");
        label(W*.5f,H-34,14,dim,"Green dot   Aim       Gold ring   Last shot",.5f);
        label(W-24,H-34,14,teal,"Game paused",1);
        if(d.shotX>=0){
            auto hit=at(W*d.shotX,H*d.shotY);
            draw->AddCircle(hit,19*s,IM_COL32(10,19,32,255),48,5*s);
            draw->AddCircle(hit,19*s,gold,48,2.4f*s);
        }
        draw->PopClipRect();
        DrawArcadeCrosshairs();
        if(d.onScreen){
            auto* fg=ImGui::GetForegroundDrawList();
            fg->AddCircleFilled(at(W*d.aimX,H*d.aimY),4.6f*s,panel);
            fg->AddCircleFilled(at(W*d.aimX,H*d.aimY),3.1f*s,teal);
        }
    }
