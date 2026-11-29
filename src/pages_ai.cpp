#include "pages.h"
#include "ai.h"
#include <ctime>

static std::wstring ago(long long t) {
    long long d = (long long)time(nullptr) - t;
    if (d < 60) return L"just now";
    if (d < 3600) return std::to_wstring(d / 60) + L" min ago";
    if (d < 86400) return std::to_wstring(d / 3600) + L" h ago";
    return std::to_wstring(d / 86400) + L" d ago";
}

static bool aiButton(u64 id, const Rect& r, const std::wstring& label, const char* icon, bool enabled = true) {
    const Theme& T = app.th;
    bool c = enabled && ui.behave(id, r);
    float press = ui.anim(id ^ 7, ui.active == id && ui.in.down ? 1.f : 0.f, 22);
    float rad = lerpf(r.h / 2, 12, press);
    if (enabled) { g.fill(r, T.ai, rad); ui.stateLayer(id, r, rad, T.onAi); ui.drawRipples(id, r, rad, T.onAi); }
    else g.fill(r, withA(T.text, 0.10f), rad);
    Col fg = enabled ? T.onAi : withA(T.text, 0.38f);
    float tw = g.measure(label, 14, TW_MED).width + (icon ? 26 : 0);
    float x0 = r.x + (r.w - tw) / 2;
    if (icon) g.icon(icon, x0 + 9, r.y + r.h / 2, 18, fg);
    g.text(label, x0 + (icon ? 26 : 0), r.y + r.h / 2 - 9.5f, 14, fg, TW_MED);
    return c;
}

static void splitBadge(float x, float y, const std::wstring& s, float* outW, u64 seed) {
    const Theme& T = app.th;
    float w = g.measure(s, 11.5f, TW_MED).width + 22;
    Rect r{ x, y, w, 24 };
    ui.mixFill(r, 12, T.accent, T.ai, seed);
    g.textR(s, r, 11.5f, T.onAccent, TW_MED, AL_CENTER);
    if (outW) *outW = w;
}
static void aiBadge(float x, float y, const std::wstring& s, float* outW) {
    const Theme& T = app.th;
    float w = g.measure(s, 11.5f, TW_MED).width + 22;
    Rect r{ x, y, w, 24 };
    g.fill(r, T.aiC, 12);
    g.textR(s, r, 11.5f, T.onAiC, TW_MED, AL_CENTER);
    if (outW) *outW = w;
}

static void stepHead(const Rect& r, int n, const std::wstring& title) {
    const Theme& T = app.th;
    Rect b{ r.x + 22, r.y + 22, 30, 30 };
    g.fill(b, T.ai, 15);
    g.textR(std::to_wstring(n), b, 14, T.onAi, TW_BOLD, AL_CENTER);
    g.text(title, r.x + 64, r.y + 25, 17, T.text, TW_BOLD);
}

