#include "probe.h"
#include "sys.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <wlanapi.h>
#include <thread>
#include <deque>

Probe g_probe;

typedef LONG(NTAPI* NtQueryTimerResolution_t)(PULONG, PULONG, PULONG);
typedef DWORD(WINAPI* WlanOpenHandle_t)(DWORD, PVOID, PDWORD, PHANDLE);
typedef DWORD(WINAPI* WlanCloseHandle_t)(HANDLE, PVOID);
typedef DWORD(WINAPI* WlanEnumInterfaces_t)(HANDLE, PVOID, PWLAN_INTERFACE_INFO_LIST*);
typedef DWORD(WINAPI* WlanQueryInterface_t)(HANDLE, const GUID*, WLAN_INTF_OPCODE, PVOID, PDWORD, PVOID*, PWLAN_OPCODE_VALUE_TYPE);
typedef VOID(WINAPI* WlanFreeMemory_t)(PVOID);

struct Wlan {
    HMODULE dll = nullptr; HANDLE h = nullptr;
    WlanOpenHandle_t open = nullptr; WlanCloseHandle_t close = nullptr; WlanEnumInterfaces_t enumIf = nullptr; WlanQueryInterface_t query = nullptr; WlanFreeMemory_t freeMem = nullptr;
    bool init() {
        if (h) return true;
        if (!dll) dll = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return false;
        open = (WlanOpenHandle_t)GetProcAddress(dll, "WlanOpenHandle"); close = (WlanCloseHandle_t)GetProcAddress(dll, "WlanCloseHandle");
        enumIf = (WlanEnumInterfaces_t)GetProcAddress(dll, "WlanEnumInterfaces"); query = (WlanQueryInterface_t)GetProcAddress(dll, "WlanQueryInterface");
        freeMem = (WlanFreeMemory_t)GetProcAddress(dll, "WlanFreeMemory");
        if (!open || !close || !enumIf || !query || !freeMem) return false;
        DWORD ver = 0;
        return open(2, nullptr, &ver, &h) == ERROR_SUCCESS;
    }
};

static bool locationAllowed() {
    if (regDword(regParse(L"HKLM\\SOFTWARE\\Policies\\Microsoft\\Windows\\LocationAndSensors"), L"DisableLocation", 0) == 1) return false;
    const wchar_t* base = L"\\Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\location";
    if (!_wcsicmp(regString(regParse(std::wstring(L"HKLM") + base), L"Value").c_str(), L"Deny")) return false;
    if (!_wcsicmp(regString(regParse(std::wstring(L"HKCU") + base), L"Value").c_str(), L"Deny")) return false;
    if (!_wcsicmp(regString(regParse(std::wstring(L"HKCU") + base + L"\\NonPackaged"), L"Value").c_str(), L"Deny")) return false;
    return true;
}

static int wifiGeneration(DOT11_PHY_TYPE t) {
    switch ((int)t) { case 7: return 4; case 8: return 5; case 10: return 6; case 11: return 7; default: return 0; }
}

