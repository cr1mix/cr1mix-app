#include "ai.h"
#include "json.h"
#include "i18n.h"
#include "sensors.h"
#include "startup.h"
#include <sddl.h>
#include <powrprof.h>
#include <thread>
#include <future>
#include <ctime>

Ai g_ai;

static std::string U(const std::wstring& s) { return u16to8(s); }
static std::wstring W(const std::string& s) { return u8to16(s); }
static long long nowEpoch() { return (long long)time(nullptr); }
static std::wstring aiFile() { return expandEnv(L"%LOCALAPPDATA%\\cr1mix\\ai.json"); }

static std::wstring pipeName() {
    DWORD sid = 0; ProcessIdToSessionId(GetCurrentProcessId(), &sid);
    return L"\\\\.\\pipe\\cr1mix.ai." + std::to_wstring(sid);
}

static const char* kOpNames[] = { "apply", "switch_off", "choose", "remove", "run", "set" };

static int optIndex(const Tweak& t, const std::string& key) {
    if (key.empty()) return -1;
    for (size_t i = 0; i < t.opts.size(); i++) if (!t.opts[i].hidden && t.opts[i].key == key) return (int)i;
    std::wstring wk = W(key);
    for (size_t i = 0; i < t.opts.size(); i++) if (!t.opts[i].hidden && !_wcsicmp(t.opts[i].label.c_str(), wk.c_str())) return (int)i;
    return -1;
}
static int recOpt(const Tweak& t) {
    for (size_t i = 0; i < t.opts.size(); i++) if (t.opts[i].rec && !t.opts[i].hidden) return (int)i;
    for (size_t i = 0; i < t.opts.size(); i++) if (!t.opts[i].hidden) return (int)i;
    return -1;
}
static std::wstring rangeKey(const Range& r, int i) { return i < 0 || i >= r.count() ? L"" : r.marks[i].empty() ? std::to_wstring(r.stops[i]) : r.marks[i]; }
static std::wstring jsonText(const JV& v) { if (v.t != JV::Num) return W(v.str()); wchar_t b[40]; swprintf(b, 40, L"%.3f", std::clamp(v.n, -1e9, 1e9)); return b; }
static bool liveTweak(int i) { return i >= 0 && i < (int)g_cat.tweaks.size() && !g_cat.tweaks[i].gone; }

struct NvVal { const char* name; unsigned v; };
struct NvSet { unsigned id; const char* key; const wchar_t* label; std::vector<NvVal> vals; unsigned lo = 0, hi = 0; };
static const std::vector<NvSet>& nvTable() {
    static const std::vector<NvSet> t = {
        { 390467, "low_latency_mode", L"Low Latency Mode", { {"off", 0}, {"on", 1}, {"ultra", 2} } },
        { 11041231, "vertical_sync", L"Vertical sync", { {"application", 0x60925292}, {"force_off", 0x08416747}, {"force_on", 0x47814940}, {"fast_sync", 0x18888888} } },
        { 274197361, "power_management", L"Power management mode", { {"adaptive", 0}, {"prefer_max_performance", 1}, {"driver_controlled", 2}, {"consistent_performance", 3}, {"optimal_power", 5} } },
        { 277041154, "max_frame_rate", L"Max frame rate", { {"off", 0} }, 20, 1000 },
        { 553505273, "triple_buffering", L"Triple buffering", { {"off", 0}, {"on", 1} } },
        { 8102046, "max_prerendered_frames", L"Max pre-rendered frames", { {"application", 0}, {"1", 1}, {"2", 2}, {"3", 3}, {"4", 4} } },
        { 6600001, "preferred_refresh_rate", L"Preferred refresh rate", { {"application", 0}, {"highest_available", 1} } },
        { 549528094, "threaded_optimization", L"Threaded optimization", { {"auto", 0}, {"on", 1}, {"off", 2} } },
        { 1675263, "shader_cache", L"Shader cache", { {"off", 0}, {"on", 1} } },
        { 11306135, "shader_cache_size", L"Shader cache size", { {"10gb", 10240}, {"100gb", 102400}, {"unlimited", 0xFFFFFFFF} } },
        { 13510289, "texture_filtering_quality", L"Texture filtering quality", { {"high_quality", 0xFFFFFFF6}, {"quality", 0}, {"performance", 10}, {"high_performance", 20} } },
        { 1686376, "negative_lod_bias", L"Texture filtering negative LOD bias", { {"allow", 0}, {"clamp", 1} } },
        { 276757595, "antialiasing_mode", L"Antialiasing mode", { {"application", 0}, {"override", 1}, {"enhance", 2} } },
        { 276089202, "fxaa", L"FXAA", { {"off", 0}, {"on", 1} } },
        { 10011052, "mfaa", L"MFAA", { {"off", 0}, {"on", 1} } },
        { 283962569, "cuda_sysmem_fallback", L"CUDA sysmem fallback policy", { {"driver_default", 0}, {"prefer_no_fallback", 1}, {"prefer_fallback", 2} } },
        { 269573258, "whisper_mode", L"Whisper Mode", { {"off", 0}, {"on", 1} } },
    };
    return t;
}
static const NvSet* nvFind(const std::string& key) {
    for (auto& s : nvTable()) if (key == s.key || key == std::to_string(s.id)) return &s;
    return nullptr;
}
static const NvSet* nvFindId(unsigned id) { for (auto& s : nvTable()) if (s.id == id) return &s; return nullptr; }
static std::string nvValueName(const NvSet& s, unsigned v) {
    for (auto& x : s.vals) if (x.v == v) return x.name;
    if (s.hi && v >= s.lo && v <= s.hi) return std::to_string(v) + " fps";
    return std::to_string(v);
}
static std::wstring pretty(const std::string& k) { std::wstring w = W(k); for (auto& c : w) if (c == L'_') c = L' '; return w; }

static std::vector<Act> baseActs(const Tweak& b, int opt) {
    if (b.kind == TK_CHOICE) { if (opt >= 0 && opt < (int)b.opts.size()) return b.opts[opt].acts; return {}; }
    return b.on;
}
static bool hasNv(const std::vector<Act>& acts) { for (auto& a : acts) if (a.v == V_NVDRS) return true; return false; }

static bool buildPreset(const AiPreset& p, Tweak& out, std::wstring& err) {
    int bi = g_cat.find(p.base);
    if (!liveTweak(bi)) { err = L"unknown base tweak " + W(p.base); return false; }
    const Tweak& b = g_cat.tweaks[bi];
    if (b.aiBase >= 0 || (b.kind != TK_TOGGLE && b.kind != TK_CHOICE)) { err = L"only on/off and choice tweaks can have custom presets"; return false; }
    int opt = -1;
    if (b.kind == TK_CHOICE) { opt = p.option.empty() ? recOpt(b) : optIndex(b, p.option); if (opt < 0) { err = L"unknown option " + W(p.option) + L" for " + W(b.id); return false; } }
    std::vector<Act> src = baseActs(b, opt), acts;
    std::vector<std::wstring> notes;
    notes.push_back(L"Based on " + b.name + (opt >= 0 ? L" · " + b.opts[opt].label : L""));
    std::set<int> skip(p.skip.begin(), p.skip.end());
    for (int i = 0; i < (int)src.size(); i++) {
        if (skip.count(i)) { notes.push_back(L"Leaves out: " + describeAct(src[i])); continue; }
        acts.push_back(src[i]);
    }
    if (!p.nv.empty() && !hasNv(src)) { err = L"NVIDIA settings can only be changed in a preset of an NVIDIA profile tweak"; return false; }
    for (auto& kv : p.nv) {
        const NvSet* s = nvFindId(kv.first); if (!s) continue;
        std::wstring vname = pretty(nvValueName(*s, kv.second));
        bool found = false;
        for (auto& a : acts) if (a.v == V_NVDRS && (unsigned)a.n == kv.first) {
            unsigned old = (unsigned)wcstoul(a.b.c_str(), nullptr, 0);
            if (old != kv.second) notes.push_back(std::wstring(s->label) + L": " + pretty(nvValueName(*s, old)) + L"  →  " + vname);
            a.b = std::to_wstring(kv.second); a.a = std::wstring(s->label) + L": " + vname; found = true;
        }
        if (!found) {
            Act a{}; a.v = V_NVDRS; a.n = (int)kv.first; a.b = std::to_wstring(kv.second); a.a = std::wstring(s->label) + L": " + vname;
            acts.push_back(a); notes.push_back(L"Adds " + std::wstring(s->label) + L": " + vname);
        }
    }
    if (acts.empty()) { err = L"a preset needs at least one change"; return false; }
    out = Tweak();
    out.id = p.id; out.tab = b.tab; out.sub = b.sub; out.icon = b.icon;
    out.name = p.name.empty() ? b.name + L" (AI)" : p.name;
    out.desc = p.reason.empty() ? L"A custom version of " + b.name + L" made by the AI." : p.reason;
    out.kind = TK_TOGGLE; out.fl = b.fl & ~TF_REC; out.risk = b.risk;
    out.on = acts;
    if (b.kind == TK_TOGGLE && b.hasOff) { out.off = b.off; out.hasOff = true; }
    out.aiBase = bi; out.aiNotes = notes; out.state = g_eng.journaled(out) ? 1 : 0;
    return true;
}

static JV pickJson(const AiPick& p) {
    const Tweak& t = g_cat.tweaks[p.tweak];
    JV o = JV::obj();
    o.set("id", JV::str_(t.id));
    o.set("op", JV::str_(kOpNames[p.op]));
    if (p.opt >= 0 && p.opt < (int)t.opts.size()) o.set("option", JV::str_(t.opts[p.opt].key));
    if (!p.items.empty()) { JV a = JV::arr(); for (int k : p.items) if (k >= 0 && k < (int)t.opts.size()) a.a.push_back(JV::str_(t.opts[k].key)); o.set("items", a); }
    if (p.op == AO_SET) o.set("value", JV::str_(U(rangeKey(t.rg, p.value))));
    o.set("reason", JV::str_(U(p.reason)));
    o.set("sel", JV::bool_(p.sel));
    o.set("when", JV::num_((double)p.when));
    return o;
}

