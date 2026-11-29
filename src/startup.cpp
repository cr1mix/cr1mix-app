#include "startup.h"
#include "sys.h"
#include <shlobj.h>
#include <map>

static std::wstring exeFromCommand(const std::wstring& cmd) {
    std::wstring c = expandEnv(cmd);
    size_t i = 0; while (i < c.size() && iswspace(c[i])) i++;
    if (i < c.size() && c[i] == L'"') { size_t e = c.find(L'"', i + 1); return c.substr(i + 1, e == std::wstring::npos ? std::wstring::npos : e - i - 1); }
    std::wstring lc = lower(c);
    size_t p = lc.find(L".exe", i);
    if (p != std::wstring::npos) return c.substr(i, p + 4 - i);
    size_t sp = c.find(L' ', i);
    return c.substr(i, sp == std::wstring::npos ? std::wstring::npos : sp - i);
}

static std::wstring lnkTarget(const std::wstring& path) {
    std::wstring out;
    IShellLinkW* sl = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) {
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
            if (SUCCEEDED(pf->Load(path.c_str(), STGM_READ))) { wchar_t buf[MAX_PATH] = {}; if (SUCCEEDED(sl->GetPath(buf, MAX_PATH, nullptr, SLGP_RAWPATH))) out = expandEnv(buf); }
            pf->Release();
        }
        sl->Release();
    }
    return out.empty() ? path : out;
}

static void versionInfo(const std::wstring& exe, std::wstring& desc, std::wstring& company) {
    static std::map<std::wstring, std::pair<std::wstring, std::wstring>> cache;
    auto it = cache.find(exe);
    if (it != cache.end()) { desc = it->second.first; company = it->second.second; return; }
    DWORD h = 0, sz = GetFileVersionInfoSizeW(exe.c_str(), &h);
    if (sz) {
        std::vector<BYTE> buf(sz);
        if (GetFileVersionInfoW(exe.c_str(), 0, sz, buf.data())) {
            struct LC { WORD lang, cp; }* tr = nullptr; UINT n = 0;
            if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &n) && n >= sizeof(LC)) {
                wchar_t key[96]; wchar_t* v = nullptr; UINT len = 0;
                swprintf(key, 96, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr[0].lang, tr[0].cp);
                if (VerQueryValueW(buf.data(), key, (void**)&v, &len) && len > 1) desc = v;
                swprintf(key, 96, L"\\StringFileInfo\\%04x%04x\\CompanyName", tr[0].lang, tr[0].cp);
                if (VerQueryValueW(buf.data(), key, (void**)&v, &len) && len > 1) company = v;
            }
        }
    }
    while (!desc.empty() && iswspace(desc.back())) desc.pop_back();
    while (!company.empty() && iswspace(company.back())) company.pop_back();
    cache[exe] = { desc, company };
}

static bool approvedOn(const RegPath& k, const std::wstring& name) {
    RegVal v = regRead(k, name);
    return !v.exists || v.data.empty() || !((u8)v.data[0] & 1);
}

std::vector<StartupApp> startupApps() {
    std::vector<StartupApp> out;
    auto add = [&](const std::wstring& name, const std::wstring& target, const wchar_t* appr, bool all) {
        StartupApp a; a.valueName = name; a.approveKey = appr; a.allUsers = all;
        a.command = target;
        std::wstring exe = exeFromCommand(target), desc, comp;
        if (fileExists(exe)) versionInfo(exe, desc, comp);
        a.name = desc.size() >= 3 && desc.size() <= 40 ? desc : name;
        if (a.name.size() > 4 && !_wcsicmp(a.name.c_str() + a.name.size() - 4, L".lnk")) a.name.resize(a.name.size() - 4);
        a.publisher = comp;
        a.enabled = approvedOn(regParse(appr), name);
        out.push_back(a);
    };
    struct K { const wchar_t* run; const wchar_t* appr; bool all; };
    const K keys[] = {
        { L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run", false },
        { L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run", true },
        { L"HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run", L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run32", true },
    };
    for (auto& k : keys) {
        RegPath rp = regParse(k.run);
        for (auto& n : regValueNames(rp)) { if (n.empty()) continue; add(n, regString(rp, n), k.appr, k.all); }
    }
    struct F { const wchar_t* dir; const wchar_t* appr; bool all; };
    const F folders[] = {
        { L"%APPDATA%\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder", false },
        { L"%ProgramData%\\Microsoft\\Windows\\Start Menu\\Programs\\Startup", L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder", true },
    };
    for (auto& f : folders) {
        for (auto& p : globPaths(std::wstring(f.dir) + L"\\*")) {
            std::wstring n = p.substr(p.find_last_of(L'\\') + 1);
            if (!_wcsicmp(n.c_str(), L"desktop.ini")) continue;
            std::wstring t = n.size() > 4 && !_wcsicmp(n.c_str() + n.size() - 4, L".lnk") ? lnkTarget(p) : p;
            add(n, t, f.appr, f.all);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const StartupApp& a, const StartupApp& b) { return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0; });
    return out;
}

bool startupSet(const StartupApp& a, bool on) {
    std::string d(12, '\0');
    d[0] = on ? 2 : 3;
    if (!on) { FILETIME ft; GetSystemTimeAsFileTime(&ft); memcpy(&d[4], &ft, 8); }
    RegPath k = regParse(a.approveKey);
    regCreateKey(k, false);
    return regWriteRaw(k, a.valueName, REG_BINARY, d, false);
}