static float connectCard(const Rect& r, bool draw) {
    const Theme& T = app.th;
    if (draw) { surfaceCard(r, 24, T.card); stepHead(r, 1, L"Connect your AI app"); }
    float x = r.x + 24, w = r.w - 48, y = r.y + 70;
    int cl = g_ai.clients, srv = g_ai.server;
    std::wstring st; Col dot = T.textFaint;
    std::wstring who = g_ai.clientName.empty() ? std::wstring(L"an AI app") : g_ai.clientName;
    if (srv < 0) { st = L"The AI link could not start on this PC"; dot = T.danger; }
    else if (cl > 0) { st = L"Connected to " + who; dot = T.good; }
    else if (g_ai.lastCall) { st = L"Last used by " + who + L" · " + ago(g_ai.lastCall); dot = T.ai; }
    else st = L"Not connected yet";
    if (draw) {
        float sw = g.measure(st, 13, TW_MED).width + 44;
        Rect pill{ x, y, std::min(sw, w), 32 };
        g.fill(pill, T.surfHi, 16);
        if (cl > 0) { float pulse = 0.5f + 0.5f * sinf(ui.time * 3); g.circle(pill.x + 18, pill.y + 16, 6 + 4 * pulse, withA(dot, 0.25f)); ui.anyAnim = true; }
        g.circle(pill.x + 18, pill.y + 16, 5, dot);
        g.textR(st, { pill.x + 32, pill.y, pill.w - 40, pill.h }, 13, T.text, TW_MED);
    }
    y += 46;
    std::wstring about = L"Works with any AI app that supports MCP. Pick yours to add cr1mix app to it. The AI can read this PC and select tweaks, but it cannot apply anything.";
    if (draw) g.text(about, x, y, 13, T.textDim, TW_REG, w, AL_LEFT, true);
    y += g.measure(about, 13, TW_REG, w, true).height + 14;
    int n = aiClientCount();
    int cols = w >= 600 ? 3 : 2;
    float gap = 8, cw = (w - gap * (cols - 1)) / cols, ch = 46;
    static std::vector<int> status; static double statusAt = -100;
    if (nowSec() - statusAt > 3 || (int)status.size() != n) { status.assign(n, 0); for (int i = 0; i < n; i++) status[i] = aiClientStatus(i); statusAt = nowSec(); }
    for (int i = 0; i < n; i++) {
        Rect cr{ x + (cw + gap) * (i % cols), y + (ch + gap) * (i / cols), cw, ch };
        if (!draw) continue;
        u64 id = HID("aiClient", (u64)i);
        bool c = ui.behave(id, cr);
        int stt = status[i];
        g.fill(cr, stt == 2 ? T.aiC : T.surfHi, 14);
        ui.stateLayer(id, cr, 14, T.text); ui.drawRipples(id, cr, 14, T.text);
        bool copy = aiClientCopyOnly(i);
        const wchar_t* tag = copy ? L"Copy" : stt == 2 ? L"Added" : stt == 1 ? L"Add" : L"Not found";
        Col tc = stt == 2 ? T.onAiC : stt == 1 || copy ? T.accent : T.textFaint;
        float tw = g.measure(tag, 12, TW_MED).width;
        g.textR(aiClientName(i), { cr.x + 14, cr.y, cr.w - tw - 52, cr.h }, 13.5f, stt == 2 ? T.onAiC : T.text, TW_MED);
        g.icon(copy ? "content_paste" : stt == 2 ? "check_circle" : "link", cr.r() - 22, cr.y + ch / 2, 16, tc);
        g.textR(tag, { cr.r() - 30 - tw - 4, cr.y, tw + 2, cr.h }, 12, tc, TW_MED, AL_RIGHT);
        if (c) {
            int k = i;
            if (copy) { std::wstring m; bool ok = aiClientAdd(k, m); app.showToast(m, ok ? 1 : 3); }
            else {
                std::wstring nm = aiClientName(k);
                std::wstring body = L"This adds a \"cr1mix-app\" entry to " + nm + L"'s MCP settings, so it can talk to cr1mix app. A backup of the settings file is kept next to it.";
                if (stt == 0) body += L"\n\n" + nm + L" was not found on this PC. The settings file is created anyway, ready for when you install it.";
                app.confirm(L"Add cr1mix app to " + nm + L"?", body, L"Add", 1, [k] { std::wstring m; bool ok = aiClientAdd(k, m); app.showToast(m, ok ? 1 : 3); statusAt = -100; });
            }
        }
    }
    y += ((n + cols - 1) / cols) * (ch + gap) + 6;
    float half = (w - 10) / 2;
    if (draw) {
        if (ui.btnTonal(HID("aiCopyCfg"), { x, y, half, 40 }, L"Copy MCP config", "content_paste")) { bool ok = copyText(g_ai.mcpConfig()); app.showToast(ok ? L"MCP config copied, paste it into your AI app" : L"Could not copy", ok ? 1 : 3); }
        if (ui.btnTonal(HID("aiCopyCmd"), { x + half + 10, y, half, 40 }, L"Copy command", "terminal")) { bool ok = copyText(L"\"" + g_ai.exePath() + L"\" --mcp"); app.showToast(ok ? L"Command copied" : L"Could not copy", ok ? 1 : 3); }
    }
    y += 52;
    bool portable = _wcsicmp(selfPath().c_str(), (installDir() + L"\\cr1mix app.exe").c_str()) != 0;
    std::wstring foot = portable ? L"This copy of cr1mix app is not the installed one, so AI apps start this file: " + selfPath() + L". Install it so the link keeps working if the file moves."
                                 : L"AI apps start " + g_ai.exePath() + L" --mcp, a small helper that only talks to this window.";
    if (draw) g.text(foot, x, y, 11.5f, portable ? T.warn : T.textFaint, TW_REG, w, AL_LEFT, true);
    y += g.measure(foot, 11.5f, TW_REG, w, true).height + 22;
    return y - r.y;
}

