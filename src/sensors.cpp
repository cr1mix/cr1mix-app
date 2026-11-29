#include "sensors.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <thread>
#include <deque>

Sensors g_sens;

typedef UINT KmtHandle;
struct KmtOpenLuid { LUID luid; KmtHandle h; };
struct KmtQuery { KmtHandle h; int type; void* data; UINT size; };
struct KmtAdapterPerf { UINT32 index; ULONGLONG memFreq, memFreqMax, memFreqMaxOC, memBw, pcieBw; ULONG fanRpm, power, temp; UCHAR stateOverride; };
struct KmtNodePerf { UINT32 node, index; ULONGLONG freq, freqMax, freqMaxOC; ULONG volt, voltMax, voltMaxOC; ULONGLONG latency; };
struct KmtAdapterCaps { UINT32 index; ULONGLONG bwMax, pcieMax; ULONG fanMax, tempMax, tempWarn; };
typedef LONG(APIENTRY* KmtOpen_t)(KmtOpenLuid*);
typedef LONG(APIENTRY* KmtQuery_t)(KmtQuery*);
enum { KMT_NODEPERF = 61, KMT_ADAPTERPERF = 62, KMT_ADAPTERCAPS = 63 };

typedef int (*nvmlInit_t)();
typedef int (*nvmlCount_t)(unsigned*);
typedef int (*nvmlHandle_t)(unsigned, void**);
typedef int (*nvmlName_t)(void*, char*, unsigned);
typedef int (*nvmlTemp_t)(void*, int, unsigned*);
typedef int (*nvmlUint_t)(void*, unsigned*);
typedef int (*nvmlClock_t)(void*, int, unsigned*);
typedef int (*nvmlReasons_t)(void*, unsigned long long*);

struct GpuReader {
    std::mutex mx;
    bool init = false, nv = false, kmt = false;
    KmtHandle h = 0; KmtQuery_t query = nullptr;
    float tempMax = 0;
    void* dev = nullptr;
    nvmlTemp_t nvTemp = nullptr; nvmlUint_t nvPower = nullptr, nvLimit = nullptr, nvFan = nullptr; nvmlClock_t nvClock = nullptr, nvMaxClock = nullptr; nvmlReasons_t nvReasons = nullptr;
    nvmlTemp_t nvThreshold = nullptr;

