#include "pages.h"
#include "i18n.h"

static bool hasWord(const std::wstring& low, const std::wstring& w) { return low.find(w) != std::wstring::npos; }
struct FindText { std::wstring name, nameEn, rest; };
static const FindText& findText(const Tweak& t) {
    static std::unordered_map<int, FindText> cache; static int lang = -1; static size_t count = 0;
    if (lang != g_lang || count != g_cat.tweaks.size()) { cache.clear(); lang = g_lang; count = g_cat.tweaks.size(); }
    auto it = cache.find(t.idx);
    if (it != cache.end() && t.aiBase < 0) return it->second;
    FindText f; f.name = lower(t.name); f.nameEn = lower(t.nameEn);
    f.rest = lower(t.desc) + L" " + lower(u8to16(t.id));
    for (auto& o : t.opts) f.rest += L" " + lower(o.label);
    if (const Tab* tb = g_cat.tab(t.tab)) for (auto& s : tb->subs) if (s.id == t.sub) f.rest += L" " + lower(s.title);
    return cache[t.idx] = f;
}
int findScore(const Tweak& t, const std::wstring& q) {
    const FindText& f = findText(t);
    std::wstring low = lower(q); int score = 0; size_t p = 0; bool any = false;
    while (p < low.size()) {
        size_t e = low.find(L' ', p); if (e == std::wstring::npos) e = low.size();
        std::wstring w = low.substr(p, e - p); p = e + 1;
        if (w.empty()) continue;
        any = true;
        if (f.name.compare(0, w.size(), w) == 0) score += 100;
        else if (hasWord(f.name, L" " + w)) score += 70;
        else if (hasWord(f.name, w)) score += 50;
        else if (hasWord(f.nameEn, w)) score += 40;
        else if (hasWord(f.rest, w)) score += 10;
        else return 0;
    }
    return any ? score : 1;
}

struct Found { int tweak = -1; const char* icon = "tune"; std::wstring name, sub; std::function<void()> go; };

static std::vector<Found> places() {
    std::vector<Found> v;
    v.push_back({ -1, "home", L"Home", L"Page", [] { app.go(P_HOME); } });
    v.push_back({ -1, "auto_awesome", L"AI", L"Page", [] { app.go(P_AI); } });
    v.push_back({ -1, "magic_button", L"Quick setup", L"Page", [] { app.go(P_SETUP); } });
    v.push_back({ -1, "settings", L"Settings", L"Page", [] { app.go(P_SETTINGS); } });
    v.push_back({ -1, "history", L"Changes", L"Every change cr1mix app made, with the value from before", [] { app.openHistory(); } });
    v.push_back({ -1, "undo", L"Undo everything", L"Action", [] { requestUndoAll(); } });
    for (size_t i = 0; i < g_cat.tabs.size(); i++) v.push_back({ -1, g_cat.tabs[i].icon.c_str(), g_cat.tabs[i].title, L"Page", [i] { app.go(P_TAB, (int)i); } });
    return v;
}
static std::vector<Found> search(const std::wstring& q) {
    std::vector<Found> out;
    for (auto& p : places()) if (q.empty() || icontains(tr(p.name), q) || icontains(p.name, q)) out.push_back(p);
    if (q.empty()) return out;
    std::vector<std::pair<int, int>> hits;
    for (auto& t : g_cat.tweaks) if (tweakVisible(t)) if (int s = findScore(t, q)) hits.push_back({ s, t.idx });
    std::stable_sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.first > b.first; });
    if (hits.size() > 60) hits.resize(60);
    for (auto& h : hits) {
        const Tweak& t = g_cat.tweaks[h.second]; const Tab* tb = g_cat.tab(t.tab); int tab = g_cat.tabIndex(t.tab), ti = t.idx;
        std::wstring sub = tb ? tb->title : L"";
        if (tb) for (auto& s : tb->subs) if (s.id == t.sub) sub += L" · " + s.title;
        out.push_back({ ti, t.icon.c_str(), t.name, sub, [tab, ti] { if (tab >= 0) app.go(P_TAB, tab); app.reveal = app.detail = ti; } });
    }
    return out;
}
static std::wstring stateLine(const Tweak& t) {
    if (t.kind == TK_RANGE) return t.pos < 0 ? L"" : t.rg.rawText(t.raw);
    if (t.kind == TK_TOGGLE) return t.state == 1 ? L"Applied" : L"";
    if (t.kind == TK_CHOICE) return t.state >= 0 && t.state < (int)t.opts.size() ? t.opts[t.state].label : L"";
    return L"";
}