static void promptCard(const Rect& r) {
    const Theme& T = app.th;
    surfaceCard(r, 24, T.card);
    stepHead(r, 2, L"Send the prompt");
    float x = r.x + 24, w = r.w - 48, y = r.y + 70;
    int sel = ui.segmented(HID("aiGoal"), { x, y, w, 40 }, { L"Performance", L"Balanced", L"Low latency", L"Battery" }, g_ai.goal);
    if (sel != g_ai.goal) { g_ai.goal = sel; g_ai.save(); }
    y += 52;
    float cx = x;
    if (ui.chip(HID("aiPriv"), cx, y, L"Privacy tweaks", g_ai.privacy, g_ai.privacy ? "check" : "privacy_tip")) { g_ai.privacy = !g_ai.privacy; g_ai.save(); }
    cx += ui.chipW(L"Privacy tweaks", "check") + 8;
    if (ui.chip(HID("aiAdv"), cx, y, L"Advanced tweaks", g_ai.advanced, g_ai.advanced ? "check" : "warning")) { g_ai.advanced = !g_ai.advanced; g_ai.save(); }
    y += 46;
    Rect pv{ x, y, w, r.b() - y - 76 };
    g.fill(pv, T.surfHi, 16);
    std::wstring p = g_ai.prompt(g_ai.goal);
    g.pushClip(pv.inset(12));
    g.text(p, pv.x + 14, pv.y + 12, 12, T.textDim, TW_REG, pv.w - 28, AL_LEFT, true);
    g.popClip();
    g.gradientV({ pv.x, pv.b() - 34, pv.w, 34 }, withA(T.surfHi, 0), T.surfHi, 0);
    y = pv.b() + 14;
    float bw = std::min(w, 200.f);
    if (aiButton(HID("aiCopyPrompt"), { x, y, bw, 44 }, L"Copy prompt", "content_paste")) app.showToast(copyText(p) ? L"Prompt copied, paste it into your AI chat" : L"Could not copy", 1);
    g.text(L"Paste it into the chat. The AI asks you a few questions first. Apps that show MCP prompts also list it as \"Optimize my PC\".", x + bw + 14, y + 2, 11.5f, T.textFaint, TW_REG, w - bw - 14, AL_LEFT, true);
}

