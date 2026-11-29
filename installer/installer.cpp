#include "../src/ui.h"
#include "../src/json.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <shellscalingapi.h>
#include <thread>
#include <atomic>
#include <mutex>



std::string loadResource(const wchar_t* name) {
    HRSRC h = FindResourceW(nullptr, name, MAKEINTRESOURCEW(10));
    if (!h) return {};
    HGLOBAL gl = LoadResource(nullptr, h);
    DWORD n = SizeofResource(nullptr, h);
    const char* p = (const char*)LockResource(gl);
    return p ? std::string(p, p + n) : std::string();
}
int g_lang = 0;
const std::wstring& tr(const std::wstring& s) { return s; }
double nowSec() { static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / f.QuadPart; }

static const wchar_t* kSite = L"https://cr1mix.pages.dev";
static const wchar_t* kReleaseDl = L"https://github.com/cr1mix/cr1mix-app/releases/download/";

enum St { CHECKING, READY, DOWNLOADING, INSTALLING, DONE, FAILED };
static std::atomic<int> s_state{ CHECKING };
static std::atomic<long long> s_got{ 0 }, s_total{ 0 };
static std::mutex s_mx;
static std::wstring s_version, s_url, s_sha, s_err;
static HWND s_hwnd = nullptr;
static Theme s_th;
static bool s_dark = true;
static double s_lastInput = 0;

static std::wstring env(const wchar_t* s) { wchar_t b[1024]; DWORD n = ExpandEnvironmentStringsW(s, b, 1024); return n && n < 1024 ? std::wstring(b) : std::wstring(s); }
static std::wstring programExe() { return env(L"%ProgramFiles%\\cr1mix app\\cr1mix app.exe"); }
static bool installed() { return GetFileAttributesW(programExe().c_str()) != INVALID_FILE_ATTRIBUTES; }

static bool httpGet(const std::wstring& url, std::string& out, size_t maxBytes, bool progress) {
    out.clear();
    URL_COMPONENTS uc{ sizeof(uc) }; wchar_t host[256], path[2048], extra[1024];
    uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    std::wstring obj = std::wstring(path) + extra;
    HINTERNET s = WinHttpOpen(L"cr1mix-app-installer/1.0 (Windows)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!s) return false;
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", obj.c_str(), nullptr, nullptr, nullptr, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (r && WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, sl = sizeof(status);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sl, nullptr);
        if (status == 200) {
            if (progress) {
                wchar_t len[32]; DWORD ll = sizeof(len);
                if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &ll, nullptr)) s_total = _wtoi64(len);
            }
            char buf[16384]; DWORD n = 0; ok = true;
            for (;;) {
                if (!WinHttpReadData(r, buf, sizeof(buf), &n)) { ok = false; break; }
                if (!n) break;
                if (out.size() + n > maxBytes) { ok = false; break; }
                out.append(buf, n);
                if (progress) s_got = (long long)out.size();
            }
        }
    }
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); WinHttpCloseHandle(s);
    return ok;
}