void drawPalette() {
    const Theme& T = app.th;
    static std::vector<Found> items; static std::wstring last = L"\x1"; static int lang = -1;
    float a = ui.anim(HID("findIn"), 1.f, 18, 0.f);
    g.fill({ 0, 0, g.W, g.H }, withA(rgb(0x000000), 0.32f * a), 0);
    float w = std::min(660.f, g.W - 60), h = std::min(560.f, g.H - 150);
    Rect r{ (g.W - w) / 2, 84 - (1 - a) * 14, w, h };
    if (ui.in.pressed && !ui.blocked && !r.hit(ui.in.mx, ui.in.my) && ui.in.my > 40) { app.paletteOpen = false; ui.focus = 0; return; }
    g.opacity = a;
    g.shadow(r, 28, 1.2f); g.fill(r, T.surfHi, 28); addNoDrag(r);
    u64 fid = HID("findField"); if (!ui.blocked) ui.focus = fid;
    ui.textField(fid, { r.x + 16, r.y + 16, r.w - 32, 48 }, app.query, L"Find a tweak, a page or an action", "search");
    if (!ui.blocked) ui.focus = fid;
    if (app.query != last || lang != g_lang || a < 0.2f) { last = app.query; lang = g_lang; items = search(app.query); app.querySel = 0; app.scFind.target = 0; }
    int n = (int)items.size(), go = -1; bool moved = false;
    if (!ui.blocked) for (int k : ui.in.keys) {
        if (k == VK_DOWN && n) { app.querySel = (app.querySel + 1) % n; moved = true; }
        if (k == VK_UP && n) { app.querySel = (app.querySel + n - 1) % n; moved = true; }
        if (k == VK_RETURN && n) go = app.querySel;
    }
    Rect body{ r.x, r.y + 76, r.w, r.h - 76 - 44 };
    app.scFind.begin(body);
    float y = body.y - app.scFind.off;
    if (moved) { float top = app.querySel * 56.f; if (top < app.scFind.target) app.scFind.target = top; if (top + 56 > app.scFind.target + body.h) app.scFind.target = top + 56 - body.h; }
    static float lx = 0, ly = 0; bool mouse = ui.in.mx != lx || ui.in.my != ly; lx = ui.in.mx; ly = ui.in.my;
    for (int i = 0; i < n; i++, y += 56) {
        Rect row{ r.x + 12, y, r.w - 24, 52 };
        if (row.b() < body.y || row.y > body.b()) continue;
        const Found& f = items[i]; u64 id = HID("findRow", i);
        bool hov = false; if (ui.behave(id, row, &hov)) go = i;
        if (hov && mouse) app.querySel = i;
        bool sel = i == app.querySel;
        if (sel) g.fill(row, T.accentDim, 16);
        ui.drawRipples(id, row, 16, T.text);
        bool on = f.tweak >= 0 && tweakOn(g_cat.tweaks[f.tweak]);
        iconBlob(row.x + 28, row.y + 26, 36, f.icon, on ? T.accent : sel ? T.surfHi : T.surf2, on ? T.onAccent : T.accent, 1, 0);
        std::wstring st = f.tweak >= 0 ? stateLine(g_cat.tweaks[f.tweak]) : L"";
        float sw = st.empty() ? 0 : std::min(170.f, g.measure(st, 12.5f, TW_MED).width + 4);
        g.textR(f.name, { row.x + 58, row.y + 6, row.w - 74 - sw, 22 }, 14.5f, T.text, TW_MED);
        g.textR(f.sub, { row.x + 58, row.y + 27, row.w - 74 - sw, 18 }, 12, T.textFaint, TW_REG);
        if (sw > 0) g.textR(st, { row.r() - 14 - sw, row.y, sw, row.h }, 12.5f, on ? T.accent : T.textDim, TW_MED, AL_RIGHT);
    }
    if (!n) {
        iconBlob(r.x + r.w / 2, body.y + 70, 64, "search", T.primaryC, T.onPrimaryC, 1, 0);
        g.textR(L"Nothing here matches \"" + app.query + L"\"", { r.x + 20, body.y + 114, r.w - 40, 26 }, 15, T.text, TW_BOLD, AL_CENTER);
        g.textR(L"Try a shorter word or its English name", { r.x + 20, body.y + 140, r.w - 40, 22 }, 13, T.textFaint, TW_REG, AL_CENTER);
    }
    app.scFind.end(body, n * 56.f);
    g.line(r.x + 20, r.b() - 42, r.r() - 20, r.b() - 42, withA(T.text, 0.08f), 1);
    g.textR(L"↑ ↓ to move, Enter to open, Esc to close", { r.x + 24, r.b() - 40, r.w - 48, 36 }, 12, T.textFaint, TW_MED);
    g.opacity = 1;
    if (go >= 0) { auto fn = items[go].go; app.paletteOpen = false; ui.focus = 0; fn(); }
}

