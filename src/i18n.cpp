#include "i18n.h"
#include "catalog.h"
#include <unordered_map>

int g_lang = LANG_EN;

struct Tok { bool ph; int idx; std::wstring lit; };
struct Tmpl { std::vector<Tok> toks; std::wstring out; size_t litLen = 0; };

static std::unordered_map<std::wstring, std::wstring> s_exact;
static std::unordered_map<std::string, std::wstring> s_cat;
static std::vector<Tmpl> s_tmpl;
static std::unordered_map<std::wstring, std::wstring> s_cache;

static std::wstring unesc(const std::wstring& s) {
    std::wstring o; o.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t c = s[i + 1];
            if (c == L'n') { o += L'\n'; i++; continue; }
            if (c == L't') { o += L'\t'; i++; continue; }
            if (c == L'\\') { o += L'\\'; i++; continue; }
        }
        o += s[i];
    }
    return o;
}

static bool parseTmpl(const std::wstring& key, Tmpl& t) {
    bool any = false; std::wstring lit;
    for (size_t i = 0; i < key.size(); i++) {
        if (key[i] == L'{' && i + 2 < key.size() && iswdigit(key[i + 1]) && key[i + 2] == L'}') {
            if (!lit.empty()) { t.toks.push_back({ false, 0, lit }); t.litLen += lit.size(); lit.clear(); }
            t.toks.push_back({ true, key[i + 1] - L'0', L"" }); any = true; i += 2; continue;
        }
        lit += key[i];
    }
    if (!lit.empty()) { t.toks.push_back({ false, 0, lit }); t.litLen += lit.size(); }
    return any;
}

int i18nDefault() {
    LANGID id = GetUserDefaultUILanguage();
    switch (PRIMARYLANGID(id)) { case LANG_ITALIAN: return LANG_IT; case LANG_RUSSIAN: return LANG_RU; default: return LANG_EN; }
}

static void load(const wchar_t* res) {
    std::wstring all = u8to16(loadResource(res));
    size_t p = 0;
    while (p < all.size()) {
        size_t e = all.find(L'\n', p); if (e == std::wstring::npos) e = all.size();
        std::wstring ln = all.substr(p, e - p); p = e + 1;
        if (!ln.empty() && ln.back() == L'\r') ln.pop_back();
        if (!ln.empty() && ln[0] == 0xFEFF) ln.erase(0, 1);
        size_t tab = ln.find(L'\t');
        if (tab == std::wstring::npos || tab == 0) continue;
        std::wstring k = ln.substr(0, tab), v = unesc(ln.substr(tab + 1));
        if (v.empty()) continue;
        if (k[0] == L'@') { s_cat[u16to8(k.substr(1))] = v; continue; }
        k = unesc(k);
        Tmpl t;
        if (parseTmpl(k, t)) { t.out = v; s_tmpl.push_back(std::move(t)); }
        else s_exact[k] = v;
    }
    std::stable_sort(s_tmpl.begin(), s_tmpl.end(), [](const Tmpl& a, const Tmpl& b) { return a.litLen > b.litLen; });
}

static void applyCatalog() {
    for (auto& tb : g_cat.tabs) {
        tb.title = trCat("tab." + tb.id, tb.titleEn);
        for (auto& s : tb.subs) s.title = trCat("sub." + tb.id + "." + s.id, s.titleEn);
    }
    for (auto& t : g_cat.tweaks) {
        if (t.aiBase >= 0 || t.gone) continue;
        t.name = trCat(t.id + ".name", t.nameEn);
        t.desc = trCat(t.id + ".desc", t.descEn);
        for (auto& o : t.opts) o.label = trCat(t.id + ".opt." + o.key, o.labelEn);
    }
}

void i18nSet(int lang) {
    if (lang < LANG_EN || lang > LANG_RU) lang = LANG_EN;
    g_lang = lang;
    s_exact.clear(); s_cat.clear(); s_tmpl.clear(); s_cache.clear();
    if (lang == LANG_IT) load(L"LANGIT");
    else if (lang == LANG_RU) load(L"LANGRU");
    applyCatalog();
}

std::wstring trCat(const std::string& key, const std::wstring& fallback) {
    auto it = s_cat.find(key);
    return it == s_cat.end() ? fallback : it->second;
}

static bool okCap(const std::wstring& c) { return c.find(L". ") == std::wstring::npos && c.find(L'\n') == std::wstring::npos; }

static bool match(const Tmpl& t, size_t ti, const std::wstring& s, size_t si, std::wstring* caps) {
    if (ti == t.toks.size()) return si == s.size();
    const Tok& k = t.toks[ti];
    if (!k.ph) return s.compare(si, k.lit.size(), k.lit) == 0 && match(t, ti + 1, s, si + k.lit.size(), caps);
    if (ti + 1 == t.toks.size()) { if (si >= s.size()) return false; caps[k.idx] = s.substr(si); return okCap(caps[k.idx]); }
    const Tok& nx = t.toks[ti + 1];
    if (!nx.ph) {
        size_t pos = s.find(nx.lit, si + 1);
        while (pos != std::wstring::npos) {
            caps[k.idx] = s.substr(si, pos - si);
            if (!okCap(caps[k.idx])) return false;
            if (match(t, ti + 1, s, pos, caps)) return true;
            pos = s.find(nx.lit, pos + 1);
        }
        return false;
    }
    for (size_t e = si + 1; e < s.size(); e++) { caps[k.idx] = s.substr(si, e - si); if (match(t, ti + 1, s, e, caps)) return true; }
    return false;
}

