#include "app.h"
#include <shobjidl.h>
#include <shlguid.h>
#include <tlhelp32.h>
#include <msi.h>

static const wchar_t* kUninstKey = L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\cr1mix app";
static const wchar_t* kExeName = L"cr1mix app.exe";
static const wchar_t* kOldMsiUpgradeCode = L"{6E3B1F0A-52C4-4D2B-9C7E-1A8F3D5B2C40}";

std::wstring installDir() { return expandEnv(L"%ProgramFiles%\\cr1mix app"); }
static std::wstring installedExe() { return installDir() + L"\\" + kExeName; }
bool isInstalled() { return fileExists(installedExe()); }
bool avBlocked(DWORD e) { return e == ERROR_VIRUS_INFECTED || e == ERROR_VIRUS_DELETED; }

static void putStr(const RegPath& k, const wchar_t* name, const std::wstring& v) { DWORD t; std::string d; if (encodeValue('s', v, t, d)) regWriteRaw(k, name, t, d, false); }
static void putDword(const RegPath& k, const wchar_t* name, DWORD v) { regWriteRaw(k, name, REG_DWORD, std::string((char*)&v, 4), false); }
static std::wstring startLnk() { return expandEnv(L"%ProgramData%\\Microsoft\\Windows\\Start Menu\\Programs\\cr1mix app.lnk"); }
static std::wstring deskLnk() { return expandEnv(L"%PUBLIC%\\Desktop\\cr1mix app.lnk"); }

static bool makeShortcut(const std::wstring& lnk, const std::wstring& target) {
    IShellLinkW* sl = nullptr; IPersistFile* pf = nullptr; bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) {
        sl->SetPath(target.c_str());
        sl->SetWorkingDirectory(installDir().c_str());
        sl->SetIconLocation(target.c_str(), 0);
        sl->SetDescription(L"cr1mix app");
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) { ok = SUCCEEDED(pf->Save(lnk.c_str(), TRUE)); pf->Release(); }
        sl->Release();
    }
    return ok;
}

static BOOL CALLBACK closeOthers(HWND w, LPARAM) {
    wchar_t cls[64]; DWORD pid = 0;
    if (GetClassNameW(w, cls, 64) && !wcscmp(cls, L"cr1mixWnd") && GetWindowThreadProcessId(w, &pid) && pid != GetCurrentProcessId())
        PostMessageW(w, WM_CLOSE, 0, 0);
    return TRUE;
}
static void endOtherCopies() {
    EnumWindows(closeOthers, 0);
    if (HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"cr1mix.single")) {
        DWORD w = WaitForSingleObject(m, 8000);
        if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) ReleaseMutex(m);
        CloseHandle(m);
    }
    DWORD me = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{ sizeof(pe) };
        if (Process32FirstW(snap, &pe)) do {
            if (pe.th32ProcessID != me && !_wcsicmp(pe.szExeFile, kExeName)) { HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID); if (h) { TerminateProcess(h, 0); WaitForSingleObject(h, 3000); CloseHandle(h); } }
        } while (Process32NextW(snap, &pe));
        CloseHandle(snap);
    }
}

static void removeOldMsi() {
    wchar_t code[39];
    std::vector<std::wstring> codes;
    for (DWORD i = 0; MsiEnumRelatedProductsW(kOldMsiUpgradeCode, 0, i, code) == ERROR_SUCCESS; i++) codes.push_back(code);
    std::wstring msiexec = expandEnv(L"%SystemRoot%\\System32\\msiexec.exe");
    for (auto& c : codes) runHidden(L"\"" + msiexec + L"\" /x " + c + L" /qn REBOOT=ReallySuppress", 180000, false);
}

static void writeUninstallEntry() {
    std::wstring exe = installedExe();
    RegPath k = regParse(kUninstKey);
    regCreateKey(k, false);
    putStr(k, L"DisplayName", L"cr1mix app");
    putStr(k, L"DisplayVersion", CR1MIX_VERSION);
    putStr(k, L"Publisher", L"cr1mix");
    putStr(k, L"DisplayIcon", exe + L",0");
    putStr(k, L"InstallLocation", installDir());
    putStr(k, L"UninstallString", L"\"" + exe + L"\" --uninstall");
    putStr(k, L"URLInfoAbout", L"https://github.com/cr1mix/cr1mix-app");
    putDword(k, L"NoModify", 1); putDword(k, L"NoRepair", 1);
    WIN32_FILE_ATTRIBUTE_DATA fa{}; if (GetFileAttributesExW(exe.c_str(), GetFileExInfoStandard, &fa)) putDword(k, L"EstimatedSize", fa.nFileSizeLow / 1024 + 1);
}

int runInstall(bool desktop, bool relaunch) {
    std::wstring dir = installDir(), exe = installedExe();
    bool keepDesk = fileExists(deskLnk());
    endOtherCopies();
    removeOldMsi();
    if (!ensureDir(dir)) return 2;
    if (_wcsicmp(selfPath().c_str(), exe.c_str())) {
        bool copied = false; DWORD e = 0;
        for (int i = 0; i < 12 && !copied; i++) { copied = CopyFileW(selfPath().c_str(), exe.c_str(), FALSE) != 0; if (!copied) { e = GetLastError(); if (avBlocked(e)) break; Sleep(300); } }
        if (!copied) return avBlocked(e) ? 4 : 3;
    }
    makeShortcut(startLnk(), exe);
    if (desktop || keepDesk) makeShortcut(deskLnk(), exe);
    writeUninstallEntry();
    if (relaunch) ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    return 0;
}

int runUpdate(const std::wstring& target) {
    if (target.empty() || !_wcsicmp(target.c_str(), installedExe().c_str())) return runInstall(false, true);
    endOtherCopies();
    bool copied = false; DWORD e = 0;
    for (int i = 0; i < 12 && !copied; i++) { copied = CopyFileW(selfPath().c_str(), target.c_str(), FALSE) != 0; if (!copied) { e = GetLastError(); if (avBlocked(e)) break; Sleep(300); } }
    if (!copied) return avBlocked(e) ? 4 : 3;
    std::wstring dir = target.substr(0, target.find_last_of(L'\\'));
    ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    return 0;
}

void refreshInstallInfo() {
    if (_wcsicmp(selfPath().c_str(), installedExe().c_str())) return;
    RegPath k = regParse(kUninstKey);
    if (!regKeyExists(k) || regString(k, L"DisplayVersion") != CR1MIX_VERSION) writeUninstallEntry();
}

int runUninstall() {
    int r = MessageBoxW(nullptr, L"Remove cr1mix app from this PC?\n\nTweaks you applied stay as they are. To put Windows back first, open the app and use Settings > Undo everything.",
        L"Uninstall cr1mix app", MB_YESNO | MB_ICONQUESTION);
    if (r != IDYES) return 0;
    endOtherCopies();
    DeleteFileW(startLnk().c_str());
    DeleteFileW(deskLnk().c_str());
    regDeleteTree(regParse(kUninstKey), false);
    std::wstring exe = installedExe(), dir = installDir();
    bool self = !_wcsicmp(selfPath().c_str(), exe.c_str());
    if (!self && DeleteFileW(exe.c_str())) RemoveDirectoryW(dir.c_str());
    else { MoveFileExW(exe.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT); MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT); }
    MessageBoxW(nullptr, self ? L"cr1mix app was removed. Its folder in Program Files goes away the next time you restart." : L"cr1mix app was removed.", L"cr1mix app", MB_ICONINFORMATION);
    return 0;
}