void Ai::save() {
    JV root = JV::obj();
    root.set("version", JV::num_(1));
    root.set("follow", JV::bool_(follow));
    root.set("goal", JV::num_(goal));
    root.set("privacy", JV::bool_(privacy));
    root.set("advanced", JV::bool_(advanced));
    JV pr = JV::arr();
    for (auto& p : presets) {
        JV o = JV::obj();
        o.set("id", JV::str_(p.id)); o.set("base", JV::str_(p.base)); o.set("option", JV::str_(p.option));
        o.set("name", JV::str_(U(p.name))); o.set("reason", JV::str_(U(p.reason)));
        JV sk = JV::arr(); for (int i : p.skip) sk.a.push_back(JV::num_(i)); o.set("skip", sk);
        JV nv = JV::arr(); for (auto& kv : p.nv) { JV x = JV::arr(); x.a.push_back(JV::num_(kv.first)); x.a.push_back(JV::num_(kv.second)); nv.a.push_back(x); } o.set("nvidia", nv);
        o.set("when", JV::num_((double)p.when));
        pr.a.push_back(o);
    }
    root.set("presets", pr);
    JV pk = JV::arr(); for (auto& p : picks) if (liveTweak(p.tweak)) pk.a.push_back(pickJson(p));
    root.set("picks", pk);
    JV ev = JV::arr();
    for (size_t i = events.size() > 60 ? events.size() - 60 : 0; i < events.size(); i++) {
        JV o = JV::obj(); o.set("when", JV::num_((double)events[i].when)); o.set("icon", JV::str_(events[i].icon)); o.set("text", JV::str_(U(events[i].text))); ev.a.push_back(o);
    }
    root.set("events", ev);
    ensureDir(expandEnv(L"%LOCALAPPDATA%\\cr1mix"));
    writeFileUtf8(aiFile(), jdump(root, 1));
}

void Ai::load() {
    bool ok = false;
    JV root = jparse(readFileBytes(aiFile()), &ok);
    if (!ok || root.t != JV::Obj) return;
    follow = root["follow"].boolean(true);
    goal = std::clamp((int)root["goal"].num(0), 0, 3);
    privacy = root["privacy"].boolean(true);
    advanced = root["advanced"].boolean(false);
    for (auto& o : root["presets"].a) {
        AiPreset p;
        p.id = o["id"].str(); p.base = o["base"].str(); p.option = o["option"].str();
        p.name = W(o["name"].str()); p.reason = W(o["reason"].str()); p.when = (long long)o["when"].num(0);
        for (auto& s : o["skip"].a) p.skip.push_back((int)s.num(-1));
        for (auto& kv : o["nvidia"].a) if (kv.size() == 2) p.nv.push_back({ (unsigned)kv[0].num(0), (unsigned)kv[1].num(0) });
        if (p.id.rfind("ai.", 0) != 0 || g_cat.find(p.id) >= 0) continue;
        Tweak t; std::wstring err;
        if (!buildPreset(p, t, err)) continue;
        if (g_cat.addPreset(std::move(t)) < 0) break;
        presets.push_back(p);
    }
    for (auto& o : root["picks"].a) {
        int ti = g_cat.find(o["id"].str()); if (!liveTweak(ti)) continue;
        const Tweak& t = g_cat.tweaks[ti];
        AiPick p; p.tweak = ti;
        std::string op = o["op"].str();
        for (int i = 0; i < 6; i++) if (op == kOpNames[i]) p.op = (AiOp)i;
        p.opt = optIndex(t, o["option"].str());
        for (auto& k : o["items"].a) { int x = optIndex(t, k.str()); if (x >= 0) p.items.push_back(x); }
        p.reason = W(o["reason"].str()); p.sel = o["sel"].boolean(true); p.when = (long long)o["when"].num(0);
        if (p.op == AO_CHOOSE && p.opt < 0) continue;
        if (p.op == AO_SET) { p.value = t.kind == TK_RANGE ? t.rg.parse(jsonText(o["value"])) : -1; if (p.value < 0) continue; }
        if (t.kind == TK_RANGE && p.op != AO_SET && p.op != AO_OFF) continue;
        picks.push_back(p);
    }
    for (auto& o : root["events"].a) events.push_back({ (long long)o["when"].num(0), o["icon"].str(), W(o["text"].str()) });
}

void Ai::log(const char* icon, const std::wstring& s) {
    events.push_back({ nowEpoch(), icon, s });
    if (events.size() > 80) events.erase(events.begin(), events.begin() + (events.size() - 60));
}

int Ai::pickIndex(int tweak) const { for (size_t i = 0; i < picks.size(); i++) if (picks[i].tweak == tweak) return (int)i; return -1; }

int Ai::toggleState(const Tweak& t) const {
    const AiPick* p = pickFor(t.idx);
    if (!p) return 0;
    if (p->op == AO_OFF) return 2;
    return 1;
}

bool Ai::satisfied(const AiPick& p) const {
    if (!liveTweak(p.tweak)) return true;
    const Tweak& t = g_cat.tweaks[p.tweak];
    switch (p.op) {
    case AO_APPLY: return t.kind == TK_TOGGLE && t.state == 1;
    case AO_OFF: return !tweakOn(t);
    case AO_CHOOSE: return t.state == p.opt;
    case AO_SET: return t.pos == p.value && t.rg.exact(t.raw);
    case AO_PICK: { for (int k : p.items) if (k < (int)t.picked.size() && !t.picked[k]) return false; return !p.items.empty(); }
    default: return false;
    }
}

std::wstring Ai::describe(const AiPick& p) const {
    const Tweak& t = g_cat.tweaks[p.tweak];
    switch (p.op) {
    case AO_OFF: return t.kind == TK_CHOICE || t.kind == TK_RANGE ? L"Restore what it was before" : L"Switch off";
    case AO_CHOOSE: return L"Set to " + (p.opt >= 0 && p.opt < (int)t.opts.size() ? t.opts[p.opt].label : L"?");
    case AO_SET: return L"Set to " + t.rg.text(p.value);
    case AO_PICK: { std::wstring s = L"Remove "; for (size_t i = 0; i < p.items.size(); i++) { if (i) s += L", "; s += t.opts[p.items[i]].label; } return s; }
    case AO_RUN: return L"Run once" + (p.opt >= 0 && p.opt < (int)t.opts.size() ? L": " + t.opts[p.opt].label : L"");
    default: return t.aiBase >= 0 ? L"Use this AI preset" : L"Switch on";
    }
}

std::vector<int> Ai::presetsOf(int base) const {
    std::vector<int> out;
    for (auto& p : presets) { int i = g_cat.find(p.id); if (liveTweak(i) && g_cat.tweaks[i].aiBase == base) out.push_back(i); }
    return out;
}

std::vector<JobItem> aiExclusions(const std::vector<JobItem>& items) {
    std::vector<JobItem> pre, out;
    std::set<int> reverted;
    auto revert = [&](int ti) { if (reverted.insert(ti).second) pre.push_back(JobItem{ ti, J_REVERT, -1, {} }); };
    std::set<int> applying;
    for (auto& it : items) if (it.op != J_REVERT) applying.insert(it.tweak);
    for (auto& it : items) {
        if (it.op == J_REVERT || !liveTweak(it.tweak)) continue;
        const Tweak& t = g_cat.tweaks[it.tweak];
        if (t.aiBase >= 0) {
            if (g_eng.journaled(g_cat.tweaks[t.aiBase]) && !applying.count(t.aiBase)) revert(t.aiBase);
            for (int s : g_ai.presetsOf(t.aiBase)) if (s != it.tweak && g_eng.journaled(g_cat.tweaks[s])) revert(s);
        } else {
            for (int s : g_ai.presetsOf(it.tweak)) if (g_eng.journaled(g_cat.tweaks[s]) && !applying.count(s)) revert(s);
        }
    }
    for (auto& it : items) if (!(it.op == J_REVERT && reverted.count(it.tweak))) out.push_back(it);
    pre.insert(pre.end(), out.begin(), out.end());
    return pre;
}

static JobItem jobFor(const AiPick& p) {
    switch (p.op) {
    case AO_OFF: return JobItem{ p.tweak, J_REVERT, -1, {} };
    case AO_CHOOSE: return JobItem{ p.tweak, J_CHOOSE, p.opt, {} };
    case AO_SET: return JobItem{ p.tweak, J_SET, -1, {}, p.value };
    case AO_PICK: { std::vector<int> left; const Tweak& t = g_cat.tweaks[p.tweak]; for (int k : p.items) if (k < (int)t.picked.size() && !t.picked[k]) left.push_back(k); return JobItem{ p.tweak, J_PICK, -1, left }; }
    case AO_RUN: return JobItem{ p.tweak, J_RUN, p.opt, {} };
    default: return JobItem{ p.tweak, J_APPLY, -1, {} };
    }
}

void Ai::focusOn(int tweak) {
    if (!liveTweak(tweak)) return;
    if (!focusQ.empty() && focusQ.back() == tweak) return;
    if (focusQ.size() > 40) focusQ.pop_front();
    focusQ.push_back(tweak);
}

void Ai::tick() {
    double now = nowSec();
    float dwell = focusQ.size() > 6 ? 0.55f : 1.15f;
    if (focus >= 0 && now - focusAt > dwell) focus = -1;
    if (focus >= 0 || focusQ.empty() || app.confirmOpen) return;
    bool pageOk = app.page == P_HOME || app.page == P_TAB || app.page == P_SETUP || app.page == P_SETTINGS || app.page == P_AI;
    if (!pageOk) return;
    focus = focusQ.front(); focusQ.pop_front();
    if (!liveTweak(focus) || !tweakVisible(g_cat.tweaks[focus])) { focus = -1; return; }
    focusAt = now; focusScrolled = false;
    if (follow) {
        int tab = g_cat.tabIndex(g_cat.tweaks[focus].tab);
        if (tab >= 0) {
            if (app.page != P_TAB || app.tab != tab) app.go(P_TAB, tab);
            else { app.detail = -1; app.planOpen = false; app.search.clear(); }
        }
        if (IsIconic(app.hwnd)) ShowWindow(app.hwnd, SW_SHOWNOACTIVATE);
    }
    ui.anyAnim = true;
}

void Ai::removePick(int tweak) {
    int i = pickIndex(tweak); if (i < 0) return;
    picks.erase(picks.begin() + i); save();
}
void Ai::clearPicks() {
    if (picks.empty()) return;
    log("delete_sweep", L"Cleared " + std::to_wstring(picks.size()) + L" AI pick" + (picks.size() == 1 ? L"" : L"s"));
    picks.clear(); save();
}

static std::wstring riskLine(int adv, int caution) {
    std::wstring s;
    if (adv) s += L"\n" + std::to_wstring(adv) + L" of them are advanced changes.";
    else if (caution) s += L"\n" + std::to_wstring(caution) + L" of them need some care.";
    return s;
}

