#pragma once
#include "stats.h"
#include <atomic>

enum { CAUSE_NONE = 0, CAUSE_HEAT = 1, CAUSE_POWER = 2, CAUSE_BATTERY = 3 };

struct Sensors {
    std::mutex mx;
    bool gpuOk = false, gpuTried = false, gpuNv = false;
    float gpuTemp = 0, gpuTempMax = 0, gpuWatts = 0, gpuWattsMax = 0, gpuPowerPct = -1;
    int gpuMhz = 0, gpuMaxMhz = 0, gpuFanRpm = 0, gpuFanPct = -1, gpuCause = CAUSE_NONE;
    bool cpuKnown = false;
    float cpuLimit = 100;
    int cpuCause = CAUSE_NONE;
    Hist hGpuTemp, hCpuLimit;
    int cpuLimitedSec = 0, gpuLimitedSec = 0, samples = 0;
    std::atomic<double> wantGpuUntil{0};
    void start();
    void touchGpu() { wantGpuUntil = nowSec() + 3.0; }
    void readGpuNow();
    void snapshot(Sensors& o);
};
extern Sensors g_sens;

std::wstring causeText(int cause);
std::wstring cpuLimitText(const Sensors& s);
std::wstring tempText(float c);