static int pluralForm(long long n, int forms) {
    if (forms <= 1) return 0;
    long long a = n < 0 ? -n : n;
    if (g_lang == LANG_RU && forms >= 3) {
        if (a % 10 == 1 && a % 100 != 11) return 0;
        if (a % 10 >= 2 && a % 10 <= 4 && (a % 100 < 12 || a % 100 > 14)) return 1;
        return 2;
    }
    return a == 1 ? 0 : 1;
}

static std::wstring render(const std::wstring& out, const std::wstring* caps) {
    std::wstring r;
    for (size_t i = 0; i < out.size(); i++) {
        if (out[i] == L'{' && i + 2 < out.size() && iswdigit(out[i + 1])) {
            int idx = out[i + 1] - L'0';
            size_t close = out.find(L'}', i);
            if (close != std::wstring::npos) {
                if (out[i + 2] == L'}') { r += tr(caps[idx]); i += 2; continue; }
                if (out[i + 2] == L'|') {
                    std::vector<std::wstring> forms; size_t p = i + 3;
                    for (;;) { size_t bar = out.find(L'|', p); if (bar == std::wstring::npos || bar > close) { forms.push_back(out.substr(p, close - p)); break; } forms.push_back(out.substr(p, bar - p)); p = bar + 1; }
                    long long n = wcstoll(caps[idx].c_str(), nullptr, 10);
                    r += forms[std::min<size_t>(pluralForm(n, (int)forms.size()), forms.size() - 1)];
                    i = close; continue;
                }
            }
        }
        r += out[i];
    }
    return r;
}

static bool numeric(const std::wstring& v) {
    if (v.empty()) return false;
    for (wchar_t c : v) if (!iswdigit(c) && c != L'.' && c != L',' && c != L' ') return false;
    return true;
}

static bool tryOne(const std::wstring& s, std::wstring& out, bool templates = true) {
    auto it = s_exact.find(s);
    if (it != s_exact.end()) { out = it->second; return true; }
    bool letters = false; for (wchar_t c : s) if (iswalpha(c)) { letters = true; break; }
    if (!letters || !templates) return false;
    std::wstring caps[10];
    for (auto& t : s_tmpl) {
        if (s.size() < t.litLen + 1) continue;
        if (!t.toks[0].ph && s.compare(0, t.toks[0].lit.size(), t.toks[0].lit) != 0) continue;
        if (!t.toks.back().ph) { const std::wstring& l = t.toks.back().lit; if (s.size() < l.size() || s.compare(s.size() - l.size(), l.size(), l) != 0) continue; }
        if (match(t, 0, s, 0, caps)) {
            if (t.litLen <= 3 && t.toks[0].ph) { bool ok = true; for (auto& k : t.toks) if (k.ph && !numeric(caps[k.idx])) ok = false; if (!ok) continue; }
            bool plural = true; for (auto& k : t.toks) if (k.ph && t.out.find(L"{" + std::to_wstring(k.idx) + L"|") != std::wstring::npos && !numeric(caps[k.idx])) plural = false;
            if (!plural) continue;
            out = render(t.out, caps); return true;
        }
    }
    return false;
}

static std::wstring sentences(const std::wstring& line) {
    std::wstring out; size_t p = 0; bool any = false;
    while (p < line.size()) {
        size_t e = std::wstring::npos;
        for (size_t i = p; i + 1 < line.size(); i++) if ((line[i] == L'.' || line[i] == L'?' || line[i] == L'!' || line[i] == L':') && line[i + 1] == L' ') { e = i + 1; break; }
        std::wstring part = line.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p);
        std::wstring lead; while (!part.empty() && part[0] == L' ') { lead += L' '; part.erase(0, 1); }
        std::wstring t;
        if (tryOne(part, t)) { any = true; out += lead + t; } else out += lead + part;
        if (e == std::wstring::npos) break;
        p = e;
    }
    return any ? out : line;
}

const std::wstring& tr(const std::wstring& s) {
    if (g_lang == LANG_EN || s.empty()) return s;
    auto c = s_cache.find(s);
    if (c != s_cache.end()) return c->second;
    if (s_cache.size() > 6000) s_cache.clear();
    std::wstring out;
    bool multi = s.find(L'\n') != std::wstring::npos;
    if (!tryOne(s, out, !multi)) {
        if (s.find(L'\n') != std::wstring::npos) {
            out.clear(); size_t p = 0;
            for (;;) {
                size_t e = s.find(L'\n', p);
                std::wstring ln = s.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p), t;
                out += ln.empty() ? ln : tryOne(ln, t) ? t : sentences(ln);
                if (e == std::wstring::npos) break;
                out += L'\n'; p = e + 1;
            }
        } else out = sentences(s);
    }
    return s_cache.emplace(s, out).first->second;
}
