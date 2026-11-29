#pragma once
#include <string>
#include <vector>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cmath>

struct JV {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false; double n = 0; std::string s;
    std::vector<JV> a;
    std::vector<std::pair<std::string, JV>> o;
    const JV& operator[](const char* k) const {
        static JV nil;
        if (t != Obj) return nil;
        for (auto& p : o) if (p.first == k) return p.second;
        return nil;
    }
    const JV& operator[](size_t i) const { static JV nil; return (t == Arr && i < a.size()) ? a[i] : nil; }
    const JV& operator[](int i) const { return (*this)[(size_t)i]; }
    size_t size() const { return t == Arr ? a.size() : (t == Obj ? o.size() : 0); }
    std::string str(const char* d = "") const { return t == Str ? s : std::string(d); }
    double num(double d = 0) const { return t == Num ? n : (t == Bool ? (b ? 1 : 0) : d); }
    bool boolean(bool d = false) const { return t == Bool ? b : (t == Num ? n != 0 : d); }
    bool has(const char* k) const { if (t != Obj) return false; for (auto& p : o) if (p.first == k) return true; return false; }
    JV* find(const char* k) { if (t != Obj) return nullptr; for (auto& p : o) if (p.first == k) return &p.second; return nullptr; }
    JV& set(const std::string& k, const JV& v) { if (t != Obj) { t = Obj; o.clear(); } for (auto& p : o) if (p.first == k) { p.second = v; return p.second; } o.emplace_back(k, v); return o.back().second; }
    static JV str_(const std::string& v) { JV j; j.t = Str; j.s = v; return j; }
    static JV num_(double v) { JV j; j.t = Num; j.n = v; return j; }
    static JV bool_(bool v) { JV j; j.t = Bool; j.b = v; return j; }
    static JV arr() { JV j; j.t = Arr; return j; }
    static JV obj() { JV j; j.t = Obj; return j; }
};

struct JParser {
    const char* p; const char* e;
    bool bad = false;
    int depth = 0;
    bool at(char c) const { return p < e && *p == c; }
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    static void put(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 63)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
    }
    unsigned hex4() {
        unsigned v = 0;
        for (int i = 0; i < 4; i++) {
            if (p >= e) { bad = true; return 0; }
            char c = *p++; v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10; else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else { bad = true; return 0; }
        }
        return v;
    }
    std::string str() {
        std::string o;
        if (!at('"')) { bad = true; return o; }
        p++;
        while (p < e && *p != '"') {
            if (*p == '\\') {
                if (p + 1 >= e) { bad = true; return o; }
                p++; char c = *p++;
                switch (c) {
                case 'n': o += '\n'; break; case 't': o += '\t'; break; case 'r': o += '\r'; break;
                case 'b': o += '\b'; break; case 'f': o += '\f'; break;
                case 'u': {
                    unsigned cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && p + 1 < e && p[0] == '\\' && p[1] == 'u') {
                        p += 2; unsigned lo = hex4();
                        cp = (lo >= 0xDC00 && lo < 0xE000) ? 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00) : 0xFFFD;
                    } else if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;
                    put(o, cp); break;
                }
                default: o += c;
                }
            } else o += *p++;
        }
        if (!at('"')) { bad = true; return o; }
        p++; return o;
    }
    bool lit(const char* w) { size_t n = strlen(w); if ((size_t)(e - p) < n || memcmp(p, w, n)) { bad = true; return false; } p += n; return true; }
    JV val() {
        ws(); JV v;
        if (p >= e || bad) { bad = true; return v; }
        if (++depth > 64) { bad = true; return v; }
        char c = *p;
        if (c == '{') {
            v.t = JV::Obj; p++; ws();
            if (at('}')) { p++; depth--; return v; }
            for (;;) {
                ws(); std::string k = str(); if (bad) break;
                ws(); if (!at(':')) { bad = true; break; } p++;
                JV item = val(); if (bad) break;
                v.o.emplace_back(std::move(k), std::move(item));
                ws(); if (at(',')) { p++; continue; }
                if (at('}')) { p++; break; }
                bad = true; break;
            }
        } else if (c == '[') {
            v.t = JV::Arr; p++; ws();
            if (at(']')) { p++; depth--; return v; }
            for (;;) {
                JV item = val(); if (bad) break;
                v.a.push_back(std::move(item));
                ws(); if (at(',')) { p++; continue; }
                if (at(']')) { p++; break; }
                bad = true; break;
            }
        } else if (c == '"') { v.t = JV::Str; v.s = str(); }
        else if (c == 't') { if (lit("true")) { v.t = JV::Bool; v.b = true; } }
        else if (c == 'f') { if (lit("false")) { v.t = JV::Bool; v.b = false; } }
        else if (c == 'n') { lit("null"); }
        else if (c == '-' || (c >= '0' && c <= '9')) {
            char buf[64]; size_t n = 0;
            while (p < e && n < 63 && (strchr("+-.eE", *p) || (*p >= '0' && *p <= '9'))) buf[n++] = *p++;
            buf[n] = 0; char* end = nullptr; v.t = JV::Num; v.n = strtod(buf, &end);
            if (end == buf || !std::isfinite(v.n)) bad = true;
        } else bad = true;
        depth--;
        return v;
    }
};
inline JV jparse(const std::string& s, bool* ok = nullptr) {
    JParser P{ s.data(), s.data() + s.size() };
    JV v = P.val(); P.ws();
    bool good = !P.bad && P.p == P.e;
    if (ok) *ok = good;
    return good ? v : JV();
}

inline void jesc(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\"; else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, 8, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    o += '"';
}
inline void jdumpTo(std::string& o, const JV& v, int indent, int level) {
    auto nl = [&](int l) { if (indent < 0) return; o += '\n'; o.append((size_t)(l * indent), ' '); };
    switch (v.t) {
    case JV::Null: o += "null"; break;
    case JV::Bool: o += v.b ? "true" : "false"; break;
    case JV::Num: {
        char b[40];
        if (std::fabs(v.n) < 9007199254740992.0 && v.n == std::floor(v.n)) snprintf(b, sizeof(b), "%.0f", v.n);
        else snprintf(b, sizeof(b), "%.15g", v.n);
        o += b; break;
    }
    case JV::Str: jesc(o, v.s); break;
    case JV::Arr:
        if (v.a.empty()) { o += "[]"; break; }
        o += '[';
        for (size_t i = 0; i < v.a.size(); i++) { if (i) o += ','; nl(level + 1); jdumpTo(o, v.a[i], indent, level + 1); }
        nl(level); o += ']'; break;
    case JV::Obj:
        if (v.o.empty()) { o += "{}"; break; }
        o += '{';
        for (size_t i = 0; i < v.o.size(); i++) {
            if (i) o += ',';
            nl(level + 1); jesc(o, v.o[i].first); o += indent < 0 ? ":" : ": ";
            jdumpTo(o, v.o[i].second, indent, level + 1);
        }
        nl(level); o += '}'; break;
    }
}
inline std::string jdump(const JV& v, int indent = -1) { std::string o; jdumpTo(o, v, indent, 0); return o; }
