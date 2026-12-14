#pragma once
struct TC4Input {
    double x=0, y=0;
    unsigned held=0, pressed=0, physical=0, rawPressed=0;
    int setup=0;
    bool active=false, pointer=false, connected=false;
};
#ifndef TC4_INPUT_IMPL
extern "C" __declspec(dllimport) void tc4poll(void*,int,int,const int*,const unsigned*,TC4Input*);
extern "C" __declspec(dllimport) void tc4testpoll(void*,int,int,int,const int*,const unsigned*,TC4Input*);
#endif
