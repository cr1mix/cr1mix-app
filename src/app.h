#pragma once
#include "ui.h"
#include "catalog.h"
#include "engine.h"
#include "stats.h"

enum Page { P_SPLASH, P_LOGIN, P_HOME, P_TAB, P_SETUP, P_SETTINGS, P_AI };

std::wstring installDir();
bool isInstalled();
int runInstall(bool desktop, bool relaunch);
int runUninstall();
int runUpdate(const std::wstring& target);
void refreshInstallInfo();
bool avBlocked(DWORD err);

struct Prefs {
    int seed = 0x9EC9BD;
    int theme = 0;
    float transparency = 0.14f;
    bool motion = true;
    bool restorePoint = false;
    bool offline = false;
    long long lastRestore = 0, lastBackup = 0;
    std::wstring backupDir;
    int lang = -1;
    void load(); void save();
};

struct App {
    HWND hwnd = nullptr;
    Prefs pf;
    Page page = P_SPLASH;
    int tab = 0;
    Theme th;
    bool dark = true;
    double startTime = 0;
    bool splashDone = false;

    float barH = 64;
    std::vector<Rect> noDrag;

    int detail = -1, reveal = -1;
    bool sheet = false;
    bool confirmOpen = false; std::wstring confirmTitle, confirmBody, confirmOk; int confirmRisk = 0; std::function<void()> confirmFn;
    std::wstring toast; float toastT = 0; int toastKind = 0;
    std::wstring search; int filter = 0;
    bool paletteOpen = false, historyOpen = false;
    std::wstring query; int querySel = 0;
    void openPalette() { if (page == P_SPLASH || page == P_LOGIN || confirmOpen) return; paletteOpen = true; query.clear(); querySel = 0; }
    void openHistory() { historyOpen = true; detail = -1; planOpen = false; }
    bool planOpen = false; std::wstring planTitle; std::vector<JobItem> planItems; std::vector<u8> planSel;
    void openPlan(const std::wstring& title, const std::vector<JobItem>& items) { planTitle = title; planItems = items; planSel.assign(items.size(), 1); planOpen = true; detail = -1; }

    Scroller scHome, scTab[16], scSetup, scSettings, scDetail, scSheet, scAI, scFind, scHist;

    void go(Page p, int t = -1);
    void confirm(const std::wstring& title, const std::wstring& body, const std::wstring& ok, int risk, std::function<void()> fn);
    void showToast(const std::wstring& s, int kind = 1) { toast = s; toastT = 0; toastKind = kind; }
    void applyTheme();
};
extern App app;
extern Stats S;

void addNoDrag(const Rect& r);
void runReboot();
ID2D1Bitmap* avatarBitmap();

void drawHome(const Rect& area);
void drawTab(const Rect& area);
void drawSetup(const Rect& area);
void drawSettings(const Rect& area);
void drawDetailSheet();
void drawPlanSheet();
void drawProgress();
void drawConfirm();
void drawPalette();
void drawHistorySheet();

void requestToggle(int ti, bool on);
void requestChoice(int ti, int opt);
void requestPick(int ti, const std::vector<int>& items);
void requestRun(int ti, int opt = -1);
void requestRange(int ti, int pos);
void requestUndoAll();
int findScore(const Tweak& t, const std::wstring& q);
void runTask(const std::wstring& title, std::function<void(SayFn)> fn);
void applyMany(const std::wstring& title, const std::vector<JobItem>& items);
void submitJob(const std::wstring& title, const std::vector<JobItem>& items);


const char* tabIcon(const std::string& id);
Col riskColor(int r);
const wchar_t* riskName(int r);
std::wstring fmtBytes(double b);
std::wstring fmtDur(u64 s);
int appliedCount(const Tab& t, int* total = nullptr);
bool tweakVisible(const Tweak& t);
bool tweakOn(const Tweak& t);