static float pickRows(float x, float y, float w, const Rect& view) {
    const Theme& T = app.th;
    std::vector<int> order;
    for (size_t i = 0; i < g_ai.picks.size(); i++) if (g_ai.picks[i].tweak >= 0 && !g_cat.tweaks[g_ai.picks[i].tweak].gone) order.push_back((int)i);
    std::stable_sort(order.begin(), order.end(), [](int a, int b) {
        const Tweak& x = g_cat.tweaks[g_ai.picks[a].tweak]; const Tweak& y = g_cat.tweaks[g_ai.picks[b].tweak];
        int ta = g_cat.tabIndex(x.tab), tb = g_cat.tabIndex(y.tab);
        return ta != tb ? ta < tb : x.idx < y.idx;
    });
    std::string lastTab;
    int remove = -1;
    for (int i : order) {
        AiPick& p = g_ai.picks[i];
        const Tweak& t = g_cat.tweaks[p.tweak];
        if (t.tab != lastTab) {
            lastTab = t.tab;
            if (const Tab* tb = g_cat.tab(t.tab)) { y += 6; g.icon(tb->icon.c_str(), x + 10, y + 12, 18, T.accent); g.text(tb->title, x + 30, y + 3, 13.5f, T.textDim, TW_BOLD); }
            y += 32;
        }
        float tw = w - 300;
        float rh = p.reason.empty() ? 0 : std::min(g.measure(p.reason, 12.5f, TW_REG, tw, true).height, 54.f);
        Rect row{ x, y, w, 58 + rh };
        if (row.b() > view.y - 10 && row.y < view.b() + 10) {
            u64 rid = HID("aiRow", (u64)p.tweak);
            bool done = g_ai.satisfied(p);
            bool hov = ui.mouseIn(row);
            bool c = ui.behave(rid, row);
            g.fill(row, p.sel && !done ? withA(T.ai, 0.09f) : (hov ? T.cardHi : T.card), 18);
            if (p.sel && !done) g.stroke(row, withA(T.ai, 0.55f), 18, 1.2f);
            ui.drawRipples(rid, row, 18, T.text);
            if (!done) { if (ui.checkbox(rid ^ 3, row.x + 16, row.y + 20, p.sel)) c = true; }
            else g.icon("check_circle", row.x + 25, row.y + 29, 20, T.accent);
            iconBlob(row.x + 72, row.y + 29, 36, t.icon.c_str(), t.aiBase >= 0 ? T.aiC : T.accentDim, t.aiBase >= 0 ? T.ai : T.accent, 1, 0);
            g.textR(t.name, { row.x + 100, row.y + 9, tw, 22 }, 14, T.text, TW_BOLD);
            g.textR(g_ai.describe(p), { row.x + 100, row.y + 31, tw, 18 }, 12.5f, done ? T.textFaint : T.ai, TW_MED);
            if (!p.reason.empty()) { g.pushClip({ row.x + 100, row.y + 52, tw, rh + 2 }); g.text(p.reason, row.x + 100, row.y + 52, 12.5f, T.textDim, TW_REG, tw, AL_LEFT, true); g.popClip(); }
            float bx = row.r() - 190, bw = 0;
            if (done) splitBadge(bx, row.y + 17, tweakOn(t) ? L"Already on" : L"Already set", &bw, rid);
            else if (t.risk >= 3) ui.badge(bx, row.y + 17, L"Advanced", withA(T.danger, 0.14f), T.danger, &bw);
            else if (t.aiBase >= 0) aiBadge(bx, row.y + 17, L"AI preset", &bw);
            else aiBadge(bx, row.y + 17, L"New", &bw);
            if (ui.iconBtn(rid ^ 11, row.r() - 66, row.y + 29, "visibility", 38)) { g_ai.focusOn(p.tweak); c = false; }
            ui.tip(rid ^ 11, L"Show it in its category");
            if (ui.iconBtn(rid ^ 12, row.r() - 26, row.y + 29, "close", 38)) { remove = p.tweak; c = false; }
            ui.tip(rid ^ 12, L"Remove this pick");
            if (c && !done) { p.sel = !p.sel; g_ai.save(); }
        }
        y += row.h + 8;
    }
    if (remove >= 0) g_ai.removePick(remove);
    return y;
}