void Ai::confirmPick(int tweak) {
    int pi = pickIndex(tweak); if (pi < 0 || !liveTweak(tweak)) return;
    if (g_eng.running) { app.showToast(L"Wait for the current change to finish", 2); return; }
    const AiPick& p = picks[pi]; const Tweak& t = g_cat.tweaks[tweak];
    std::wstring body = L"The AI picked: " + describe(p) + L".";
    if (!p.reason.empty()) body += L"\n\nWhy: " + p.reason;
    if (t.aiBase >= 0 && !t.aiNotes.empty()) { body += L"\n\nWhat the AI changed:"; for (size_t i = 0; i < t.aiNotes.size() && i < 8; i++) body += L"\n  •  " + t.aiNotes[i]; }
    body += L"\n\nYour current settings are saved first, so you can switch it back later.";
    if (app.pf.restorePoint) body += L"\nA restore point is created first.";
    JobItem it = jobFor(p);
    app.confirm(t.name, body, L"Apply", std::max(1, t.risk), [this, tweak, it] {
        submitJob(g_cat.tweaks[tweak].name, { it });
        log("task_alt", L"You applied the AI pick " + g_cat.tweaks[tweak].name);
        removePick(tweak);
    });
}

void Ai::confirmPreset(int tweak, bool on) {
    if (!liveTweak(tweak)) return;
    if (g_eng.running) { app.showToast(L"Wait for the current change to finish", 2); return; }
    const Tweak& t = g_cat.tweaks[tweak];
    if (!on) { submitJob(t.name, { JobItem{ tweak, J_REVERT, -1, {} } }); return; }
    std::wstring body = t.desc + L"\n\nWhat the AI changed:";
    for (size_t i = 0; i < t.aiNotes.size() && i < 10; i++) body += L"\n  •  " + t.aiNotes[i];
    if (t.aiBase >= 0 && g_eng.journaled(g_cat.tweaks[t.aiBase])) body += L"\n\n" + g_cat.tweaks[t.aiBase].name + L" is switched off first, so the two don't overlap.";
    body += L"\n\nYour current settings are saved first, so you can switch it back later.";
    app.confirm(t.name, body, L"Apply preset", std::max(1, t.risk), [this, tweak] {
        submitJob(g_cat.tweaks[tweak].name, { JobItem{ tweak, J_APPLY, -1, {} } });
        removePick(tweak);
    });
}

void Ai::applySelected() {
    if (g_eng.running) { app.showToast(L"Wait for the current change to finish", 2); return; }
    std::vector<JobItem> items; std::vector<int> done;
    int adv = 0, caution = 0;
    std::vector<int> order;
    for (size_t i = 0; i < picks.size(); i++) if (picks[i].sel && liveTweak(picks[i].tweak)) order.push_back((int)i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const Tweak& x = g_cat.tweaks[picks[a].tweak]; const Tweak& y = g_cat.tweaks[picks[b].tweak];
        int ta = g_cat.tabIndex(x.tab), tb = g_cat.tabIndex(y.tab);
        return ta != tb ? ta < tb : x.idx < y.idx;
    });
    std::wstring names;
    for (int i : order) {
        const AiPick& p = picks[i];
        done.push_back(p.tweak);
        if (satisfied(p)) continue;
        const Tweak& t = g_cat.tweaks[p.tweak];
        if (!tweakVisible(t)) continue;
        JobItem it = jobFor(p);
        if (it.op == J_PICK && it.items.empty()) continue;
        items.push_back(it);
        if (t.risk >= 3) adv++; else if (t.risk == 2) caution++;
        if (items.size() <= 10) names += L"\n  •  " + t.name + L"  (" + describe(p) + L")";
    }
    if (items.empty()) {
        if (!done.empty()) { for (int t : done) { int k = pickIndex(t); if (k >= 0) picks.erase(picks.begin() + k); } log("task_alt", L"Everything the AI picked was already set"); save(); }
        app.showToast(L"Everything selected is already set", 1); return;
    }
    std::wstring body = std::to_wstring(items.size()) + L" change" + (items.size() == 1 ? L"" : L"s") + L" picked by the AI will be made:" + names;
    if (items.size() > 10) body += L"\n  …and " + std::to_wstring(items.size() - 10) + L" more";
    body += riskLine(adv, caution);
    body += L"\nEvery change is saved, so each one can be switched back on its own later.";
    if (app.pf.restorePoint) body += L"\nA restore point is created first.";
    app.confirm(L"Apply the AI's picks?", body, L"Apply " + std::to_wstring(items.size()), adv ? 3 : 1, [this, items, done] {
        submitJob(L"AI optimize", items);
        for (int t : done) { int k = pickIndex(t); if (k >= 0) picks.erase(picks.begin() + k); }
        log("task_alt", L"You applied " + std::to_wstring(items.size()) + L" AI pick" + (items.size() == 1 ? L"" : L"s"));
        save();
    });
}

bool Ai::deletePreset(int tweak, std::wstring& err) {
    if (!liveTweak(tweak) || g_cat.tweaks[tweak].aiBase < 0) { err = L"That is not an AI preset"; return false; }
    Tweak& t = g_cat.tweaks[tweak];
    if (t.busy || g_eng.running || g_eng.detecting) { err = L"cr1mix app is busy, try again in a moment"; return false; }
    if (g_eng.journaled(t)) { err = L"This preset is applied. Switch it off first"; return false; }
    std::string id = t.id; std::wstring nm = t.name;
    removePick(tweak);
    for (auto it = focusQ.begin(); it != focusQ.end();) if (*it == tweak) it = focusQ.erase(it); else ++it;
    if (focus == tweak) focus = -1;
    if (app.detail == tweak) app.detail = -1;
    g_cat.dropPreset(tweak);
    presets.erase(std::remove_if(presets.begin(), presets.end(), [&](const AiPreset& p) { return p.id == id; }), presets.end());
    log("delete", L"Deleted the preset " + nm);
    save();
    return true;
}

static const wchar_t* kGoals[] = { L"maximum performance and the highest, steadiest FPS", L"a balanced setup: faster and cleaner, but nothing I would miss",
    L"the lowest input latency for competitive games", L"a quiet, cool laptop that lasts long on battery" };

std::wstring Ai::prompt(int gl) const {
    gl = std::clamp(gl, 0, 3);
    if (g_lang != LANG_EN) {
        std::wstring en = promptEn(gl);
        std::wstring out = tr(en);
        return out + (g_lang == LANG_IT ? L"\n\nParlami in italiano." : L"\n\nОтвечай мне по-русски.");
    }
    return promptEn(gl);
}
std::wstring Ai::promptEn(int gl) const {
    std::wstring s =
        L"Optimize my Windows PC with cr1mix app. You can reach the app through its MCP tools (server \"cr1mix-app\").\n"
        L"My goal: " + std::wstring(kGoals[gl]) + L".\n\n"
        L"1. Call get_pc_info and list_categories to see my hardware and what is already applied.\n"
        L"2. Before picking anything, ask me 4 to 6 short questions in one message and wait for my answers. For example: what I mainly use the PC for, which games or apps, "
        L"whether I need Bluetooth, Wi-Fi, printing, Xbox / Game Pass, OneDrive or the Microsoft Store, whether it is a laptop I use on battery, and how much risk I accept.\n"
        L"3. Then go through the categories with list_tweaks (use get_tweak when you need details) and call select_tweaks with a short reason for every pick. "
        L"Prefer recommended and safe tweaks. Skip anything that would break something I said I use.";
    s += advanced ? L" I accept advanced tweaks when they clearly help my goal.\n" : L" Do not pick advanced tweaks unless I say yes to them.\n";
    s += privacy ? L"4. Include privacy and telemetry tweaks that do not break my apps.\n" : L"4. Leave privacy and telemetry settings alone unless they cost performance.\n";
    s += L"5. If I have an NVIDIA GPU, call nvidia_get_settings and make a custom NVIDIA profile with create_custom_preset tuned to my answers "
         L"(for example a frame rate cap a little under my refresh rate). You can also make custom presets of other tweaks by leaving out lines that conflict with what I need.\n"
         L"6. You cannot apply anything yourself. When you are done, call open_ai_page, give me a short summary of what you picked and why, "
         L"and tell me to review the picks there and press Apply.";
    return s;
}

std::wstring Ai::exePath() const { return selfPath(); }
static std::wstring jsonPath(const std::wstring& p) { std::wstring o; for (wchar_t c : p) { if (c == L'\\') o += L"\\\\"; else if (c == L'"') o += L"\\\""; else o += c; } return o; }
std::wstring Ai::mcpConfig() const {
    return L"{\n  \"mcpServers\": {\n    \"cr1mix-app\": {\n      \"command\": \"" + jsonPath(exePath()) + L"\",\n      \"args\": [\"--mcp\"]\n    }\n  }\n}";
}
std::wstring Ai::claudeCodeCommand() const { return L"claude mcp add cr1mix-app -s user -- \"" + exePath() + L"\" --mcp"; }

enum ClientKind { CK_MCPSERVERS, CK_VSCODE, CK_OPENCODE, CK_CODEX, CK_COPY };
struct ClientDef { const wchar_t* name; ClientKind kind; const wchar_t* dir; const wchar_t* file; const wchar_t* after; };
static const ClientDef kClients[] = {
    { L"Claude Desktop", CK_MCPSERVERS, L"%APPDATA%\\Claude", L"claude_desktop_config.json", L"Quit Claude Desktop from the tray and open it again" },
    { L"Claude Code", CK_COPY, L"%USERPROFILE%\\.claude", nullptr, nullptr },
    { L"OpenCode", CK_OPENCODE, L"%USERPROFILE%\\.config\\opencode", L"opencode.json", L"Start OpenCode again" },
    { L"Cursor", CK_MCPSERVERS, L"%USERPROFILE%\\.cursor", L"mcp.json", L"Turn it on in Cursor Settings, MCP" },
    { L"VS Code", CK_VSCODE, L"%APPDATA%\\Code\\User", L"mcp.json", L"Start it from the MCP servers list in VS Code" },
    { L"Windsurf", CK_MCPSERVERS, L"%USERPROFILE%\\.codeium\\windsurf", L"mcp_config.json", L"Refresh the MCP list in Windsurf" },
    { L"LM Studio", CK_MCPSERVERS, L"%USERPROFILE%\\.lmstudio", L"mcp.json", L"Start LM Studio again" },
    { L"Gemini CLI", CK_MCPSERVERS, L"%USERPROFILE%\\.gemini", L"settings.json", L"Start a new Gemini CLI session" },
    { L"Codex", CK_CODEX, L"%USERPROFILE%\\.codex", L"config.toml", L"Start a new Codex session" },
};
static const int kClientN = (int)(sizeof(kClients) / sizeof(kClients[0]));

int aiClientCount() { return kClientN; }
const wchar_t* aiClientName(int i) { return i >= 0 && i < kClientN ? kClients[i].name : L""; }
bool aiClientCopyOnly(int i) { return i >= 0 && i < kClientN && kClients[i].kind == CK_COPY; }

static std::vector<std::wstring> clientFiles(const ClientDef& c) {
    std::vector<std::wstring> out;
    if (!c.file) return out;
    std::wstring d = expandEnv(c.dir);
    out.push_back(d + L"\\" + c.file);
    if (!wcscmp(c.name, L"Claude Desktop"))
        for (auto& p : globPaths(expandEnv(L"%LOCALAPPDATA%\\Packages\\Claude_*"))) { std::wstring m = p + L"\\LocalCache\\Roaming\\Claude"; if (dirExists(m)) out.push_back(m + L"\\" + c.file); }
    return out;
}

