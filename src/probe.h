#pragma once
#include "stats.h"
#include <atomic>

struct Probe {
    std::mutex mx;
    Hist hNet, hRouter;
    float netMs = -1, routerMs = -1, jitter = 0, loss = 0;
    bool haveRouter = false;
    std::wstring adapter;
    double linkMbps = 0;
    bool wifi = false, wifiDenied = false;
    int signal = -1, rssi = 0, channel = 0, wifiGen = 0, rxMbps = 0, txMbps = 0;
    std::wstring ssid;
    float timerMs = 0, timerFinest = 0, timerCoarsest = 0;
    std::atomic<double> wantUntil{ 0 };
    void start();
    void touch() { wantUntil = nowSec() + 3.0; }
    void snapshot(Probe& o);
};
extern Probe g_probe;