    void setup() {
        init = true;
        LUID luid{}; UINT vendor = 0; std::wstring name; SIZE_T best = 0; bool found = false;
        IDXGIFactory1* f = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) {
            IDXGIAdapter1* a = nullptr;
            for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
                DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
                if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory >= best) { best = d.DedicatedVideoMemory; luid = d.AdapterLuid; vendor = d.VendorId; name = d.Description; found = true; }
                a->Release();
            }
            f->Release();
        }
        if (!found) return;
        if (vendor == 0x10DE) {
            HMODULE m = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (m) {
                auto in = (nvmlInit_t)GetProcAddress(m, "nvmlInit_v2");
                auto cnt = (nvmlCount_t)GetProcAddress(m, "nvmlDeviceGetCount_v2");
                auto get = (nvmlHandle_t)GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2");
                auto nm = (nvmlName_t)GetProcAddress(m, "nvmlDeviceGetName");
                nvTemp = (nvmlTemp_t)GetProcAddress(m, "nvmlDeviceGetTemperature");
                nvThreshold = (nvmlTemp_t)GetProcAddress(m, "nvmlDeviceGetTemperatureThreshold");
                nvPower = (nvmlUint_t)GetProcAddress(m, "nvmlDeviceGetPowerUsage");
                nvLimit = (nvmlUint_t)GetProcAddress(m, "nvmlDeviceGetEnforcedPowerLimit");
                nvFan = (nvmlUint_t)GetProcAddress(m, "nvmlDeviceGetFanSpeed");
                nvClock = (nvmlClock_t)GetProcAddress(m, "nvmlDeviceGetClockInfo");
                nvMaxClock = (nvmlClock_t)GetProcAddress(m, "nvmlDeviceGetMaxClockInfo");
                nvReasons = (nvmlReasons_t)GetProcAddress(m, "nvmlDeviceGetCurrentClocksEventReasons");
                if (!nvReasons) nvReasons = (nvmlReasons_t)GetProcAddress(m, "nvmlDeviceGetCurrentClocksThrottleReasons");
                unsigned n = 0;
                if (in && cnt && get && nvTemp && in() == 0 && cnt(&n) == 0) {
                    for (unsigned i = 0; i < n && !dev; i++) {
                        void* d = nullptr; char buf[96] = {};
                        if (get(i, &d) != 0) continue;
                        if (nm && nm(d, buf, sizeof(buf)) == 0 && !name.empty() && u8to16(buf) != name && i + 1 < n) continue;
                        dev = d;
                    }
                    nv = dev != nullptr;
                    unsigned t = 0;
                    if (nv && nvThreshold && nvThreshold(dev, 3, &t) == 0 && t > 0) tempMax = (float)t;
                }
            }
        }
        HMODULE g = GetModuleHandleW(L"gdi32.dll"); if (!g) g = LoadLibraryExW(L"gdi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto open = g ? (KmtOpen_t)GetProcAddress(g, "D3DKMTOpenAdapterFromLuid") : nullptr;
        query = g ? (KmtQuery_t)GetProcAddress(g, "D3DKMTQueryAdapterInfo") : nullptr;
        if (open && query) {
            KmtOpenLuid o{ luid, 0 };
            if (open(&o) == 0) {
                h = o.h; kmt = true;
                KmtAdapterCaps c{}; KmtQuery q{ h, KMT_ADAPTERCAPS, &c, sizeof(c) };
                if (query(&q) == 0 && c.tempMax > 0) tempMax = c.tempMax / 10.f;
            }
        }
    }

    bool read(Sensors& o) {
        std::lock_guard<std::mutex> lk(mx);
        if (!init) setup();
        float temp = 0, watts = 0, wmax = 0, pct = -1; int mhz = 0, maxMhz = 0, rpm = 0, fanPct = -1, cause = CAUSE_NONE;
        if (nv) {
            unsigned v = 0;
            if (nvTemp(dev, 0, &v) == 0) temp = (float)v;
            if (nvPower && nvPower(dev, &v) == 0) watts = v / 1000.f;
            if (nvLimit && nvLimit(dev, &v) == 0) wmax = v / 1000.f;
            if (nvFan && nvFan(dev, &v) == 0) fanPct = (int)v;
            if (nvClock && nvClock(dev, 0, &v) == 0) mhz = (int)v;
            if (nvMaxClock && nvMaxClock(dev, 0, &v) == 0) maxMhz = (int)v;
            unsigned long long r = 0;
            if (nvReasons && nvReasons(dev, &r) == 0 && !(r & 1)) {
                if (r & (0x20 | 0x40)) cause = CAUSE_HEAT;
                else if (r & (0x4 | 0x80)) cause = CAUSE_POWER;
                else if (r & 0x8) cause = CAUSE_HEAT;
            }
        }
        if (kmt) {
            KmtAdapterPerf p{}; KmtQuery q{ h, KMT_ADAPTERPERF, &p, sizeof(p) };
            if (query(&q) == 0) {
                if (temp <= 0 && p.temp > 0) temp = p.temp / 10.f;
                if (p.fanRpm > 0) rpm = (int)p.fanRpm;
                if (p.power > 0) pct = p.power / 10.f;
            }
            if (!mhz) {
                for (UINT n = 0; n < 8; n++) {
                    KmtNodePerf np{}; np.node = n; KmtQuery q2{ h, KMT_NODEPERF, &np, sizeof(np) };
                    if (query(&q2) != 0) break;
                    if ((int)(np.freq / 1000000) > mhz) { mhz = (int)(np.freq / 1000000); maxMhz = std::max(maxMhz, (int)(np.freqMax / 1000000)); }
                }
            }
        }
        if (cause == CAUSE_NONE && !nv && tempMax > 0 && temp >= tempMax - 3) cause = CAUSE_HEAT;
        std::lock_guard<std::mutex> lk2(o.mx);
        o.gpuTried = true; o.gpuNv = nv;
        o.gpuOk = temp > 0;
        o.gpuTemp = temp; o.gpuTempMax = tempMax; o.gpuWatts = watts; o.gpuWattsMax = wmax; o.gpuPowerPct = pct;
        o.gpuMhz = mhz; o.gpuMaxMhz = maxMhz; o.gpuFanRpm = rpm; o.gpuFanPct = fanPct; o.gpuCause = cause;
        return temp > 0;
    }
};
static GpuReader s_gpu;

static float counterMin(PDH_HCOUNTER c, std::vector<char>& buf, float def) {
    if (!c) return def;
    DWORD bs = 0, cnt = 0;
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &bs, &cnt, nullptr) != PDH_MORE_DATA) return def;
    buf.resize(bs); auto* it = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &bs, &cnt, it) != ERROR_SUCCESS) return def;
    float m = def; for (DWORD i = 0; i < cnt; i++) m = std::min(m, (float)it[i].FmtValue.doubleValue);
    return m;
}
static long counterOr(PDH_HCOUNTER c, std::vector<char>& buf) {
    if (!c) return 0;
    DWORD bs = 0, cnt = 0;
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_LONG, &bs, &cnt, nullptr) != PDH_MORE_DATA) return 0;
    buf.resize(bs); auto* it = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_LONG, &bs, &cnt, it) != ERROR_SUCCESS) return 0;
    long m = 0; for (DWORD i = 0; i < cnt; i++) m |= it[i].FmtValue.longValue;
    return m;
}