int aiClientStatus(int i) {
    if (i < 0 || i >= kClientN) return 0;
    const ClientDef& c = kClients[i];
    if (c.kind == CK_COPY) return dirExists(expandEnv(c.dir)) || fileExists(expandEnv(L"%USERPROFILE%\\.claude.json")) ? 1 : 0;
    bool found = false;
    for (auto& f : clientFiles(c)) {
        std::wstring d = f.substr(0, f.find_last_of(L'\\'));
        if (dirExists(d)) found = true;
        if (readFileBytes(f).find("cr1mix-app") != std::string::npos) return 2;
    }
    return found ? 1 : 0;
}

static bool writeClientFile(const ClientDef& c, const std::wstring& f, const std::wstring& exe, std::wstring& msg) {
    std::string old = readFileBytes(f);
    std::string body = old;
    if (body.size() >= 3 && (u8)body[0] == 0xEF && (u8)body[1] == 0xBB && (u8)body[2] == 0xBF) body = body.substr(3);
    if (c.kind == CK_CODEX) {
        std::string out, line; bool skip = false;
        size_t p = 0;
        while (p <= body.size()) {
            size_t e = body.find('\n', p); if (e == std::string::npos) e = body.size();
            line = body.substr(p, e - p); p = e + 1;
            std::string t = line; while (!t.empty() && (t.back() == '\r' || t.back() == ' ')) t.pop_back();
            if (!t.empty() && t[0] == '[') skip = t == "[mcp_servers.cr1mix-app]" || t.rfind("[mcp_servers.cr1mix-app.", 0) == 0;
            if (!skip && (p <= body.size() || !line.empty())) out += line + "\n";
            if (e == body.size()) break;
        }
        while (out.size() > 1 && out[out.size() - 1] == '\n' && out[out.size() - 2] == '\n') out.pop_back();
        if (!out.empty() && out.back() != '\n') out += "\n";
        if (!out.empty()) out += "\n";
        out += "[mcp_servers.cr1mix-app]\ncommand = "; jesc(out, U(exe)); out += "\nargs = [\"--mcp\"]\n";
        if (!old.empty()) writeFileUtf8(f + L".cr1mix-backup", old);
        ensureDir(f.substr(0, f.find_last_of(L'\\')));
        if (!writeFileUtf8(f, out)) { msg = L"Could not write " + f; return false; }
        return true;
    }
    JV root = JV::obj();
    size_t nonWs = body.find_first_not_of(" \t\r\n");
    if (nonWs != std::string::npos) {
        bool ok = false; root = jparse(body, &ok);
        if (!ok || root.t != JV::Obj) { msg = std::wstring(c.name) + L"'s settings file has comments or could not be read, so it was left alone. Use Copy MCP config and paste it yourself: " + f; return false; }
    }
    JV entry = JV::obj();
    if (c.kind == CK_MCPSERVERS || c.kind == CK_VSCODE) {
        if (c.kind == CK_VSCODE) entry.set("type", JV::str_("stdio"));
        entry.set("command", JV::str_(U(exe)));
        JV args = JV::arr(); args.a.push_back(JV::str_("--mcp")); entry.set("args", args);
        const char* key = c.kind == CK_VSCODE ? "servers" : "mcpServers";
        JV* servers = root.find(key);
        if (!servers || servers->t != JV::Obj) servers = &root.set(key, JV::obj());
        servers->set("cr1mix-app", entry);
    } else {
        if (root.o.empty()) root.set("$schema", JV::str_("https://opencode.ai/config.json"));
        entry.set("type", JV::str_("local"));
        JV cmd = JV::arr(); cmd.a.push_back(JV::str_(U(exe))); cmd.a.push_back(JV::str_("--mcp")); entry.set("command", cmd);
        entry.set("enabled", JV::bool_(true));
        JV* servers = root.find("mcp");
        if (!servers || servers->t != JV::Obj) servers = &root.set("mcp", JV::obj());
        servers->set("cr1mix-app", entry);
    }
    if (!old.empty()) writeFileUtf8(f + L".cr1mix-backup", old);
    ensureDir(f.substr(0, f.find_last_of(L'\\')));
    if (!writeFileUtf8(f, jdump(root, 2) + "\n")) { msg = L"Could not write " + f; return false; }
    return true;
}

bool aiClientAdd(int i, std::wstring& msg) {
    if (i < 0 || i >= kClientN) return false;
    const ClientDef& c = kClients[i];
    if (c.kind == CK_COPY) {
        bool ok = copyText(g_ai.claudeCodeCommand());
        msg = ok ? L"Command copied. Paste it into a terminal" : L"Could not copy";
        return ok;
    }
    std::wstring exe = g_ai.exePath();
    int written = 0;
    for (auto& f : clientFiles(c)) {
        std::wstring d = f.substr(0, f.find_last_of(L'\\'));
        if (written && !dirExists(d)) continue;
        if (!writeClientFile(c, f, exe, msg)) return false;
        written++;
    }
    if (!written) { msg = L"Nothing was written"; return false; }
    g_ai.log("link", std::wstring(L"Added cr1mix app to ") + c.name);
    g_ai.save();
    msg = std::wstring(L"Added to ") + c.name + L". " + c.after;
    return true;
}

bool copyText(const std::wstring& s) {
    if (!OpenClipboard(app.hwnd)) return false;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (h) {
        void* p = GlobalLock(h);
        if (p) { memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t)); GlobalUnlock(h); ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr; }
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    return ok;
}

static const char* kindName(TweakKind k) { return k == TK_TOGGLE ? "on_off" : k == TK_CHOICE ? "choice" : k == TK_PICK ? "remove_apps" : k == TK_RANGE ? "slider" : "one_time_action"; }
static const char* riskWord(int r) { return r >= 3 ? "advanced" : r == 2 ? "caution" : "safe"; }
static std::string stateText(const Tweak& t) {
    switch (t.kind) {
    case TK_TOGGLE: return t.state == 1 ? "on" : "off";
    case TK_CHOICE: return t.state >= 0 && t.state < (int)t.opts.size() ? U(t.opts[t.state].label) : "not set";
    case TK_RANGE: return t.pos < 0 ? "not available on this PC" : U(t.rg.rawText(t.raw)) + (t.state == 1 ? " (set by cr1mix app)" : "");
    case TK_PICK: { int n = 0; for (auto p : t.picked) n += p; return std::to_string(n) + " of " + std::to_string(t.opts.size()) + " removed"; }
    default: return "runs once";
    }
}
static JV tweakBrief(const Tweak& t, bool withDesc) {
    JV o = JV::obj();
    o.set("id", JV::str_(t.id));
    o.set("name", JV::str_(U(t.name)));
    if (const Tab* tb = g_cat.tab(t.tab)) o.set("category", JV::str_(tb->id));
    o.set("type", JV::str_(kindName(t.kind)));
    o.set("state", JV::str_(stateText(t)));
    o.set("risk", JV::str_(riskWord(t.risk)));
    if (t.fl & TF_REC) o.set("recommended", JV::bool_(true));
    if (t.fl & TF_REBOOT) o.set("needs_restart", JV::bool_(true));
    if (t.fl & TF_LOGOFF) o.set("needs_sign_out", JV::bool_(true));
    std::wstring why; if (!g_eng.requirementsMet(t, &why)) o.set("note", JV::str_(U(why)));
    if (t.aiBase >= 0) o.set("ai_preset_of", JV::str_(g_cat.tweaks[t.aiBase].id));
    if (t.kind == TK_CHOICE || t.kind == TK_PICK || (t.kind == TK_ACTION && !t.opts.empty())) {
        JV op = JV::arr();
        for (auto& x : t.opts) { if (x.hidden) continue; std::string s = x.key + " = " + U(x.label) + (x.rec ? " (recommended)" : ""); op.a.push_back(JV::str_(s)); }
        o.set("options", op);
    }
    if (t.kind == TK_RANGE) {
        const Range& r = t.rg; JV v = JV::obj();
        int lo = 0, hi = r.count() - 1; while (hi > lo && r.raws[hi] != r.stops[hi] * r.mul) hi--;
        v.set("min", JV::num_(r.stops[lo])); v.set("max", JV::num_(r.stops[hi]));
        if (!r.unit.empty()) v.set("unit", JV::str_(U(r.unit)));
        bool even = true; for (int i = lo + 2; i <= hi; i++) even = even && r.stops[i] - r.stops[i - 1] == r.stops[1] - r.stops[0];
        if (even) v.set("step", JV::num_(r.stops[1] - r.stops[0]));
        else { JV st = JV::arr(); for (int i = lo; i <= hi; i++) st.a.push_back(JV::num_(r.stops[i])); v.set("allowed", st); }
        JV w = JV::arr(); for (auto& m : r.marks) if (!m.empty()) w.a.push_back(JV::str_(U(m))); if (!w.a.empty()) v.set("words", w);
        v.set("windows_default", JV::str_(U(r.text(r.def)))); if (r.rec >= 0) v.set("suggested", JV::str_(U(r.text(r.rec))));
        o.set("range", v);
    }
    if (withDesc) { std::wstring d = t.desc; if (d.size() > 220) d = d.substr(0, 217) + L"..."; o.set("about", JV::str_(U(d))); }
    if (const AiPick* p = g_ai.pickFor(t.idx)) o.set("ai_pick", JV::str_(U(g_ai.describe(*p))));
    return o;
}

static std::wstring powerPlanName() {
    GUID* p = nullptr; std::wstring out;
    if (PowerGetActiveScheme(nullptr, &p) == ERROR_SUCCESS && p) {
        DWORD sz = 0;
        if (PowerReadFriendlyName(nullptr, p, nullptr, nullptr, nullptr, &sz) == ERROR_SUCCESS && sz) {
            std::vector<BYTE> b(sz); if (PowerReadFriendlyName(nullptr, p, nullptr, nullptr, b.data(), &sz) == ERROR_SUCCESS) out = (wchar_t*)b.data();
        }
        LocalFree(p);
    }
    return out;
}

static std::string result(const JV& v) { return jdump(v); }
static std::string fail(bool& isErr, const std::string& s) { isErr = true; return s; }

static int resolveTweak(const JV& v) {
    std::string id = v.str();
    int i = g_cat.find(id);
    if (liveTweak(i)) return i;
    std::wstring w = W(id);
    for (auto& t : g_cat.tweaks) if (!t.gone && !_wcsicmp(t.name.c_str(), w.c_str())) return t.idx;
    return -1;
}

