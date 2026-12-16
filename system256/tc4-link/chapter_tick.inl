        if (rdram) {
            const auto current=tc4chapter(const_cast<unsigned char*>(rdram),unsigned(frame),chapterRequest.exchange(0));
            chapterStatus.store(current);
            // Only touch the solo player on the EE thread, at a verified play
            // barrier. Loading, cutscenes, Continue and both Link peers own their state.
            static const bool soloSession=std::getenv("TC4_LINK_ID")==nullptr;
            static unsigned reserve=0;
            if(!validCampaign || !soloSession){
                tc4Practice.store(false);
                tc4PracticeAmmo.store(false);
            } else if(tc4PracticeAmmo.load() && current>0 &&
                      readVpn3Word(rdram,campaignState+0x21f0)==0x282470) {
                const auto changed=tc4::refillPracticeAmmo(const_cast<unsigned char*>(rdram)+campaignState);
                static const bool traceAmmo=std::getenv("TC4_TEST_AMMO")!=nullptr;
                if(traceAmmo && changed)std::fprintf(stderr,"[TC4 practice] ammo mask=%x frame=%llu\n",changed,(unsigned long long)frame);
            }
            if(!tc4Practice.load())reserve=0;
            else if(current>0 && readVpn3Word(rdram,campaignState+0x21f0)==0x282470) {
                unsigned lives=readVpn3Word(rdram,campaignState+0x44);
                if(lives>=1 && lives<=5) {
                    if(!reserve)std::fprintf(stderr,"[TC4 practice] active chapter=%d frame=%llu\n",current,(unsigned long long)frame);
                    if(lives>reserve)reserve=lives;
                    if(reserve<3)reserve=3;
                    if(lives<reserve) {
                        std::memcpy(const_cast<unsigned char*>(rdram)+campaignState+0x44,&reserve,sizeof(reserve));
                        std::fprintf(stderr,"[TC4 practice] refill %u -> %u frame=%llu\n",lives,reserve,(unsigned long long)frame);
                    }
                }
            }
        }