static void worker() {
    PDH_HQUERY q = nullptr; PdhOpenQueryW(nullptr, 0, &q);
    PDH_HCOUNTER cLimit = nullptr, cPassive = nullptr, cReasons = nullptr;
    PdhAddEnglishCounterW(q, L"\\Processor Information(_Total)\\% Performance Limit", 0, &cLimit);
    PdhAddEnglishCounterW(q, L"\\Thermal Zone Information(*)\\% Passive Limit", 0, &cPassive);
    PdhAddEnglishCounterW(q, L"\\Thermal Zone Information(*)\\Throttle Reasons", 0, &cReasons);
    PdhCollectQueryData(q);
    std::vector<char> buf;
    std::deque<int> cpuWin, gpuWin;
    for (;;) {
        Sleep(1000);
        PdhCollectQueryData(q);
        PDH_FMT_COUNTERVALUE fv{};
        bool known = cLimit && PdhGetFormattedCounterValue(cLimit, PDH_FMT_DOUBLE, nullptr, &fv) == ERROR_SUCCESS;
        float limit = known ? (float)std::min(100.0, fv.doubleValue) : 100.f;
        float passive = counterMin(cPassive, buf, 100.f);
        long reasons = counterOr(cReasons, buf);
        SYSTEM_POWER_STATUS ps{}; bool battery = GetSystemPowerStatus(&ps) && ps.ACLineStatus == 0;
        int cause = CAUSE_NONE;
        if (passive < 99.5f || (reasons & 1)) { cause = CAUSE_HEAT; limit = std::min(limit, passive); }
        else if (limit < 97.f) cause = battery ? CAUSE_BATTERY : CAUSE_POWER;
        bool wantGpu = nowSec() < g_sens.wantGpuUntil;
        if (wantGpu) s_gpu.read(g_sens);
        std::lock_guard<std::mutex> lk(g_sens.mx);
        g_sens.cpuKnown = known; g_sens.cpuLimit = limit; g_sens.cpuCause = cause;
        g_sens.hCpuLimit.push(limit);
        cpuWin.push_back(cause != CAUSE_NONE); if (cpuWin.size() > 90) cpuWin.pop_front();
        if (wantGpu && g_sens.gpuOk) { g_sens.hGpuTemp.push(g_sens.gpuTemp); gpuWin.push_back(g_sens.gpuCause != CAUSE_NONE); if (gpuWin.size() > 90) gpuWin.pop_front(); }
        int a = 0; for (int x : cpuWin) a += x; g_sens.cpuLimitedSec = a;
        int b = 0; for (int x : gpuWin) b += x; g_sens.gpuLimitedSec = b;
        g_sens.samples = (int)cpuWin.size();
    }
}

void Sensors::start() { std::thread(worker).detach(); }

void Sensors::readGpuNow() { touchGpu(); s_gpu.read(*this); }

void Sensors::snapshot(Sensors& o) {
    std::lock_guard<std::mutex> lk(mx);
    o.gpuOk = gpuOk; o.gpuTried = gpuTried; o.gpuNv = gpuNv; o.gpuTemp = gpuTemp; o.gpuTempMax = gpuTempMax; o.gpuWatts = gpuWatts; o.gpuWattsMax = gpuWattsMax;
    o.gpuPowerPct = gpuPowerPct; o.gpuMhz = gpuMhz; o.gpuMaxMhz = gpuMaxMhz; o.gpuFanRpm = gpuFanRpm; o.gpuFanPct = gpuFanPct; o.gpuCause = gpuCause;
    o.cpuKnown = cpuKnown; o.cpuLimit = cpuLimit; o.cpuCause = cpuCause; o.hGpuTemp = hGpuTemp; o.hCpuLimit = hCpuLimit;
    o.cpuLimitedSec = cpuLimitedSec; o.gpuLimitedSec = gpuLimitedSec; o.samples = samples;
}

std::wstring causeText(int cause) {
    switch (cause) { case CAUSE_HEAT: return L"heat"; case CAUSE_POWER: return L"power limit"; case CAUSE_BATTERY: return L"on battery"; default: return L""; }
}

std::wstring cpuLimitText(const Sensors& s) {
    if (!s.cpuKnown) return L"—";
    if (s.cpuCause == CAUSE_NONE) return L"Full speed";
    wchar_t b[32]; swprintf(b, 32, L"%.0f", s.cpuLimit);
    return L"Held to " + std::wstring(b) + L"% · " + causeText(s.cpuCause);
}

std::wstring tempText(float c) {
    wchar_t b[32]; swprintf(b, 32, L"%.0f°C", c); return b;
}