static std::string toolSelect(const JV& args, bool& isErr) {
    const JV& list = args["picks"];
    if (list.t != JV::Arr || list.a.empty()) return fail(isErr, "picks must be a non-empty array of {id, action, option?, value?, remove?, reason}");
    if (list.a.size() > 120) return fail(isErr, "at most 120 picks per call");
    JV ok = JV::arr(), bad = JV::arr();
    int added = 0;
    for (auto& it : list.a) {
        int ti = resolveTweak(it["id"]);
        auto reject = [&](const std::string& why) { JV o = JV::obj(); o.set("id", JV::str_(it["id"].str())); o.set("why", JV::str_(why)); bad.a.push_back(o); };
        if (ti < 0) { reject("unknown tweak id"); continue; }
        const Tweak& t = g_cat.tweaks[ti];
        if (!tweakVisible(t)) { std::wstring w; g_eng.requirementsMet(t, &w); reject("not available on this PC: " + U(w)); continue; }
        std::string act = it["action"].str("apply");
        AiPick p; p.tweak = ti; p.reason = W(it["reason"].str()); p.when = nowEpoch();
        if (p.reason.size() > 400) p.reason = p.reason.substr(0, 400);
        if (act == "switch_off" || act == "off" || act == "restore") {
            if (t.kind == TK_ACTION || t.kind == TK_PICK) { reject("this tweak cannot be switched off"); continue; }
            p.op = AO_OFF;
        } else if (t.kind == TK_TOGGLE) {
            p.op = AO_APPLY;
        } else if (t.kind == TK_CHOICE) {
            std::string k = it["option"].str();
            p.opt = k.empty() ? recOpt(t) : optIndex(t, k);
            if (p.opt < 0) { reject("this is a choice tweak, give option = one of its option keys"); continue; }
            p.op = AO_CHOOSE;
        } else if (t.kind == TK_RANGE) {
            if (t.pos < 0) { reject("this setting does not exist on this PC"); continue; }
            const JV& v = it["value"];
            p.value = v.t == JV::Num || v.t == JV::Str ? t.rg.parse(jsonText(v)) : t.rg.rec;
            if (p.value < 0) { reject("this is a slider, give value = a number inside its range"); continue; }
            p.op = AO_SET;
        } else if (t.kind == TK_PICK) {
            const JV& rm = it["remove"].t == JV::Arr ? it["remove"] : it["items"];
            for (auto& k : rm.a) { int x = optIndex(t, k.str()); if (x >= 0 && !t.picked[x]) p.items.push_back(x); }
            if (rm.a.empty()) for (size_t i = 0; i < t.opts.size(); i++) if (t.opts[i].rec && !t.picked[i]) p.items.push_back((int)i);
            if (p.items.empty()) { reject("nothing to remove: give remove = list of option keys that are not removed yet"); continue; }
            p.op = AO_PICK;
        } else {
            std::string k = it["option"].str();
            if (!t.opts.empty()) { p.opt = k.empty() ? recOpt(t) : optIndex(t, k); if (p.opt < 0) { reject("give option = one of its option keys"); continue; } }
            p.op = AO_RUN;
        }
        int existing = g_ai.pickIndex(ti);
        if (existing >= 0) g_ai.picks[existing] = p; else g_ai.picks.push_back(p);
        g_ai.focusOn(ti);
        added++;
        JV o = JV::obj(); o.set("id", JV::str_(t.id)); o.set("pick", JV::str_(U(g_ai.describe(p))));
        if (g_ai.satisfied(p)) o.set("status", JV::str_("already set on this PC, kept in the plan"));
        std::wstring why; if (!g_eng.requirementsMet(t, &why)) o.set("note", JV::str_(U(why)));
        if (t.risk >= 3) o.set("risk", JV::str_("advanced"));
        ok.a.push_back(o);
    }
    if (added) { g_ai.log("auto_awesome", L"The AI picked " + std::to_wstring(added) + L" tweak" + (added == 1 ? L"" : L"s")); g_ai.save(); }
    JV r = JV::obj();
    r.set("selected", ok);
    if (!bad.a.empty()) r.set("rejected", bad);
    r.set("plan_size", JV::num_((double)g_ai.picks.size()));
    r.set("note", JV::str_("Nothing was applied. The user reviews the picks on the AI page of cr1mix app and presses Apply there."));
    return result(r);
}

static std::string toolPreset(const JV& args, bool& isErr) {
    if (g_eng.running || g_eng.detecting) return fail(isErr, "cr1mix app is busy applying changes. Try again in a few seconds.");
    if (g_ai.presets.size() >= 24) return fail(isErr, "there are already 24 AI presets. Delete one with delete_custom_preset first.");
    AiPreset p;
    int bi = resolveTweak(args["base"]);
    if (bi < 0) return fail(isErr, "unknown base tweak id");
    const Tweak& b = g_cat.tweaks[bi];
    if (!g_eng.hardwareFits(b)) return fail(isErr, "the base tweak is not available on this PC");
    p.base = b.id; p.option = args["option"].str();
    p.name = W(args["name"].str()); if (p.name.size() > 60) p.name = p.name.substr(0, 60);
    p.reason = W(args["reason"].str()); if (p.reason.size() > 500) p.reason = p.reason.substr(0, 500);
    for (auto& s : args["skip_lines"].a) { int i = (int)s.num(-1); if (i >= 0) p.skip.push_back(i); }
    for (auto& s : args["nvidia"].a) {
        const NvSet* ns = nvFind(s["setting"].str());
        if (!ns) return fail(isErr, "unknown NVIDIA setting " + s["setting"].str() + ". Use the keys from nvidia_get_settings.");
        const JV& v = s["value"];
        bool found = false; unsigned val = 0;
        if (v.t == JV::Str) for (auto& x : ns->vals) if (v.s == x.name) { val = x.v; found = true; }
        if (!found && ns->hi && (v.t == JV::Num || v.t == JV::Str)) {
            double n = v.t == JV::Num ? v.n : atof(v.s.c_str());
            if (n >= ns->lo && n <= ns->hi) { val = (unsigned)n; found = true; }
        }
        if (!found) return fail(isErr, std::string("value not allowed for ") + ns->key + ". Use one of the values from nvidia_get_settings.");
        p.nv.erase(std::remove_if(p.nv.begin(), p.nv.end(), [&](auto& kv) { return kv.first == ns->id; }), p.nv.end());
        p.nv.push_back({ ns->id, val });
    }
    int replace = -1;
    if (!p.name.empty()) for (size_t i = 0; i < g_ai.presets.size(); i++) {
        int ti = g_cat.find(g_ai.presets[i].id);
        if (g_ai.presets[i].base == p.base && liveTweak(ti) && g_cat.tweaks[ti].name == p.name && !g_eng.journaled(g_cat.tweaks[ti])) replace = (int)i;
    }
    if (replace >= 0) p.id = g_ai.presets[replace].id;
    else { int n = 1; do { p.id = "ai." + b.id + "." + std::to_string(n++); } while (g_cat.find(p.id) >= 0); }
    p.when = nowEpoch();
    Tweak t; std::wstring err;
    if (!buildPreset(p, t, err)) return fail(isErr, U(err));
    int idx;
    if (replace >= 0) {
        idx = g_cat.find(p.id);
        Tweak& cur = g_cat.tweaks[idx];
        int keepIdx = cur.idx; t.idx = keepIdx; cur = std::move(t);
        g_ai.presets[replace] = p;
    } else {
        idx = g_cat.addPreset(std::move(t));
        if (idx < 0) return fail(isErr, "no room for more presets. Restart cr1mix app and try again.");
        g_ai.presets.push_back(p);
    }
    const Tweak& nt = g_cat.tweaks[idx];
    g_ai.log("auto_awesome", (replace >= 0 ? L"The AI updated the preset " : L"The AI made the preset ") + nt.name);
    bool sel = args["select"].boolean(true);
    if (sel) {
        AiPick pk; pk.tweak = idx; pk.op = AO_APPLY; pk.reason = p.reason; pk.when = nowEpoch();
        int ex = g_ai.pickIndex(idx); if (ex >= 0) g_ai.picks[ex] = pk; else g_ai.picks.push_back(pk);
        for (size_t i = 0; i < g_ai.picks.size(); i++) if (g_ai.picks[i].tweak == bi && g_ai.picks[i].op != AO_OFF) { g_ai.picks.erase(g_ai.picks.begin() + i); break; }
    }
    g_ai.focusOn(idx);
    g_ai.save();
    JV r = JV::obj();
    r.set("id", JV::str_(nt.id)); r.set("name", JV::str_(U(nt.name)));
    JV ch = JV::arr(); for (auto& n : nt.aiNotes) ch.a.push_back(JV::str_(U(n))); r.set("changes", ch);
    r.set("selected", JV::bool_(sel));
    r.set("note", JV::str_("The preset shows up next to the original tweak with an AI mark. Nothing was applied."));
    return result(r);
}

