#include "update.h"
#include "sys.h"
#include "json.h"
#include <thread>
#include <wincrypt.h>

Updater g_upd;
bool avBlocked(DWORD err);

static const wchar_t* kHosts[] = { L"https://cr1mix.pages.dev" };
static const wchar_t* kReleaseDl = L"https://github.com/cr1mix/cr1mix-app/releases/download/";
static std::wstring s_url, s_sha;

static std::wstring updatesDir() { return expandEnv(L"%LOCALAPPDATA%\\cr1mix\\updates"); }

static std::wstring sha256Bytes(const std::string& data) {
    if (data.empty()) return L"";
    HCRYPTPROV prov = 0; HCRYPTHASH h = 0; std::wstring out;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &h)) {
            if (CryptHashData(h, (const BYTE*)data.data(), (DWORD)data.size(), 0)) {
                BYTE dig[32]; DWORD n = 32;
                if (CryptGetHashParam(h, HP_HASHVAL, dig, &n, 0)) { wchar_t b[3]; for (DWORD i = 0; i < n; i++) { swprintf(b, 3, L"%02x", dig[i]); out += b; } }
            }
            CryptDestroyHash(h);
        }
        CryptReleaseContext(prov, 0);
    }
    return out;
}

static std::wstring productVersion(const std::wstring& file) {
    DWORD hnd = 0, n = GetFileVersionInfoSizeW(file.c_str(), &hnd); if (!n) return L"";
    std::vector<BYTE> buf(n); if (!GetFileVersionInfoW(file.c_str(), 0, n, buf.data())) return L"";
    struct LC { WORD lang, cp; }* lc = nullptr; UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&lc, &len) || len < sizeof(LC)) return L"";
    wchar_t q[96]; swprintf(q, 96, L"\\StringFileInfo\\%04x%04x\\ProductVersion", lc->lang, lc->cp);
    wchar_t* v = nullptr; if (!VerQueryValueW(buf.data(), q, (void**)&v, &len) || !v) return L"";
    return v;
}

void Updater::cleanup() {
    for (auto dir : { L"%LOCALAPPDATA%\\cr1mix\\updates", L"%LOCALAPPDATA%\\cr1mix\\downloads" }) {
        std::wstring d = expandEnv(dir);
        if (!dirExists(d)) continue;
        for (auto& f : globPaths(d + L"\\*")) { if (dirExists(f)) { for (auto& g2 : globPaths(f + L"\\*")) DeleteFileW(g2.c_str()); RemoveDirectoryW(f.c_str()); } else DeleteFileW(f.c_str()); }
        RemoveDirectoryW(d.c_str());
    }
    std::wstring old = selfPath() + L".old";
    if (fileExists(old)) DeleteFileW(old.c_str());
}

void Updater::check() {
    if (state == Checking || state == Downloading || state == Handover) return;
    state = Checking;
    std::thread([this] {
        std::vector<std::wstring> hosts;
        wchar_t devHost[512];
        if (GetEnvironmentVariableW(L"CR1MIX_UPDATE_HOST", devHost, 512)) {
            std::wstring h = devHost;
            if (h.rfind(L"http://127.0.0.1:", 0) == 0 || h.rfind(L"http://localhost:", 0) == 0) hosts.push_back(h);
        }
        for (auto h : kHosts) hosts.push_back(h);
        for (auto& host : hosts) {
            std::string body;
            if (!httpGetText(host + L"/version.json", body)) continue;
            JV v = jparse(body);
            int build = (int)v["build"].num(0);
            std::wstring url = u8to16(v["url"].str()), sha = u8to16(v["sha256"].str());
            for (auto& ch : sha) ch = towlower(ch);
            if (build <= 0 || url.empty()) continue;
            bool own = false;
            for (auto& h : hosts) if (url.rfind(h + L"/", 0) == 0) own = true;
            if (url.rfind(kReleaseDl, 0) == 0) own = true;
            if (!own || url.find_first_of(L" \"<>\\") != std::wstring::npos) continue;
            if (url.size() < 5 || _wcsicmp(url.c_str() + url.size() - 4, L".exe")) continue;
            if (sha.size() != 64 || sha.find_first_not_of(L"0123456789abcdef") != std::wstring::npos) continue;
            {
                std::lock_guard<std::mutex> lk(mx);
                latest = u8to16(v["version"].str()); notes = u8to16(v["notes"].str());
                s_url = url; s_sha = sha;
            }
            state = build > CR1MIX_BUILD ? Available : UpToDate;
            return;
        }
        state = Offline;
    }).detach();
}

