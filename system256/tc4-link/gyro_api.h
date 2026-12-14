#pragma once
// Shared by the game process, pause overlay and transport. One profile per seat.
struct TC4Gyro {
    int enabled=0, sensitivity=100, hold=0, center=17;
    int status=0, progress=0;
    bool sensor=false, calibrated=false, saveFailed=false;
    char name[80]{};
};
enum { GyroRead, GyroConfigure, GyroCalibrate, GyroStop };
enum { GyroIdle, GyroWaiting, GyroSampling, GyroMoving, GyroReady, GyroLost, GyroUnavailable };
#ifndef TC4_INPUT_IMPL
extern "C" __declspec(dllimport) void tc4gyro(int seat, int action, TC4Gyro* state);
#endif