static std::string callTool(const std::string& name, const JV& args, bool& isErr) {
    if (name == "get_pc_info") {
        JV pc = JV::obj();
        pc.set("cpu", JV::str_(U(S.cpuName)));
        pc.set("cores", JV::num_(S.cores)); pc.set("threads", JV::num_(S.threads));
        pc.set("ram_gb", JV::num_(std::round(S.ramTotalGB * 10) / 10));
        pc.set("gpu", JV::str_(U(S.gpuName)));
        if (S.vramTotalGB > 0) pc.set("vram_gb", JV::num_(std::round(S.vramTotalGB * 10) / 10));
        pc.set("gpu_vendor", JV::str_(g_eng.mc.nvidia ? "nvidia" : g_eng.mc.amd ? "amd" : "other"));
        pc.set("form_factor", JV::str_(g_eng.mc.laptop ? "laptop" : "desktop"));
        if (g_eng.mc.vm) pc.set("virtual_machine", JV::bool_(true));
        pc.set("windows", JV::str_(U(S.osName + L" " + S.osVer)));
        pc.set("windows_build", JV::num_(g_eng.mc.build));
        pc.set("system_disk_free_gb", JV::num_(std::round(S.diskFreeGB)));
        pc.set("power_plan", JV::str_(U(powerPlanName())));
        pc.set("cpu_load_pct", JV::num_(std::round(S.cpu))); pc.set("ram_used_pct", JV::num_(std::round(S.ram)));
        {
            RegPath nt = regParse(L"HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");
            std::wstring ed = regString(nt, L"EditionID"); if (!ed.empty()) pc.set("windows_edition", JV::str_(U(ed)));
            DWORD sb = regDword(regParse(L"HKLM\\SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State"), L"UEFISecureBootEnabled", 2);
            if (sb != 2) pc.set("secure_boot", JV::bool_(sb == 1));
            SYSTEM_POWER_STATUS ps{};
            if (GetSystemPowerStatus(&ps)) {
                bool batt = !(ps.BatteryFlag & 128) && ps.BatteryFlag != 255;
                pc.set("power_source", JV::str_(ps.ACLineStatus == 1 ? "plugged in" : ps.ACLineStatus == 0 ? "battery" : "unknown"));
                if (batt && ps.BatteryLifePercent <= 100) pc.set("battery_pct", JV::num_(ps.BatteryLifePercent));
            }
            JV disp = JV::arr();
            DISPLAY_DEVICEW dd{}; dd.cb = sizeof(dd);
            for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++, dd.cb = sizeof(dd)) {
                if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
                DEVMODEW cur{}; cur.dmSize = sizeof(cur);
                if (!EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &cur)) continue;
                DWORD best = cur.dmDisplayFrequency;
                DEVMODEW m{}; m.dmSize = sizeof(m);
                for (DWORD k = 0; EnumDisplaySettingsW(dd.DeviceName, k, &m) && k < 4000; k++, m.dmSize = sizeof(m))
                    if (m.dmPelsWidth == cur.dmPelsWidth && m.dmPelsHeight == cur.dmPelsHeight && m.dmDisplayFrequency > best) best = m.dmDisplayFrequency;
                JV d = JV::obj();
                d.set("resolution", JV::str_(std::to_string(cur.dmPelsWidth) + "x" + std::to_string(cur.dmPelsHeight)));
                d.set("refresh_hz", JV::num_(cur.dmDisplayFrequency));
                if (best > cur.dmDisplayFrequency) d.set("max_refresh_hz", JV::num_(best));
                if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) d.set("primary", JV::bool_(true));
                disp.a.push_back(d);
            }
            if (!disp.a.empty()) pc.set("displays", disp);
        }
        {
            g_sens.readGpuNow();
            Sensors Z; g_sens.snapshot(Z);
            JV live = JV::obj();
            auto cause = [](int c) { return c == CAUSE_HEAT ? "heat" : c == CAUSE_POWER ? "power limit" : c == CAUSE_BATTERY ? "battery" : "none"; };
            if (Z.cpuKnown) {
                live.set("cpu_speed_limit_pct", JV::num_(std::round(Z.cpuLimit)));
                live.set("cpu_limited_by", JV::str_(cause(Z.cpuCause)));
                live.set("cpu_limited_seconds_of_last", JV::str_(std::to_string(Z.cpuLimitedSec) + " of " + std::to_string(Z.samples)));
            }
            if (Z.gpuOk) {
                live.set("gpu_temp_c", JV::num_(std::round(Z.gpuTemp)));
                if (Z.gpuTempMax > 0) live.set("gpu_max_temp_c", JV::num_(std::round(Z.gpuTempMax)));
                if (Z.gpuWatts > 0) live.set("gpu_power_w", JV::num_(std::round(Z.gpuWatts)));
                if (Z.gpuWattsMax > 0) live.set("gpu_power_limit_w", JV::num_(std::round(Z.gpuWattsMax)));
                if (Z.gpuMhz > 0) live.set("gpu_clock_mhz", JV::num_(Z.gpuMhz));
                if (Z.gpuMaxMhz > 0) live.set("gpu_max_clock_mhz", JV::num_(Z.gpuMaxMhz));
                live.set("gpu_limited_by", JV::str_(cause(Z.gpuCause)));
            }
            typedef LONG(NTAPI* QTR)(PULONG, PULONG, PULONG);
            auto qtr = (QTR)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryTimerResolution");
            ULONG lo = 0, hi = 0, cur = 0;
            if (qtr && qtr(&lo, &hi, &cur) >= 0) live.set("timer_resolution_ms", JV::num_(std::round(cur / 100.0) / 100.0));
            live.set("note", JV::str_("Read just now, at whatever the PC is doing. A heat limit means better cooling or a lower power plan helps more than tweaks; a power limit while gaming is normal for GPUs."));
            pc.set("live", live);
            JV st = JV::arr();
            for (auto& a : startupApps()) {
                JV o = JV::obj(); o.set("name", JV::str_(U(a.name))); o.set("on", JV::bool_(a.enabled));
                if (!a.publisher.empty()) o.set("publisher", JV::str_(U(a.publisher)));
                st.a.push_back(o);
            }
            pc.set("startup_apps", st);
        }
        JV cats = JV::arr();
        for (auto& tb : g_cat.tabs) { int total = 0, on = appliedCount(tb, &total); JV c = JV::obj(); c.set("id", JV::str_(tb.id)); c.set("name", JV::str_(U(tb.title))); c.set("applied", JV::num_(on)); c.set("total", JV::num_(total)); cats.a.push_back(c); }
        JV r = JV::obj();
        r.set("pc", pc);
        r.set("app", JV::str_(U(L"cr1mix app " CR1MIX_VERSION)));
        r.set("restore_point_before_changes", JV::bool_(app.pf.restorePoint));
        if (app.pf.lastRestore > 0) r.set("last_restore_point_days_ago", JV::num_((double)std::max(0LL, ((long long)time(nullptr) - app.pf.lastRestore) / 86400)));
        r.set("outside_the_tweak_list", JV::str_("Restore points and registry backups are on the Home page of cr1mix app; the Auto switch there makes a restore point before every change. Suggest it to the user before a big batch. A display running below its max_refresh_hz is set in Windows display settings, not by a tweak. startup_apps are switched one by one by the user under Apps > Startup apps in cr1mix app; you can name the ones worth turning off but not select them."));
        r.set("categories", cats);
        r.set("ai_plan", JV::str_(std::to_string(g_ai.picks.size()) + " picks, " + std::to_string(g_ai.presets.size()) + " presets"));
        r.set("rules", JV::str_("You can only read and select. Ask the user about their needs before selecting. The user applies the picks in cr1mix app."));
        return result(r);
    }
    if (name == "list_categories") {
        JV a = JV::arr();
        for (auto& tb : g_cat.tabs) {
            JV c = JV::obj(); c.set("id", JV::str_(tb.id)); c.set("name", JV::str_(U(tb.title)));
            int total = 0, on = appliedCount(tb, &total); c.set("applied", JV::num_(on)); c.set("total", JV::num_(total));
            JV subs = JV::arr();
            for (auto& s : tb.subs) { int n = 0; for (int i : s.tweaks) n += tweakVisible(g_cat.tweaks[i]); if (n) subs.a.push_back(JV::str_(U(s.title) + " (" + std::to_string(n) + ")")); }
            c.set("sections", subs);
            a.a.push_back(c);
        }
        return result(a);
    }
    if (name == "list_tweaks") {
        std::string cat = args["category"].str(); std::wstring q = W(args["search"].str());
        if (!cat.empty() && g_cat.tabIndex(cat) < 0) {
            for (auto& tb : g_cat.tabs) if (!_wcsicmp(tb.title.c_str(), W(cat).c_str())) cat = tb.id;
            if (g_cat.tabIndex(cat) < 0) return fail(isErr, "unknown category. Use an id from list_categories.");
        }
        bool desc = !cat.empty() || !q.empty();
        JV a = JV::arr();
        for (auto& tb : g_cat.tabs) {
            if (!cat.empty() && tb.id != cat) continue;
            for (auto& s : tb.subs) for (int i : s.tweaks) {
                const Tweak& t = g_cat.tweaks[i];
                if (!tweakVisible(t)) continue;
                if (!q.empty() && !icontains(t.name, q) && !icontains(t.desc, q) && !icontains(W(t.id), q)) continue;
                JV o = tweakBrief(t, desc); o.set("section", JV::str_(U(s.title))); a.a.push_back(o);
            }
        }
        JV r = JV::obj(); r.set("count", JV::num_((double)a.a.size())); r.set("tweaks", a);
        if (!desc) r.set("tip", JV::str_("Pass category to get a short description of each tweak."));
        return result(r);
    }
    if (name == "get_tweak" || name == "show_tweak") {
        int ti = resolveTweak(args["id"]);
        if (ti < 0) return fail(isErr, "unknown tweak id");
        const Tweak& t = g_cat.tweaks[ti];
        if (name == "show_tweak") { g_ai.focusOn(ti); return "Showing " + U(t.name) + " in cr1mix app."; }
        JV o = tweakBrief(t, false);
        o.set("description", JV::str_(U(t.desc)));
        if (const Tab* tb = g_cat.tab(t.tab)) for (auto& s : tb->subs) if (s.id == t.sub) o.set("section", JV::str_(U(s.title)));
        int opt = -1;
        if (t.kind == TK_CHOICE || (t.kind == TK_ACTION && !t.opts.empty())) { opt = optIndex(t, args["option"].str()); if (opt < 0) opt = t.state >= 0 ? t.state : recOpt(t); }
        std::vector<Act> ranged; if (t.kind == TK_RANGE) { int at = args["value"].t == JV::Num || args["value"].t == JV::Str ? t.rg.parse(jsonText(args["value"])) : t.pos; ranged = rangeActs(t, at < 0 ? t.rg.def : at); }
        std::vector<const Act*> acts;
        if (t.kind == TK_CHOICE && opt >= 0) for (auto& a : t.opts[opt].acts) acts.push_back(&a);
        else if (t.kind == TK_PICK) for (auto& x : t.opts) for (auto& a : x.acts) acts.push_back(&a);
        else if (t.kind == TK_RANGE) for (auto& a : ranged) acts.push_back(&a);
        else { for (auto& a : t.on) acts.push_back(&a); if (t.kind == TK_ACTION && opt >= 0) for (auto& a : t.opts[opt].acts) acts.push_back(&a); }
        JV ch = JV::arr();
        for (size_t i = 0; i < acts.size() && i < 90; i++) { std::wstring d = describeAct(*acts[i]); if (!d.empty()) ch.a.push_back(JV::str_(std::to_string(i) + ": " + U(d))); }
        if (acts.size() > 90) ch.a.push_back(JV::str_("... " + std::to_string(acts.size() - 90) + " more"));
        o.set(t.kind == TK_CHOICE ? "changes_for_option" : "changes", ch);
        if (opt >= 0) o.set("shown_option", JV::str_(t.opts[opt].key));
        if (t.aiBase >= 0) { JV n = JV::arr(); for (auto& x : t.aiNotes) n.a.push_back(JV::str_(U(x))); o.set("ai_changes", n); }
        auto ps = g_ai.presetsOf(ti);
        if (!ps.empty()) { JV a = JV::arr(); for (int p : ps) a.a.push_back(JV::str_(g_cat.tweaks[p].id)); o.set("ai_presets", a); }
        o.set("undo", JV::str_(t.kind == TK_ACTION ? "runs once, not undone automatically" : t.kind == TK_PICK ? "removed apps can be reinstalled from the Microsoft Store" : "previous values are saved and restored when switched off"));
        return result(o);
    }
    if (name == "select_tweaks") return toolSelect(args, isErr);
    if (name == "deselect_tweaks") {
        int n = 0;
        if (args["all"].boolean(false)) { n = (int)g_ai.picks.size(); g_ai.clearPicks(); }
        for (auto& v : args["ids"].a) { int ti = resolveTweak(v); if (ti >= 0 && g_ai.pickIndex(ti) >= 0) { g_ai.removePick(ti); n++; } }
        if (n) { g_ai.log("remove", L"The AI removed " + std::to_wstring(n) + L" pick" + (n == 1 ? L"" : L"s")); g_ai.save(); }
        return "Removed " + std::to_string(n) + " picks. " + std::to_string(g_ai.picks.size()) + " left.";
    }
    if (name == "get_ai_plan") {
        JV r = JV::obj(), a = JV::arr();
        for (auto& p : g_ai.picks) {
            if (!liveTweak(p.tweak)) continue;
            const Tweak& t = g_cat.tweaks[p.tweak];
            JV o = JV::obj(); o.set("id", JV::str_(t.id)); o.set("name", JV::str_(U(t.name))); o.set("pick", JV::str_(U(g_ai.describe(p))));
            o.set("reason", JV::str_(U(p.reason))); o.set("selected_for_apply", JV::bool_(p.sel));
            if (g_ai.satisfied(p)) o.set("status", JV::str_("already set"));
            a.a.push_back(o);
        }
        r.set("picks", a);
        JV pr = JV::arr();
        for (auto& p : g_ai.presets) {
            int ti = g_cat.find(p.id); if (!liveTweak(ti)) continue;
            const Tweak& t = g_cat.tweaks[ti];
            JV o = JV::obj(); o.set("id", JV::str_(t.id)); o.set("name", JV::str_(U(t.name))); o.set("base", JV::str_(p.base)); o.set("applied", JV::bool_(g_eng.journaled(t)));
            JV n = JV::arr(); for (auto& x : t.aiNotes) n.a.push_back(JV::str_(U(x))); o.set("changes", n);
            pr.a.push_back(o);
        }
        r.set("presets", pr);
        return result(r);
    }
    if (name == "clear_ai_plan") { size_t n = g_ai.picks.size(); g_ai.clearPicks(); return "Cleared " + std::to_string(n) + " picks. Presets were kept."; }
    if (name == "nvidia_get_settings") {
        if (!g_eng.mc.nvidia) return fail(isErr, "This PC has no NVIDIA GPU.");
        std::vector<unsigned> ids; for (auto& s : nvTable()) ids.push_back(s.id);
        std::vector<std::pair<int, unsigned>> cur;
        bool read = nvReadGlobal(ids, cur);
        int base = g_cat.find("gpu.nvprofile");
        JV a = JV::arr();
        for (size_t i = 0; i < nvTable().size(); i++) {
            const NvSet& s = nvTable()[i];
            JV o = JV::obj(); o.set("setting", JV::str_(s.key)); o.set("name", JV::str_(U(s.label)));
            if (read && i < cur.size()) o.set("current", JV::str_(cur[i].first == 0 ? std::string("driver default") : nvValueName(s, cur[i].second)));
            JV vals = JV::arr(); for (auto& x : s.vals) vals.a.push_back(JV::str_(x.name));
            if (s.hi) vals.a.push_back(JV::str_("a number from " + std::to_string(s.lo) + " to " + std::to_string(s.hi)));
            o.set("values", vals);
            if (base >= 0) {
                const Tweak& b = g_cat.tweaks[base];
                for (auto& x : b.opts) { if (x.hidden) continue; for (auto& act : x.acts) if (act.v == V_NVDRS && (unsigned)act.n == s.id) o.set("cr1mix_" + x.key, JV::str_(nvValueName(s, (unsigned)wcstoul(act.b.c_str(), nullptr, 0)))); }
            }
            a.a.push_back(o);
        }
        JV r = JV::obj(); r.set("gpu", JV::str_(U(S.gpuName))); r.set("settings", a);
        r.set("how_to_change", JV::str_("Call create_custom_preset with base \"gpu.nvprofile\", option \"desktop\" or \"laptop\", and nvidia = [{setting, value}]. Settings you do not list keep the cr1mix values."));
        if (!read) r.set("note", JV::str_("The current driver values could not be read."));
        return result(r);
    }
    if (name == "create_custom_preset") return toolPreset(args, isErr);
    if (name == "open_ai_page") {
        g_ai.focusQ.clear(); g_ai.focus = -1;
        app.go(P_AI);
        g_ai.showPicks = true;
        if (IsIconic(app.hwnd)) ShowWindow(app.hwnd, SW_RESTORE);
        int pending = 0; for (auto& p : g_ai.picks) if (liveTweak(p.tweak) && !g_ai.satisfied(p)) pending++;
        return "The AI page is open in cr1mix app with " + std::to_string(pending) + " picks to review. Tell the user to check them and press Apply there.";
    }
    if (name == "delete_custom_preset") {
        int ti = resolveTweak(args["id"]); std::wstring err;
        if (ti < 0) return fail(isErr, "unknown preset id");
        if (!g_ai.deletePreset(ti, err)) return fail(isErr, U(err));
        return "Deleted.";
    }
    return fail(isErr, "unknown tool " + name);
}

