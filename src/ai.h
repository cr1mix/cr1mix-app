#pragma once
#include "app.h"
#include <deque>
#include <atomic>

enum AiOp : u8 { AO_APPLY, AO_OFF, AO_CHOOSE, AO_PICK, AO_RUN, AO_SET };

struct AiPick {
    int tweak = -1;
    AiOp op = AO_APPLY;
    int opt = -1;
    std::vector<int> items;
    int value = -1;
    std::wstring reason;
    bool sel = true;
    long long when = 0;
};

struct AiEvent { long long when = 0; std::string icon; std::wstring text; };

struct AiPreset {
    std::string id, base, option;
    std::wstring name, reason;
    std::vector<int> skip;
    std::vector<std::pair<unsigned, unsigned>> nv;
    long long when = 0;
};

struct Ai {
    std::vector<AiPick> picks;
    std::vector<AiPreset> presets;
    std::vector<AiEvent> events;

    std::deque<int> focusQ;
    int focus = -1;
    double focusAt = 0;
    bool focusScrolled = false;
    bool showPicks = false;

    bool follow = true;
    int goal = 0;
    bool privacy = true, advanced = false;

    std::atomic<int> clients{ 0 };
    std::wstring clientName;
    long long lastCall = 0;
    std::atomic<int> server{ 0 };

    void load();
    void save();
    void startServer();
    void processRequests();
    void tick();
    void log(const char* icon, const std::wstring& s);

    int pickIndex(int tweak) const;
    const AiPick* pickFor(int tweak) const { int i = pickIndex(tweak); return i < 0 ? nullptr : &picks[i]; }
    int toggleState(const Tweak& t) const;
    bool satisfied(const AiPick& p) const;
    std::wstring describe(const AiPick& p) const;
    std::vector<int> presetsOf(int base) const;

    void focusOn(int tweak);
    void removePick(int tweak);
    void clearPicks();
    void confirmPick(int tweak);
    void confirmPreset(int tweak, bool on);
    void applySelected();
    bool deletePreset(int tweak, std::wstring& err);

    std::wstring prompt(int goal) const;
    std::wstring promptEn(int goal) const;
    std::wstring exePath() const;
    std::wstring mcpConfig() const;
    std::wstring claudeCodeCommand() const;
};

int aiClientCount();
const wchar_t* aiClientName(int i);
int aiClientStatus(int i);
bool aiClientCopyOnly(int i);
bool aiClientAdd(int i, std::wstring& msg);
extern Ai g_ai;

std::vector<JobItem> aiExclusions(const std::vector<JobItem>& items);
bool copyText(const std::wstring& s);
int runMcpBridge();
void drawAI(const Rect& area);
#define WM_AI_REQUEST (WM_APP + 21)