void Updater::install() {
    if (state != Available && state != Failed) return;
    state = Downloading;
    std::thread([this] {
        auto fail = [this](const std::wstring& why) { std::lock_guard<std::mutex> lk(mx); err = why; state = Failed; };
        std::wstring url, sha, ver; { std::lock_guard<std::mutex> lk(mx); url = s_url; sha = s_sha; ver = latest; }
        if (url.empty() || sha.size() != 64) return fail(L"No update information, check again later");

        std::wstring dir = updatesDir() + L"\\" + std::to_wstring(GetTickCount64()); ensureDir(dir);
        std::wstring file = dir + L"\\cr1mix app.exe";
        DeleteFileW(file.c_str());
        std::string data;
        if (!httpGetText(url, data, 64u << 20) || data.empty()) return fail(L"The download failed. Check your connection and try again");
        if (sha256Bytes(data) != sha) return fail(L"The download did not match the website, nothing was installed");
        const std::wstring blocked = L"Windows Security removed the update before it could run. This is a false alarm. Download the new version from github.com/cr1mix/cr1mix-app instead";
        HANDLE w = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (w == INVALID_HANDLE_VALUE) return fail(avBlocked(GetLastError()) ? blocked : L"The update could not be saved, nothing was changed");
        DWORD wr = 0; bool wrote = WriteFile(w, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size();
        CloseHandle(w);
        if (!wrote) { DeleteFileW(file.c_str()); return fail(L"The update could not be saved, nothing was changed"); }
        Sleep(400);
        HANDLE lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (lock == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); DeleteFileW(file.c_str()); return fail(avBlocked(e) || e == ERROR_FILE_NOT_FOUND ? blocked : L"The update could not be opened, nothing was changed"); }
        std::string back(data.size(), 0); DWORD rd = 0;
        bool same = ReadFile(lock, &back[0], (DWORD)back.size(), &rd, nullptr) && rd == back.size() && back == data;
        auto drop = [&](const std::wstring& why) { CloseHandle(lock); DeleteFileW(file.c_str()); fail(why); };
        if (!same) return drop(L"The saved update did not match the download, nothing was installed");
        if (data.size() < 2048 || data[0] != 'M' || data[1] != 'Z') return drop(L"The download is not a Windows program, nothing was installed");
        CloseHandle(lock);

        std::wstring args = L"--install --relaunch";
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS; sei.lpVerb = L"open"; sei.lpFile = file.c_str(); sei.lpParameters = args.c_str();
        sei.lpDirectory = dir.c_str(); sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei)) { DWORD e = GetLastError(); DeleteFileW(file.c_str()); return fail(avBlocked(e) ? blocked : L"The new version could not be started, nothing was changed"); }
        if (sei.hProcess) {
            DWORD r = WaitForSingleObject(sei.hProcess, 1500);
            DWORD code = 0;
            if (r == WAIT_OBJECT_0 && GetExitCodeProcess(sei.hProcess, &code) && code != 0) { CloseHandle(sei.hProcess); return fail(code == 4 ? blocked : L"The update could not be installed, nothing was changed"); }
            CloseHandle(sei.hProcess);
        }
        state = Handover;
        if (HWND w = FindWindowW(L"cr1mixWnd", nullptr)) PostMessageW(w, WM_CLOSE, 0, 0);
    }).detach();
}