static const char* kTools = R"JSON([
{"name":"get_pc_info","description":"Hardware, Windows version, power plan, live GPU temperature and CPU/GPU throttling, startup apps and how many tweaks are applied in each category. Call this first.","inputSchema":{"type":"object","properties":{}}},
{"name":"list_categories","description":"The tweak categories (CPU, GPU, Network, Privacy, ...) with their sections and applied counts.","inputSchema":{"type":"object","properties":{}}},
{"name":"list_tweaks","description":"Tweaks available on this PC with id, type, current state, risk, options and slider ranges. Filter by category id and/or a search word. With a category you also get a short description.","inputSchema":{"type":"object","properties":{"category":{"type":"string","description":"Category id from list_categories, for example cpu or gpu"},"search":{"type":"string","description":"Word to look for in names and descriptions"}}}},
{"name":"get_tweak","description":"Full details of one tweak: description, options and the exact list of changes it makes (numbered lines, used by create_custom_preset skip_lines).","inputSchema":{"type":"object","properties":{"id":{"type":"string"},"option":{"type":"string","description":"For choice tweaks: which option's changes to show"},"value":{"type":["number","string"],"description":"For sliders: which value's changes to show"}},"required":["id"]}},
{"name":"select_tweaks","description":"Select tweaks for the user. Nothing is applied: cr1mix app jumps to each tweak, marks it with the AI colour and adds it to the AI plan, where the user reviews and applies it. Give a short reason for every pick.","inputSchema":{"type":"object","properties":{"picks":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"action":{"type":"string","enum":["apply","switch_off","remove","run"],"description":"apply = switch on / set option / run; switch_off = undo; remove = remove apps (remove_apps tweaks)"},"option":{"type":"string","description":"Option key for choice and one-time tweaks"},"value":{"type":["number","string"],"description":"For slider tweaks: the value to set, inside the range from list_tweaks. One of its words (for example Never) also works"},"remove":{"type":"array","items":{"type":"string"},"description":"Option keys of the app groups to remove (remove_apps tweaks)"},"reason":{"type":"string","description":"One sentence the user sees next to the pick"}},"required":["id","reason"]}}},"required":["picks"]}},
{"name":"deselect_tweaks","description":"Remove picks from the AI plan.","inputSchema":{"type":"object","properties":{"ids":{"type":"array","items":{"type":"string"}},"all":{"type":"boolean"}}}},
{"name":"get_ai_plan","description":"What is currently in the AI plan: picks with reasons and the custom presets.","inputSchema":{"type":"object","properties":{}}},
{"name":"clear_ai_plan","description":"Remove every pick from the AI plan (custom presets are kept).","inputSchema":{"type":"object","properties":{}}},
{"name":"show_tweak","description":"Scroll cr1mix app to a tweak and highlight it, without selecting it. Use it when you explain something to the user.","inputSchema":{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}},
{"name":"nvidia_get_settings","description":"NVIDIA driver 3D settings you can tune: current global values, allowed values and what the cr1mix desktop and laptop profiles use.","inputSchema":{"type":"object","properties":{}}},
{"name":"create_custom_preset","description":"Make a custom version of a tweak. It appears as a new AI toggle next to the original, and is selected in the AI plan. You can leave out lines of the original (skip_lines from get_tweak) and, for the NVIDIA profile (base gpu.nvprofile), change driver settings. Using the same name again updates the preset.","inputSchema":{"type":"object","properties":{"base":{"type":"string","description":"Id of the tweak to start from"},"option":{"type":"string","description":"For choice tweaks: the option to start from, for example desktop or laptop"},"name":{"type":"string","description":"Short name shown in the app"},"reason":{"type":"string","description":"Why this preset fits the user, shown in the app"},"skip_lines":{"type":"array","items":{"type":"integer"},"description":"Line numbers from get_tweak to leave out"},"nvidia":{"type":"array","items":{"type":"object","properties":{"setting":{"type":"string"},"value":{"type":["string","number"]}},"required":["setting","value"]}},"select":{"type":"boolean","description":"Add it to the AI plan (default true)"}},"required":["base","name","reason"]}},
{"name":"open_ai_page","description":"Open the AI page in cr1mix app, where the user reviews your picks and presets and applies them. Call it when you are done selecting.","inputSchema":{"type":"object","properties":{}}},
{"name":"delete_custom_preset","description":"Delete a custom preset the AI made (only when it is not applied).","inputSchema":{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}}
])JSON";

struct AiReq { std::string tool; JV args; std::string client; std::promise<std::pair<std::string, bool>> done; };
static std::mutex s_qmx;
static std::deque<AiReq*> s_q;

void Ai::processRequests() {
    for (;;) {
        AiReq* r = nullptr;
        { std::lock_guard<std::mutex> lk(s_qmx); if (s_q.empty()) return; r = s_q.front(); s_q.pop_front(); }
        if (!r->client.empty()) {
            std::wstring c = W(r->client); if (c.size() > 48) c = c.substr(0, 48);
            if (c != clientName) { clientName = c; log("link", L"Connected to " + c); save(); }
        }
        lastCall = nowEpoch();
        if (r->tool == "__hello") { r->done.set_value({ "ok", false }); continue; }
        bool isErr = false;
        std::string text = callTool(r->tool, r->args, isErr);
        r->done.set_value({ text, isErr });
    }
}