static double pingMs(HANDLE icmp, IPAddr addr, bool* ok) {
    char reply[sizeof(ICMP_ECHO_REPLY) + 64];
    char data[32] = "cr1mix app latency check";
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    DWORD n = IcmpSendEcho(icmp, addr, data, sizeof(data), nullptr, reply, sizeof(reply), 1000);
    QueryPerformanceCounter(&b);
    auto* r = (PICMP_ECHO_REPLY)reply;
    *ok = n > 0 && r->Status == IP_SUCCESS;
    if (!*ok) return 0;
    double qpc = (double)(b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart;
    return std::max(0.05, std::min(qpc, (double)r->RoundTripTime + 1.0));
}

static void worker() {
    auto ntq = (NtQueryTimerResolution_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryTimerResolution");
    HANDLE icmp = IcmpCreateFile();
    IPAddr target = 0x01010101;
    std::deque<int> lost; std::deque<double> last;
    std::string ssid8;
    Wlan wl;
    double nextWifi = 0;
    for (;;) {
        if (nowSec() > g_probe.wantUntil) { Sleep(250); continue; }
        double t0 = nowSec();
        ULONG coarse = 0, fine = 0, cur = 0;
        if (ntq && ntq(&coarse, &fine, &cur) >= 0) {
            std::lock_guard<std::mutex> lk(g_probe.mx);
            g_probe.timerMs = cur / 10000.f; g_probe.timerFinest = fine / 10000.f; g_probe.timerCoarsest = coarse / 10000.f;
        }
        MIB_IPFORWARDROW route{}; IPAddr gw = 0; DWORD ifIndex = 0;
        if (GetBestRoute(target, 0, &route) == NO_ERROR) { gw = route.dwForwardNextHop; ifIndex = route.dwForwardIfIndex; }
        bool okNet = false, okGw = false;
        double net = icmp != INVALID_HANDLE_VALUE ? pingMs(icmp, target, &okNet) : 0;
        double rt = (icmp != INVALID_HANDLE_VALUE && gw && gw != target) ? pingMs(icmp, gw, &okGw) : 0;
        lost.push_back(okNet ? 0 : 1); if (lost.size() > 30) lost.pop_front();
        if (okNet) { last.push_back(net); if (last.size() > 30) last.pop_front(); }
        double jit = 0; for (size_t i = 1; i < last.size(); i++) jit += fabs(last[i] - last[i - 1]); if (last.size() > 1) jit /= (last.size() - 1);
        int lc = 0; for (int x : lost) lc += x;

        std::wstring name; double mbps = 0; bool isWifi = false;
        ULONG sz = 0; GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, nullptr, &sz);
        std::vector<BYTE> buf(sz ? sz : 1);
        if (sz && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &sz) == NO_ERROR)
            for (auto* a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next)
                if (a->IfIndex == ifIndex) { name = a->FriendlyName ? a->FriendlyName : L""; mbps = a->TransmitLinkSpeed / 1e6; isWifi = a->IfType == IF_TYPE_IEEE80211; }

        bool wifi = false, denied = false; int sig = -1, rssi = 0, ch = 0, gen = 0, rx = 0, tx = 0; ssid8.clear();
        if (isWifi && nowSec() >= nextWifi && !locationAllowed()) { nextWifi = nowSec() + 2; denied = true; }
        else if (isWifi && nowSec() >= nextWifi && wl.init()) {
            nextWifi = nowSec() + 2;
            PWLAN_INTERFACE_INFO_LIST list = nullptr;
            if (wl.enumIf(wl.h, nullptr, &list) == ERROR_SUCCESS && list) {
                for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
                    auto& itf = list->InterfaceInfo[i];
                    if (itf.isState != wlan_interface_state_connected) continue;
                    wifi = true;
                    DWORD dsz = 0; PVOID data = nullptr; WLAN_OPCODE_VALUE_TYPE vt;
                    DWORD r = wl.query(wl.h, &itf.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &dsz, &data, &vt);
                    if (r == ERROR_SUCCESS && data) {
                        auto* c = (PWLAN_CONNECTION_ATTRIBUTES)data;
                        sig = (int)c->wlanAssociationAttributes.wlanSignalQuality;
                        rx = (int)(c->wlanAssociationAttributes.ulRxRate / 1000); tx = (int)(c->wlanAssociationAttributes.ulTxRate / 1000);
                        gen = wifiGeneration(c->wlanAssociationAttributes.dot11PhyType);
                        auto& s = c->wlanAssociationAttributes.dot11Ssid;
                        ssid8.assign((const char*)s.ucSSID, std::min<ULONG>(s.uSSIDLength, 32));
                        wl.freeMem(data);
                    } else if (r == ERROR_ACCESS_DENIED) denied = true;
                    data = nullptr;
                    if (wl.query(wl.h, &itf.InterfaceGuid, wlan_intf_opcode_rssi, nullptr, &dsz, &data, &vt) == ERROR_SUCCESS && data) { rssi = *(LONG*)data; wl.freeMem(data); }
                    data = nullptr;
                    if (wl.query(wl.h, &itf.InterfaceGuid, wlan_intf_opcode_channel_number, nullptr, &dsz, &data, &vt) == ERROR_SUCCESS && data) { ch = (int)*(ULONG*)data; wl.freeMem(data); }
                    break;
                }
                wl.freeMem(list);
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_probe.mx);
            g_probe.netMs = okNet ? (float)net : -1; g_probe.routerMs = okGw ? (float)rt : -1; g_probe.haveRouter = gw && gw != target;
            g_probe.hNet.push(okNet ? (float)net : 0); g_probe.hRouter.push(okGw ? (float)rt : 0);
            g_probe.jitter = (float)jit; g_probe.loss = lost.empty() ? 0 : 100.f * lc / lost.size();
            g_probe.adapter = name; g_probe.linkMbps = mbps;
            if (!isWifi) { g_probe.wifi = false; g_probe.wifiDenied = false; }
            else if (nextWifi - nowSec() > 1.9) {
                g_probe.wifi = wifi; g_probe.wifiDenied = denied; g_probe.signal = sig; g_probe.rssi = rssi; g_probe.channel = ch;
                g_probe.wifiGen = gen; g_probe.rxMbps = rx; g_probe.txMbps = tx; g_probe.ssid = u8to16(ssid8);
            }
        }
        double left = 1.0 - (nowSec() - t0);
        if (left > 0) Sleep((DWORD)(left * 1000));
    }
}

void Probe::start() { std::thread(worker).detach(); }

void Probe::snapshot(Probe& o) {
    std::lock_guard<std::mutex> lk(mx);
    o.hNet = hNet; o.hRouter = hRouter; o.netMs = netMs; o.routerMs = routerMs; o.jitter = jitter; o.loss = loss; o.haveRouter = haveRouter;
    o.adapter = adapter; o.linkMbps = linkMbps; o.wifi = wifi; o.wifiDenied = wifiDenied; o.signal = signal; o.rssi = rssi; o.channel = channel;
    o.wifiGen = wifiGen; o.rxMbps = rxMbps; o.txMbps = txMbps; o.ssid = ssid;
    o.timerMs = timerMs; o.timerFinest = timerFinest; o.timerCoarsest = timerCoarsest;
}