void drawHistorySheet() {
    const Theme& T = app.th;
    static std::vector<Change> list; static int gen = -1; static bool fresh = false;
    float a = ui.anim(HID("histIn"), 1.f, 16, 0.f);
    if (a < 0.3f && !fresh) { gen = -1; fresh = true; }
    if (a > 0.9f) fresh = false;
    if (gen != g_eng.generation && !g_eng.running) { gen = g_eng.generation; list = g_eng.changes(); }
    g.fill({ 0, 0, g.W, g.H }, withA(rgb(0x000000), 0.32f * a), 0);
    float w = std::min(600.f, std::max(440.f, g.W * 0.42f));
    Rect r{ g.W - w * a - 12 * a, 44, w, g.H - 56 };
    if (ui.in.pressed && !r.hit(ui.in.mx, ui.in.my) && ui.in.my > 40 && !ui.blocked) { app.historyOpen = false; return; }
    g.shadow(r, 28, 1.2f); g.fill(r, T.surfHi, 28); addNoDrag(r);
    if (ui.iconBtn(HID("histClose"), r.r() - 34, r.y + 34, "close", 40)) { app.historyOpen = false; return; }
    float x = r.x + 26, cw = r.w - 52;
    iconBlob(x + 26, r.y + 42, 52, "history", T.primaryC, T.onPrimaryC, 3, ui.time * 0.2f);
    g.textR(L"Changes", { x + 66, r.y + 20, cw - 120, 28 }, 19, T.text, TW_BOLD);
    g.textR(list.empty() ? std::wstring(L"Nothing changed yet") : std::to_wstring(list.size()) + (list.size() == 1 ? L" change, newest first" : L" changes, newest first"), { x + 66, r.y + 48, cw - 110, 20 }, 12.5f, T.textFaint, TW_MED);

    bool foot = !list.empty();
    Rect body{ r.x, r.y + 86, r.w, r.h - 86 - (foot ? 86 : 16) };
    app.scHist.begin(body);
    float y = body.y + 4 - app.scHist.off;
    for (size_t i = 0; i < list.size(); i++) {
        const Change& c = list[i]; const Tweak& t = g_cat.tweaks[c.tweak];
        Rect row{ x - 6, y, cw + 12, 64 }; y += 70;
        if (row.b() < body.y - 10 || row.y > body.b() + 10) continue;
        u64 id = HID("histRow", (u64)c.tweak * 128 + c.opt + 1);
        bool undo = t.kind != TK_PICK && t.kind != TK_ACTION;
        std::wstring line;
        if (t.kind == TK_RANGE) line = (c.before.empty() ? L"" : tr(c.before) + L"  →  ") + tr(t.rg.rawText(t.raw));
        else if (t.kind == TK_CHOICE) line = t.state >= 0 && t.state < (int)t.opts.size() ? tr(t.opts[t.state].label) : tr(L"Applied");
        else if (t.kind == TK_PICK) line = tr(L"Removed") + (c.opt >= 0 ? L": " + tr(t.opts[c.opt].label) : L"");
        else line = tr(L"Applied");
        line += L" · " + tr(agoText(c.when));
        bool hot = false; u64 h0 = 0;
        surfaceCard(row, 18, T.surf2);
        if (undo) {
            u64 uid = id ^ 0x3;
            h0 = ui.hot;
            if (t.busy) ui.spinner(row.r() - 32, row.y + 32, 9, 2.5f, T.accent);
            else if (ui.iconBtn(uid, row.r() - 32, row.y + 32, "undo", 40)) requestToggle(c.tweak, false);
            ui.tip(uid, L"Put back the value from before");
            hot = ui.hot != h0;
        }
        if (!hot && ui.behave(id, row)) app.detail = c.tweak;
        ui.stateLayer(id, row, 18, T.text); ui.drawRipples(id, row, 18, T.text);
        iconBlob(row.x + 34, row.y + 32, 40, t.icon.c_str(), T.accentDim, T.accent, 1, 0);
        float tw = row.w - 66 - (undo ? 60 : 16);
        g.textR(t.name, { row.x + 66, row.y + 10, tw, 22 }, 14, T.text, TW_BOLD);
        g.textR(line, { row.x + 66, row.y + 33, tw, 20 }, 12.5f, T.textDim, TW_MED);
    }
    if (list.empty()) {
        float cy = body.y + body.h * 0.32f;
        iconBlob(r.x + r.w / 2, cy, 84, "history", T.primaryC, T.onPrimaryC, 1, ui.time * 0.1f);
        g.textR(L"Nothing changed yet", { x, cy + 58, cw, 28 }, 18, T.text, TW_BOLD, AL_CENTER);
        g.text(L"When you apply a tweak it shows up here, and one click puts the old value back.", x + 20, cy + 90, 13.5f, T.textDim, TW_REG, cw - 40, AL_CENTER, true);
    }
    app.scHist.end(body, y + 10 + app.scHist.off - body.y);
    if (foot) {
        Rect ft{ r.x, r.b() - 86, r.w, 86 };
        g.line(ft.x + 20, ft.y, ft.r() - 20, ft.y, withA(T.text, 0.08f), 1);
        float bw = g.measure(L"Undo all", 14, TW_MED).width + 64;
        if (ui.btnOutlined(HID("histAll"), { ft.r() - 26 - bw, ft.y + 22, bw, 44 }, L"Undo all", "undo", !g_eng.running)) requestUndoAll();
        g.text(L"Removed apps can be installed again from the Microsoft Store.", x, ft.y + 26, 12, T.textFaint, TW_REG, cw - bw - 20, AL_LEFT, true);
    }
}