static bool readLine(HANDLE h, std::string& buf, std::string& line) {
    for (;;) {
        size_t nl = buf.find('\n');
        if (nl != std::string::npos) { line = buf.substr(0, nl); buf.erase(0, nl + 1); if (!line.empty() && line.back() == '\r') line.pop_back(); return true; }
        if (buf.size() > (8u << 20)) return false;
        char tmp[16384]; DWORD n = 0;
        if (!ReadFile(h, tmp, sizeof(tmp), &n, nullptr) || n == 0) return false;
        buf.append(tmp, n);
    }
}
static bool writeAll(HANDLE h, const std::string& s) {
    size_t off = 0;
    while (off < s.size()) { DWORD n = 0; if (!WriteFile(h, s.data() + off, (DWORD)std::min<size_t>(s.size() - off, 65536), &n, nullptr) || !n) return false; off += n; }
    return true;
}

static void clientLoop(HANDLE h) {
    g_ai.clients++;
    std::string buf, line;
    while (readLine(h, buf, line)) {
        if (line.empty()) continue;
        bool ok = false; JV m = jparse(line, &ok);
        std::string text; bool isErr = true;
        if (!ok || m.t != JV::Obj) text = "bad request";
        else {
            auto* r = new AiReq();
            r->tool = m["tool"].str(); r->args = m["args"]; r->client = m["client"].str();
            auto fut = r->done.get_future();
            { std::lock_guard<std::mutex> lk(s_qmx); s_q.push_back(r); }
            PostMessageW(app.hwnd, WM_AI_REQUEST, 0, 0);
            if (fut.wait_for(std::chrono::seconds(90)) == std::future_status::ready) { auto res = fut.get(); text = res.first; isErr = res.second; delete r; }
            else { text = "cr1mix app did not answer in time"; std::lock_guard<std::mutex> lk(s_qmx); s_q.erase(std::remove(s_q.begin(), s_q.end(), r), s_q.end()); }
        }
        JV out = JV::obj(); out.set("text", JV::str_(text)); out.set("isError", JV::bool_(isErr));
        if (!writeAll(h, jdump(out) + "\n")) break;
    }
    FlushFileBuffers(h); DisconnectNamedPipe(h); CloseHandle(h);
    g_ai.clients--;
}

static std::wstring pipeSddl() {
    std::wstring sd = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        BYTE buf[512]; DWORD n = 0;
        if (GetTokenInformation(tok, TokenUser, buf, sizeof(buf), &n)) {
            LPWSTR s = nullptr;
            if (ConvertSidToStringSidW(((TOKEN_USER*)buf)->User.Sid, &s)) { sd += L"(A;;GRGW;;;" + std::wstring(s) + L")"; LocalFree(s); }
        }
        DWORD need = 0; GetTokenInformation(tok, TokenGroups, nullptr, 0, &need);
        std::vector<BYTE> gb(need ? need : 1);
        if (need && GetTokenInformation(tok, TokenGroups, gb.data(), need, &need)) {
            auto* tg = (TOKEN_GROUPS*)gb.data();
            for (DWORD i = 0; i < tg->GroupCount; i++) if ((tg->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID) {
                LPWSTR s = nullptr; if (ConvertSidToStringSidW(tg->Groups[i].Sid, &s)) { sd += L"(A;;GRGW;;;" + std::wstring(s) + L")"; LocalFree(s); }
            }
        }
        CloseHandle(tok);
    }
    return sd + L"S:(ML;;NW;;;ME)";
}

void Ai::startServer() {
    std::thread([this] {
        std::wstring name = pipeName(), sddl = pipeSddl();
        PSECURITY_DESCRIPTOR psd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &psd, nullptr)) { server = -1; return; }
        SECURITY_ATTRIBUTES sa{ sizeof(sa), psd, FALSE };
        bool first = true;
        for (;;) {
            HANDLE h = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, &sa);
            if (h == INVALID_HANDLE_VALUE) { if (first) { server = -1; LocalFree(psd); return; } Sleep(500); continue; }
            first = false; server = 1;
            if (!ConnectNamedPipe(h, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(h); continue; }
            std::thread(clientLoop, h).detach();
        }
    }).detach();
}

static const char* kProtocols[] = { "2025-06-18", "2025-03-26", "2024-11-05" };

struct Bridge {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::string client = "an AI app", buf;
    double lastLaunch = -1000;
    bool connect(bool launch) {
        if (pipe != INVALID_HANDLE_VALUE) return true;
        std::wstring name = pipeName();
        for (int attempt = 0; attempt < 240; attempt++) {
            HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) { pipe = h; hello(); return true; }
            DWORD e = GetLastError();
            if (e == ERROR_PIPE_BUSY) { WaitNamedPipeW(name.c_str(), 2000); continue; }
            if (!launch) return false;
            if (attempt == 0 && nowSec() - lastLaunch > 120) {
                lastLaunch = nowSec();
                std::wstring exe = selfPath(), dir = exe.substr(0, exe.find_last_of(L'\\'));
                if ((INT_PTR)ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL) <= 32) return false;
            } else if (attempt == 0) return false;
            Sleep(500);
        }
        return false;
    }
    void close() { if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe); pipe = INVALID_HANDLE_VALUE; buf.clear(); }
    bool send(const JV& req, JV& reply) {
        if (!writeAll(pipe, jdump(req) + "\n")) return false;
        std::string line;
        if (!readLine(pipe, buf, line)) return false;
        bool ok = false; reply = jparse(line, &ok);
        return ok;
    }
    void hello() { JV r = JV::obj(); r.set("tool", JV::str_("__hello")); r.set("client", JV::str_(client)); JV rep; if (!send(r, rep)) close(); }
    std::pair<std::string, bool> call(const std::string& tool, const JV& args) {
        for (int round = 0; round < 2; round++) {
            if (!connect(true)) return { "cr1mix app is not open. Ask the user to open cr1mix app (Windows asks for administrator permission), then try again.", true };
            JV req = JV::obj(); req.set("tool", JV::str_(tool)); req.set("args", args); req.set("client", JV::str_(client));
            JV rep;
            if (send(req, rep)) return { rep["text"].str(), rep["isError"].boolean(false) };
            close();
        }
        return { "Lost the connection to cr1mix app. Ask the user to open it and try again.", true };
    }
};

static void respond(HANDLE out, const JV& id, const JV& result) {
    JV m = JV::obj(); m.set("jsonrpc", JV::str_("2.0")); m.set("id", id); m.set("result", result);
    writeAll(out, jdump(m) + "\n");
}
static void respondErr(HANDLE out, const JV& id, int code, const std::string& msg) {
    JV m = JV::obj(); m.set("jsonrpc", JV::str_("2.0")); m.set("id", id);
    JV e = JV::obj(); e.set("code", JV::num_(code)); e.set("message", JV::str_(msg)); m.set("error", e);
    writeAll(out, jdump(m) + "\n");
}

int runMcpBridge() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!in || in == INVALID_HANDLE_VALUE || !out || out == INVALID_HANDLE_VALUE) return 1;
    Bridge br;
    bool ok = false;
    JV tools = jparse(kTools, &ok);
    std::string buf, line;
    while (readLine(in, buf, line)) {
        if (line.empty()) continue;
        JV m = jparse(line, &ok);
        if (!ok || m.t != JV::Obj) { JV nil; respondErr(out, nil, -32700, "Parse error"); continue; }
        std::string method = m["method"].str();
        bool hasId = m.has("id");
        const JV& id = m["id"];
        if (!hasId) continue;
        const JV& params = m["params"];
        if (method == "initialize") {
            std::string want = params["protocolVersion"].str(), use = kProtocols[0];
            for (auto p : kProtocols) if (want == p) use = p;
            std::string cn = params["clientInfo"]["name"].str();
            if (!cn.empty()) br.client = cn;
            JV r = JV::obj();
            r.set("protocolVersion", JV::str_(use));
            JV caps = JV::obj(); caps.set("tools", JV::obj()); caps.set("prompts", JV::obj()); r.set("capabilities", caps);
            JV si = JV::obj(); si.set("name", JV::str_("cr1mix-app")); si.set("title", JV::str_("cr1mix app")); si.set("version", JV::str_(U(CR1MIX_VERSION))); r.set("serverInfo", si);
            r.set("instructions", JV::str_("cr1mix app is a Windows tweaking utility. These tools read the PC and let you select tweaks and make custom presets. "
                "You cannot apply anything: the user reviews your picks on the AI page of cr1mix app and applies them there. Ask the user how they use the PC before you select."));
            respond(out, id, r);
            br.connect(false);
        } else if (method == "ping") respond(out, id, JV::obj());
        else if (method == "tools/list") { JV r = JV::obj(); r.set("tools", tools); respond(out, id, r); }
        else if (method == "prompts/list") {
            JV p = JV::obj(); p.set("name", JV::str_("optimize_pc")); p.set("title", JV::str_("Optimize my PC")); p.set("description", JV::str_("Ask a few questions, then pick the best cr1mix tweaks for this PC"));
            JV arg = JV::obj(); arg.set("name", JV::str_("goal")); arg.set("description", JV::str_("performance, balanced, latency or battery")); arg.set("required", JV::bool_(false));
            JV args = JV::arr(); args.a.push_back(arg); p.set("arguments", args);
            JV list = JV::arr(); list.a.push_back(p);
            JV r = JV::obj(); r.set("prompts", list); respond(out, id, r);
        } else if (method == "prompts/get") {
            if (params["name"].str() != "optimize_pc") { respondErr(out, id, -32602, "Unknown prompt"); continue; }
            std::string gw = params["arguments"]["goal"].str();
            int gl = gw.find("bal") == 0 ? 1 : gw.find("lat") == 0 ? 2 : gw.find("bat") == 0 || gw.find("quiet") == 0 ? 3 : 0;
            JV msg = JV::obj(); msg.set("role", JV::str_("user"));
            JV c = JV::obj(); c.set("type", JV::str_("text")); c.set("text", JV::str_(U(g_ai.prompt(gl)))); msg.set("content", c);
            JV msgs = JV::arr(); msgs.a.push_back(msg);
            JV r = JV::obj(); r.set("description", JV::str_("Optimize this PC with cr1mix app")); r.set("messages", msgs); respond(out, id, r);
        } else if (method == "tools/call") {
            std::string name = params["name"].str();
            bool known = false; for (auto& t : tools.a) if (t["name"].str() == name) known = true;
            if (!known) { respondErr(out, id, -32602, "Unknown tool: " + name); continue; }
            JV args = params["arguments"]; if (args.t != JV::Obj) args = JV::obj();
            auto res = br.call(name, args);
            JV c = JV::obj(); c.set("type", JV::str_("text")); c.set("text", JV::str_(res.first));
            JV content = JV::arr(); content.a.push_back(c);
            JV r = JV::obj(); r.set("content", content); r.set("isError", JV::bool_(res.second));
            respond(out, id, r);
        } else if (method == "resources/list") { JV r = JV::obj(); r.set("resources", JV::arr()); respond(out, id, r); }
        else respondErr(out, id, -32601, "Method not found: " + method);
    }
    br.close();
    return 0;
}