static std::wstring sha256(const std::string& data) {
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

static void fail(const std::wstring& why) { { std::lock_guard<std::mutex> lk(s_mx); s_err = why; } s_state = FAILED; }

static void check() {
    s_state = CHECKING;
    std::thread([] {
        std::wstring host = kSite;
        wchar_t dev[512];
        if (GetEnvironmentVariableW(L"CR1MIX_UPDATE_HOST", dev, 512)) { std::wstring h = dev; if (h.rfind(L"http://127.0.0.1:", 0) == 0 || h.rfind(L"http://localhost:", 0) == 0) host = h; }
        std::string body;
        if (!httpGet(host + L"/version.json", body, 65536, false)) return fail(L"Could not reach cr1mix.pages.dev. Check your internet connection and try again.");
        bool ok = false; JV v = jparse(body, &ok);
        std::wstring url = u8to16(v["url"].str()), sha = u8to16(v["sha256"].str()), ver = u8to16(v["version"].str());
        for (auto& ch : sha) ch = towlower(ch);
        bool trusted = url.rfind(kReleaseDl, 0) == 0 || url.rfind(host + L"/", 0) == 0;
        bool exe = url.size() > 4 && !_wcsicmp(url.c_str() + url.size() - 4, L".exe");
        if (!ok || !trusted || !exe || url.find_first_of(L" \"<>\\") != std::wstring::npos) return fail(L"No installer is published yet. Get cr1mix app from github.com/cr1mix/cr1mix-app/releases.");
        if (sha.size() != 64 || sha.find_first_not_of(L"0123456789abcdef") != std::wstring::npos) return fail(L"The release information is incomplete. Try again later.");
        { std::lock_guard<std::mutex> lk(s_mx); s_url = url; s_sha = sha; s_version = ver; }
        s_state = READY;
    }).detach();
}

static void install() {
    s_state = DOWNLOADING; s_got = 0; s_total = 0;
    std::thread([] {
        std::wstring url, sha; { std::lock_guard<std::mutex> lk(s_mx); url = s_url; sha = s_sha; }
        std::string data;
        if (!httpGet(url, data, 64u << 20, true) || data.empty()) return fail(L"The download failed. Check your internet connection and try again.");
        if (sha256(data) != sha) return fail(L"The download does not match the official release, so it was not installed.");
        if (data.size() < 2048 || data[0] != 'M' || data[1] != 'Z') return fail(L"The download is not a Windows program, so it was not installed.");
        std::wstring dir = env(L"%TEMP%\\cr1mix-installer");
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring file = dir + L"\\cr1mix app.exe";
        HANDLE w = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (w == INVALID_HANDLE_VALUE) return fail(GetLastError() == ERROR_VIRUS_INFECTED ? L"Your antivirus removed cr1mix app before it could be installed." : L"cr1mix app could not be saved to your temp folder.");
        DWORD wr = 0; bool wrote = WriteFile(w, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size();
        CloseHandle(w);
        if (!wrote) return fail(L"cr1mix app could not be saved to your temp folder.");
        HANDLE lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (lock == INVALID_HANDLE_VALUE) return fail(L"Your antivirus removed the download before it could be installed.");
        std::string back(data.size(), 0); DWORD rd = 0;
        if (!ReadFile(lock, &back[0], (DWORD)back.size(), &rd, nullptr) || rd != back.size() || back != data) { CloseHandle(lock); return fail(L"The saved file changed after it was checked, so it was not installed."); }
        s_state = INSTALLING;
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC; sei.lpVerb = L"runas"; sei.lpFile = file.c_str(); sei.lpParameters = L"--install --desktop";
        sei.lpDirectory = dir.c_str(); sei.hwnd = s_hwnd; sei.nShow = SW_HIDE;
        BOOL started = ShellExecuteExW(&sei);
        DWORD se = started ? 0 : GetLastError();
        CloseHandle(lock);
        if (!started) return fail(se == ERROR_CANCELLED ? L"Installation was cancelled. Nothing was changed." : se == ERROR_VIRUS_INFECTED || se == ERROR_VIRUS_DELETED ? L"Your antivirus blocked cr1mix app before it could be installed." : L"cr1mix app could not be started to install itself.");
        DWORD code = 1;
        if (sei.hProcess) { WaitForSingleObject(sei.hProcess, INFINITE); GetExitCodeProcess(sei.hProcess, &code); CloseHandle(sei.hProcess); }
        DeleteFileW(file.c_str()); RemoveDirectoryW(dir.c_str());
        if (code == 0) { s_state = DONE; return; }
        if (code == 4) return fail(L"Your antivirus blocked cr1mix app while it was being copied to Program Files.");
        if (code == 2 || code == 3) return fail(L"cr1mix app could not be copied to " + env(L"%ProgramFiles%\\cr1mix app") + L". Close cr1mix app and try again.");
        fail(L"The installation stopped with error " + std::to_wstring(code) + L".");
    }).detach();
}

static bool s_restorePref = true;
static void saveRestorePref() {
    if (!s_restorePref) return;
    std::wstring dir = env(L"%LOCALAPPDATA%\\cr1mix"), file = dir + L"\\settings.ini";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::string cur;
    HANDLE r = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (r != INVALID_HANDLE_VALUE) { DWORD sz = GetFileSize(r, nullptr); if (sz && sz < 65536) { cur.resize(sz); DWORD n = 0; ReadFile(r, &cur[0], sz, &n, nullptr); cur.resize(n); } CloseHandle(r); }
    std::string out; bool set = false; size_t p = 0;
    while (p < cur.size()) {
        size_t e = cur.find('\n', p); if (e == std::string::npos) e = cur.size();
        std::string l = cur.substr(p, e - p); p = e + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty()) continue;
        if (l.rfind("restore=", 0) == 0) { l = "restore=1"; set = true; }
        out += l + "\n";
    }
    if (!set) out += "restore=1\n";
    HANDLE w = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (w != INVALID_HANDLE_VALUE) { DWORD n = 0; WriteFile(w, out.data(), (DWORD)out.size(), &n, nullptr); CloseHandle(w); }
}

static float avNotice(float x, float y, float w) {
    const Theme& T = s_th;
    const std::wstring body = L"Antivirus apps often flag cr1mix app, even though it is completely open source and every line of code is public on GitHub. "
        L"So your antivirus does not remove the app while it is applying tweaks, add the " + env(L"%ProgramFiles%\\cr1mix app") + L" folder to its exclusions, "
        L"or pause it while you apply tweaks and turn it back on right after.";
    float bodyH = g.measure(body, 12.5f, TW_REG, w - 40, true).height;
    float h = 58 + bodyH + 14 + 44 * 2 + 12;
    Rect c{ x, y, w, h };
    g.fill(c, T.card, 22);
    g.circle(c.x + 34, c.y + 32, 18, T.tertiaryC);
    g.icon("shield", c.x + 34, c.y + 32, 20, T.onTertiaryC, true);
    g.text(L"Before you apply tweaks", c.x + 62, c.y + 21, 15, T.text, TW_BOLD, w - 80);
    g.text(body, c.x + 20, c.y + 58, 12.5f, T.textDim, TW_REG, w - 40, AL_LEFT, true);
    float ry = c.y + 58 + bodyH + 14;
    auto row = [&](u64 id, const wchar_t* label, bool check, bool on, const char* icon) {
        Rect rr{ c.x + 8, ry, w - 16, 44 };
        bool hit = ui.behave(id, rr);
        ui.stateLayer(id, rr, 14, T.text);
        if (check) {
            float t = ui.anim(id ^ 3, on ? 1.f : 0.f, 20);
            Rect b{ c.x + 21, ry + 13, 18, 18 };
            if (t < 0.99f) g.stroke(b, withA(T.textDim, 1 - t), 3, 2);
            if (t > 0.01f) { g.fill(b, withA(T.accent, t), 3); g.icon("check", b.x + 9, b.y + 9, 16 * t, T.onAccent); }
        } else g.icon(icon, c.x + 30, ry + 22, 20, T.accent);
        g.text(label, c.x + 54, ry + 13, 13, check ? T.text : T.accent, TW_MED, w - 74);
        ry += 44;
        return hit;
    };
    if (row(HID("avRp"), L"Always make a restore point before changes", true, s_restorePref, nullptr)) s_restorePref = !s_restorePref;
    if (row(HID("avSec"), L"Open Windows Security", false, false, "shield"))
        ShellExecuteW(nullptr, L"open", L"windowsdefender://threatsettings", nullptr, nullptr, SW_SHOWNORMAL);
    return h;
}

static void openApp() {
    std::wstring exe = programExe(), dir = exe.substr(0, exe.find_last_of(L'\\'));
    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
}

static std::wstring mb(long long b) { wchar_t s[32]; swprintf(s, 32, L"%.1f MB", b / 1048576.0); return s; }

static void draw() {
    const Theme& T = s_th;
    g.fill({ 0, 0, g.W, g.H }, T.bg, 0);
    float cx = g.W / 2;
    float a = ui.anim(HID("in"), 1, 9, 0);
    g.opacity = a;
    ui.blob(g.W - 40, 40, 90, 1, withA(T.primaryC, 0.9f), ui.time * 0.25f);
    ui.blob(30, g.H - 20, 64, 2, withA(T.tertiaryC, 0.8f), -ui.time * 0.2f);
    float top = 70 + (1 - a) * 16;
    g.fill({ cx - 56, top, 112, 112 }, T.surfHi, 38);
    if (g.logo) g.imageTint(g.logo, { cx - 41, top + 15, 82, 82 }, T.text);
    int st = s_state;
    std::wstring ver, err; { std::lock_guard<std::mutex> lk(s_mx); ver = s_version; err = s_err; }
    bool inst = installed();
    std::wstring title = st == DONE ? L"cr1mix app is installed" : st == FAILED ? L"Something went wrong" : inst ? L"Update cr1mix app" : L"Install cr1mix app";
    g.textR(title, { 20, top + 134, g.W - 40, 36 }, 26, T.text, TW_BOLD, AL_CENTER);
    std::wstring sub = st == DONE ? L"Find it in the Start menu and on your desktop" : st == CHECKING ? L"Looking for the latest version" : ver.empty() ? L"Open source Windows tweaking utility" : L"Version " + ver + L" · from github.com/cr1mix/cr1mix-app";
    g.textR(sub, { 20, top + 174, g.W - 40, 22 }, 13, T.textDim, TW_REG, AL_CENTER);
    float y = top + 222;
    Rect btn{ cx - 140, y + 70, 280, 52 };
    if (st == CHECKING) {
        ui.spinner(cx, y + 40, 14, 3.5f, T.accent); ui.anyAnim = true;
    } else if (st == READY) {
        g.textR(L"Installs to " + env(L"%ProgramFiles%\\cr1mix app") + L", with Start menu and desktop shortcuts. Windows asks for permission once.", { 40, y, g.W - 80, 48 }, 12.5f, T.textFaint, TW_REG, AL_CENTER, true, true);
        if (ui.btnFilled(HID("go"), btn, inst ? L"Update" : L"Install", "download")) install();
    } else if (st == DOWNLOADING || st == INSTALLING) {
        Rect track{ 60, y + 30, g.W - 120, 8 };
        g.fill(track, T.surfHi, 4);
        long long got = s_got, total = s_total;
        if (st == DOWNLOADING && total > 0) g.fill({ track.x, track.y, track.w * clampf((float)got / total, 0, 1), track.h }, T.accent, 4);
        else {
            float t = (float)fmod(ui.time * 0.7, 1.0), w = track.w * 0.35f, x0 = track.x + (track.w + w) * t - w;
            float l = std::max(track.x, x0), r = std::min(track.r(), x0 + w);
            if (r > l) g.fill({ l, track.y, r - l, track.h }, T.accent, 4);
        }
        std::wstring s = st == INSTALLING ? L"Installing…" : total > 0 ? L"Downloading " + mb(got) + L" of " + mb(total) : L"Downloading…";
        g.textR(s, { 20, y + 52, g.W - 40, 24 }, 13.5f, T.textDim, TW_MED, AL_CENTER);
        ui.anyAnim = true;
    } else if (st == DONE) {
        float h = avNotice(28, y - 8, g.W - 56);
        Rect ob{ cx - 140, y - 8 + h + 18, 280, 52 };
        if (ui.btnFilled(HID("open"), ob, L"Open cr1mix app", "open_in_new")) { saveRestorePref(); openApp(); PostMessageW(s_hwnd, WM_CLOSE, 0, 0); }
    } else {
        g.textR(err, { 40, y - 10, g.W - 80, 70 }, 13, T.danger, TW_REG, AL_CENTER, true, true);
        if (ui.btnFilled(HID("retry"), btn, L"Try again", "refresh")) { if (s_url.empty()) check(); else install(); }
    }
    g.opacity = 1;
    float w = 46, hh = 34, x = g.W - w * 2;
    auto ctl = [&](float bx, const char* ic, bool close) {
        Rect r{ bx, 0, w, hh }; u64 id = HID(ic, 99);
        bool c = ui.behave(id, r);
        float h = ui.anim(id ^ 1, ui.hot == id ? 1.f : 0.f, 20);
        if (h > 0.01f) g.fill(r, close ? withA(rgb(0xD83B3B), 0.92f * h) : withA(T.text, 0.08f * h), 0);
        g.icon(ic, r.x + w / 2, hh / 2, 17, close && h > 0.5f ? rgb(0xFFFFFF) : T.textDim);
        return c;
    };
    if (ctl(x, "remove", false)) ShowWindow(s_hwnd, SW_MINIMIZE);
    if (ctl(x + w, "close", true)) PostMessageW(s_hwnd, WM_CLOSE, 0, 0);
}

static double s_last = 0;
static void frame(bool force) {
    static bool busy = false; if (busy) return; busy = true;
    double t = nowSec();
    bool active = force || ui.anyAnim || (t - s_lastInput) < 0.6;
    if (active || t - s_last >= 0.08) {
        float dt = (float)(s_last ? t - s_last : 0.016); s_last = t;
        ui.th = s_th; ui.beginFrame(dt);
        if (g.begin()) { draw(); g.end(); if (ui.wantHand) SetCursor(LoadCursor(nullptr, IDC_HAND)); }
        ui.endFrame();
    }
    busy = false;
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto mpos = [&](LPARAM l) { ui.in.mx = GET_X_LPARAM(l) / g.scale; ui.in.my = GET_Y_LPARAM(l) / g.scale; s_lastInput = nowSec(); };
    switch (msg) {
    case WM_TIMER: frame(false); return 0;
    case WM_MOUSEMOVE: { mpos(lp); TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 }; TrackMouseEvent(&tme); return 0; }
    case WM_MOUSELEAVE: ui.in.mx = ui.in.my = -1000; return 0;
    case WM_LBUTTONDOWN: SetCapture(h); mpos(lp); ui.in.down = true; ui.in.pressed = true; frame(true); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); mpos(lp); ui.in.down = false; ui.in.released = true; frame(true); return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, IDC_ARROW)); return TRUE; } break;
    case WM_DPICHANGED: { RECT* r = (RECT*)lp; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); g.resize(); frame(true); return 0; }
    case WM_SIZE: if (g.dc) { g.resize(); frame(true); } return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }; ScreenToClient(h, &pt);
        float x = pt.x / g.scale, y = pt.y / g.scale;
        if (y < 34 && x > g.W - 92) return HTCLIENT;
        if (y < 56) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_CLOSE: if (s_state == INSTALLING) return 0; if (s_state == DONE) saveRestorePref(); break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, LPWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HKEY k; DWORD light = 0, sz = sizeof(light);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &k) == ERROR_SUCCESS) { RegQueryValueExW(k, L"AppsUseLightTheme", nullptr, nullptr, (BYTE*)&light, &sz); RegCloseKey(k); }
    s_dark = light == 0;
    s_th = makeTheme(s_dark, 0x9EC9BD, 0.14f);

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"cr1mixInstallerWnd";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);
    POINT cur; GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{ sizeof(mi) }; GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96; GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    float sc = dx / 96.f;
    int ww = (int)(480 * sc), wh = (int)(650 * sc);
    int wx = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - ww) / 2, wy = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - wh) / 2;
    s_hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"cr1mix app installer", WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CAPTION, wx, wy, ww, wh, nullptr, nullptr, hi, nullptr);
    BOOL d = s_dark; DwmSetWindowAttribute(s_hwnd, 20, &d, sizeof(d));
    int corner = 2; DwmSetWindowAttribute(s_hwnd, 33, &corner, sizeof(corner));
    int backdrop = 3; DwmSetWindowAttribute(s_hwnd, 38, &backdrop, sizeof(backdrop));
    MARGINS m{ -1, -1, -1, -1 }; DwmExtendFrameIntoClientArea(s_hwnd, &m);
    SetWindowPos(s_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    if (!g.init(s_hwnd)) { MessageBoxW(nullptr, L"Direct2D could not start.", L"cr1mix app installer", MB_ICONERROR); return 1; }
    ShowWindow(s_hwnd, SW_SHOW);
    check();
    SetTimer(s_hwnd, 1, 8, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}
