        // Keep both cabinets stopped, but let each poll and draw its own devices
        // during the shared input test. No input samples cross the LAN.
        bool flushPeerInput=false;
        int peerState=0;
        const bool chapterLink=std::getenv("TC4_LINK_ID")!=nullptr;
        if((arcadePlay || (hiddenProbe && std::getenv("TC4_TEST_CHAPTER_TAB"))) && chapterLink){
            // P2 advertises availability only once the guest is actually stopped.
            const bool canFollow=waiting && pauseSettings.secondCabinet &&
                                 m_eeScheduler->paused() && chapterStatus.load()>0;
            const int reply=canFollow ? (peerChapter ? 20+peerChapter : 4) : 0;
            peerState=tc4paused(leavePeerTest?3:pauseMenu?(pauseState.inputTest?2:1):reply);
            if(canFollow && peerState>=11 && peerState<=20)peerChapter=peerState-10;
            else if(peerState!=0)peerChapter=0;
            if(peerState>=4 && (!pauseSettings.secondCabinet || peerState<11 || peerState>20)){
                if(!pauseMenu)peerState=0;
            }
            if(peerState!=2)leavePeerTest=false;
            if(!pauseMenu && ((waiting && peerState==0) || (peerState==2 && !wasTesting && !leavePeerTest))){
                tc4bindings::refresh(pauseSettings);
                sharedSnapshot=pauseSettings;
                bindings=pauseSettings.bindings;
            }
            if(peerState && !pauseMenu){
                if(!waiting){
                    waiting=true;
                    m_iopSubsystem->setArcadeControls({},0);
                    triggers={};tc4Shoot={};startUntil={};
                    spu2AudioSetPaused(true);
                    m_eeScheduler->setPaused(true);
                    std::fprintf(stderr,"[Link] paused by peer\n");
                }
                if(peerState!=2 || leavePeerTest){
                    PollInputEvents();
                    if(WindowShouldClose()){requestStop();break;}
                    if(wasTesting){
                        wasTesting=false;
                        kzgsSetArcadeCrosshair(0);
                        kzgsDismissPauseMenu();
                        TC4InputTest message;
                        message.waiting=true;
                        KzgsPauseInput in;
                        in.test=&message;
                        kzgsPresentPauseMenu(pauseSettings,pauseState,in);
                    }
                    WaitTime(peerChapter ? .001 : 1./60.);
                    continue;
                }
            }else if(waiting){
                if(peerChapter && canFollow && peerState==0){
                    chapterRequest.store(peerChapter);
                    // Acknowledge release while still stopped, before the next game tick.
                    tc4paused(0);
                }
                peerChapter=0;
                waiting=false;
                flushPeerInput=true;
                if(wasTesting){
                    wasTesting=false;
                    kzgsSetArcadeCrosshair(0);
                    kzgsDismissPauseMenu();
                }
                spu2AudioSetPaused(false);
                m_eeScheduler->setPaused(false);
                std::fprintf(stderr,"[Link] peer resumed\n");
            }
        }
        const bool testing=(pauseMenu && pauseState.inputTest) || (waiting && peerState==2);