static float presetCards(float x, float y, float w, const Rect& view) {
    const Theme& T = app.th;
    int cols = w >= 900 ? 2 : 1;
    Grid gr{ x, w, 14, cols };
    std::vector<int> list;
    for (auto& p : g_ai.presets) { int ti = g_cat.find(p.id); if (ti >= 0 && !g_cat.tweaks[ti].gone) list.push_back(ti); }
    float rowY = y, rowH = 0;
    for (size_t k = 0; k < list.size(); k++) {
        int ti = list[k]; Tweak& t = g_cat.tweaks[ti];
        size_t nn = std::min<size_t>(t.aiNotes.size(), 7);
        float h = 118 + nn * 22.f;
        if (k % cols == 0) { rowY += rowH + (k ? 14 : 0); rowH = 0; }
        rowH = std::max(rowH, h);
        Rect r = gr.cell((int)k, rowY, h);
        if (r.b() < view.y - 10 || r.y > view.b() + 10) continue;
        g.fill(r, mix(T.card, T.aiC, 0.45f), 22);
        g.stroke(r, withA(T.ai, 0.6f), 22, 1.4f);
        ui.aiMark(r.x + 34, r.y + 36, 36, 0);
        bool on = t.state == 1;
        g.textR(t.name, { r.x + 64, r.y + 16, r.w - 150, 24 }, 15, T.text, TW_BOLD);
        std::wstring base = t.aiBase >= 0 ? L"Based on " + g_cat.tweaks[t.aiBase].name : L"";
        if (const Tab* tb = g_cat.tab(t.tab)) base += L" · " + tb->title;
        g.textR(base, { r.x + 64, r.y + 40, r.w - 150, 20 }, 12, T.textFaint, TW_MED);
        if (ui.toggleAI(HID("aiPresetTg", (u64)ti), r.r() - 74, r.y + 22, on, 0, true, t.busy)) {
            if (on) requestToggle(ti, false); else g_ai.confirmPreset(ti, true);
        }
        float ny = r.y + 72;
        for (size_t i = 0; i < nn; i++) {
            g.icon("chevron_right", r.x + 26, ny + 9, 15, T.ai);
            g.textR(t.aiNotes[i], { r.x + 40, ny, r.w - 60, 20 }, 12.5f, T.textDim, TW_REG);
            ny += 22;
        }
        if (t.aiNotes.size() > nn) g.text(L"…and " + std::to_wstring(t.aiNotes.size() - nn) + L" more", r.x + 40, ny, 12, T.textFaint, TW_MED);
        if (ui.btnText(HID("aiPresetShow", (u64)ti), { r.x + 12, r.b() - 46, 110, 38 }, L"Show", "visibility")) g_ai.focusOn(ti);
        if (ui.btnText(HID("aiPresetInfo", (u64)ti), { r.x + 126, r.b() - 46, 120, 38 }, L"Details", "info")) app.detail = ti;
        if (!g_eng.journaled(t) && ui.btnText(HID("aiPresetDel", (u64)ti), { r.r() - 132, r.b() - 46, 120, 38 }, L"Delete", "delete")) {
            int victim = ti;
            app.confirm(L"Delete this AI preset?", t.name + L" is removed from cr1mix app. You can ask the AI to make it again.", L"Delete", 2, [victim] { std::wstring e; if (!g_ai.deletePreset(victim, e)) app.showToast(e, 2); });
        }
    }
    return rowY + rowH;
}

void drawAI(const Rect& area) {
    const Theme& T = app.th;
    Scroller& sc = app.scAI;
    Rect col = contentColumn(area, 1180);
    sc.begin(area);
    float y = area.y + 24 - sc.off;

    iconBlob(col.x + 30, y + 30, 60, "auto_awesome", T.aiC, T.onAiC, 1, ui.time * 0.12f);
    g.text(L"AI optimize", col.x + 76, y + 2, 30, T.text, TW_BOLD);
    std::wstring sub = L"An AI assistant looks at this PC, asks you a few questions and picks tweaks. It only selects them: nothing changes until you press Apply here.";
    float subW = col.w - 90 - 250;
    g.text(sub, col.x + 78, y + 42, 13.5f, T.textDim, TW_MED, subW, AL_LEFT, true);
    {
        Rect fr{ col.r() - 240, y + 6, 240, 52 };
        g.fill(fr, T.surfHi, 18);
        g.textR(L"Jump to each pick", { fr.x + 16, fr.y + 6, 150, 22 }, 13, T.text, TW_MED);
        g.textR(L"while the AI works", { fr.x + 16, fr.y + 26, 150, 18 }, 11.5f, T.textFaint, TW_REG);
        if (ui.toggle(HID("aiFollow"), fr.r() - 68, fr.y + 10, g_ai.follow)) { g_ai.follow = !g_ai.follow; g_ai.save(); }
    }
    y += std::max(92.f, 50 + g.measure(sub, 13.5f, TW_MED, subW, true).height + 24);

    bool two = col.w >= 980;
    float cw = two ? (col.w - 16) / 2 : col.w;
    float need = connectCard({ col.x, y, cw, 0 }, false);
    float ch = std::max(need, 360.f);
    connectCard({ col.x, y, cw, ch }, true);
    promptCard(two ? Rect{ col.x + cw + 16, y, cw, ch } : Rect{ col.x, y + ch + 16, cw, 360 });
    y += (two ? ch : ch + 16 + 360) + 32;

    float picksY = y + sc.off - area.y;
    int pending = 0, selPending = 0, already = 0;
    for (auto& p : g_ai.picks) { if (p.tweak < 0 || g_cat.tweaks[p.tweak].gone) continue; if (g_ai.satisfied(p)) already++; else { pending++; if (p.sel) selPending++; } }
    sectionTitle(col.x, y, L"AI picks", g_ai.picks.empty() ? L"" : std::to_wstring(pending) + L" to apply" + (already ? L" · " + std::to_wstring(already) + L" already set" : L""));
    if (!g_ai.picks.empty()) {
        float bx = col.r();
        float aw = 180;
        bx -= aw;
        if (aiButton(HID("aiApplyAll"), { bx, y - 6, aw, 44 }, selPending ? L"Apply " + std::to_wstring(selPending) : L"Nothing to apply", "task_alt", selPending > 0 && !g_eng.running)) g_ai.applySelected();
        bx -= 120;
        if (ui.btnText(HID("aiClear"), { bx, y - 4, 112, 40 }, L"Clear", "delete_sweep"))
            app.confirm(L"Clear the AI picks?", L"Every pick is removed from the list. Nothing on this PC changes. Presets are kept.", L"Clear", 1, [] { g_ai.clearPicks(); });
        bool all = selPending == pending;
        bx -= 150;
        if (pending && ui.btnText(HID("aiSelAll"), { bx, y - 4, 142, 40 }, all ? L"Select none" : L"Select all", all ? "deselect" : "select_all")) {
            for (auto& p : g_ai.picks) if (!g_ai.satisfied(p)) p.sel = !all;
            g_ai.save();
        }
    }
    y += 48;
    if (g_ai.picks.empty()) {
        Rect er{ col.x, y, col.w, 150 };
        surfaceCard(er, 24, T.card);
        iconBlob(er.x + 70, er.y + 75, 70, "smart_toy", T.aiC, T.ai, 3, ui.time * 0.2f);
        g.text(L"No picks yet", er.x + 130, er.y + 44, 18, T.text, TW_BOLD);
        g.text(L"Connect an AI app and send it the prompt. Each tweak it picks shows up here and in its category with the AI colour, so you can check it before anything changes.", er.x + 130, er.y + 74, 13, T.textDim, TW_REG, er.w - 160, AL_LEFT, true);
        y += 150 + 32;
    } else y = pickRows(col.x, y, col.w, area) + 24;

    if (!g_ai.presets.empty()) {
        sectionTitle(col.x, y, L"AI presets", L"Custom versions of tweaks, made for this PC");
        y += 46;
        y = presetCards(col.x, y, col.w, area) + 32;
    }

    if (!g_ai.events.empty()) {
        sectionTitle(col.x, y, L"Activity", L"");
        if (ui.btnText(HID("aiEvClear"), { col.r() - 110, y - 4, 110, 40 }, L"Clear", "delete_sweep")) { g_ai.events.clear(); g_ai.save(); }
        y += 42;
        Rect box{ col.x, y, col.w, 0 };
        size_t n = std::min<size_t>(g_ai.events.size(), 10);
        box.h = n * 40.f + 16;
        surfaceCard(box, 22, T.card);
        float ey = y + 8;
        for (size_t i = 0; i < n; i++) {
            const AiEvent& e = g_ai.events[g_ai.events.size() - 1 - i];
            g.icon(e.icon.c_str(), box.x + 30, ey + 20, 18, T.ai);
            g.textR(e.text, { box.x + 54, ey, box.w - 200, 40 }, 13, T.text, TW_REG);
            g.textR(ago(e.when), { box.r() - 150, ey, 130, 40 }, 12, T.textFaint, TW_MED, AL_RIGHT);
            ey += 40;
        }
        y += box.h + 32;
    }
    y += 60;
    sc.end(area, y + sc.off - area.y);
    if (g_ai.showPicks) { sc.scrollTo(picksY - 12); g_ai.showPicks = false; }
}
