#pragma once
#include "sys.h"
#include <memory>

typedef std::vector<std::wstring> Row;

inline int rowKeyFields(const std::wstring& k) {
    if (k == L"OPT" || k == L"RV" || k == L"ON" || k == L"PICK") return 1;
    if (k == L"V" || k == L"PWA" || k == L"PWD") return 3;
    return 2;
}
inline std::wstring rowKey(const Row& r) {
    std::wstring s; int n = std::min<int>(rowKeyFields(r[0]), (int)r.size());
    for (int i = 0; i < n; i++) { if (i) s += L'\t'; s += r[i]; }
    return lower(s);
}
inline size_t rowSeqAt(const Row& r) { return r[0] == L"V" ? 6 : r[0] == L"PWA" || r[0] == L"PWD" ? 4 : 0; }
inline u64 rowSeq(const Row& r) { size_t i = rowSeqAt(r); return i && r.size() > i ? _wcstoui64(r[i].c_str(), nullptr, 10) : 0; }

struct Journal {
    std::wstring file;
    std::vector<Row> rows;
    std::unordered_map<std::wstring, int> at;
    bool dirty = false;

    static std::string line(const Row& r) { std::wstring s; for (size_t i = 0; i < r.size(); i++) { if (i) s += L'\t'; s += r[i]; } return u16to8(s) + "\n"; }
    void index() { at.clear(); for (size_t i = 0; i < rows.size(); i++) at.emplace(rowKey(rows[i]), (int)i); }
    void load(const std::wstring& f, u64 stamp) {
        file = f; rows.clear(); dirty = false;
        std::wstring all = u8to16(readFileBytes(f));
        size_t p = 0;
        while (p < all.size()) {
            size_t e = all.find(L'\n', p); if (e == std::wstring::npos) e = all.size();
            std::wstring ln = all.substr(p, e - p); p = e + 1;
            if (!ln.empty() && ln.back() == L'\r') ln.pop_back();
            if (ln.empty()) continue;
            Row r; size_t q = 0;
            for (;;) { size_t t = ln.find(L'\t', q); r.push_back(ln.substr(q, t == std::wstring::npos ? std::wstring::npos : t - q)); if (t == std::wstring::npos) break; q = t + 1; }
            std::wstring seq = std::to_wstring(stamp);
            if (r[0] == L"PWV" && r.size() >= 6) {
                std::wstring s = r[2] + L"\\" + r[3];
                if (r[4] != L"-") rows.push_back({ L"PWA", r[1], s, r[4], seq });
                if (r[5] != L"-") rows.push_back({ L"PWD", r[1], s, r[5], seq });
                continue;
            }
            if (r[0] == L"V" && r.size() == 6) r.push_back(seq);
            rows.push_back(r);
        }
        index();
    }
    Row* find(const std::wstring& key) { auto it = at.find(key); return it == at.end() ? nullptr : &rows[it->second]; }
    bool has(const Row& r) const { return at.count(rowKey(r)) != 0; }
    void add(const Row& r) {
        std::wstring k = rowKey(r);
        if (Row* old = find(k)) { if (rowKeyFields(r[0]) == 1 && *old != r) { *old = r; dirty = true; save(); } return; }
        at[k] = (int)rows.size(); rows.push_back(r);
        if (dirty) save(); else if (!appendFileUtf8(file, line(r))) dirty = true;
    }
    void save() {
        if (!dirty) return;
        std::string s; for (auto& r : rows) s += line(r);
        if (writeFileSafe(file, s)) dirty = false;
    }
};

struct JournalStore {
    std::wstring dir;
    std::map<std::wstring, std::unique_ptr<Journal>> all;
    u64 last = 0;

    u64 tick() { FILETIME f; GetSystemTimeAsFileTime(&f); u64 t = ((u64)f.dwHighDateTime << 32) | f.dwLowDateTime; last = std::max(last + 1, t); return last; }
    static u64 stampOf(const std::wstring& f) { WIN32_FILE_ATTRIBUTE_DATA d; return GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &d) ? ((u64)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime : 0; }
    void load(const std::wstring& d) {
        dir = d; all.clear(); last = 0;
        for (auto& f : globPaths(d + L"\\*.jrn")) get(f);
        for (auto& p : all) for (auto& r : p.second->rows) last = std::max(last, rowSeq(r));
    }
    Journal& get(const std::wstring& f) {
        auto& p = all[lower(f)];
        if (!p) { p = std::make_unique<Journal>(); p->load(f, stampOf(f)); }
        return *p;
    }
    void drop(Journal& j) { std::wstring f = j.file; DeleteFileW(f.c_str()); all.erase(lower(f)); }

    Row* above(const Journal& self, const std::wstring& key, u64 seq, Journal** owner) {
        Row* best = nullptr; u64 bs = 0;
        for (auto& p : all) {
            if (p.second.get() == &self) continue;
            Row* r = p.second->find(key); if (!r) continue;
            u64 s = rowSeq(*r);
            if (s > seq && (!best || s < bs)) { best = r; bs = s; *owner = p.second.get(); }
        }
        return best;
    }
    static void copyOriginal(const Row& from, Row& to) { size_t n = rowSeqAt(from); for (size_t i = 3; i < n && i < from.size() && i < to.size(); i++) to[i] = from[i]; }

    void record(Journal& j, Row r) {
        std::wstring key = rowKey(r); u64 now = tick();
        r.push_back(std::to_wstring(now));
        Row* mine = j.find(key);
        if (!mine) { j.add(r); return; }
        Journal* up = nullptr;
        if (Row* a = above(j, key, rowSeq(*mine), &up)) {
            copyOriginal(*mine, *a); up->dirty = true; up->save();
            *mine = r; j.dirty = true; j.save();
        } else mine->back() = std::to_wstring(now);
        j.dirty = true;
    }
    bool handKey(const Journal& self, const Row& r) {
        std::wstring k = lower(r[1]);
        for (auto& p : all) {
            if (p.second.get() == &self) continue;
            for (auto& o : p.second->rows) {
                if ((o[0] != L"V" && o[0] != L"KE" && o[0] != L"K") || o.size() < 2) continue;
                std::wstring q = lower(o[1]);
                if (q != k && (q.size() <= k.size() || q.compare(0, k.size(), k) != 0 || q[k.size()] != L'\\')) continue;
                if (!p.second->has(r)) { p.second->rows.insert(p.second->rows.begin(), r); p.second->index(); p.second->dirty = true; p.second->save(); }
                return true;
            }
        }
        return false;
    }
    bool handOver(Journal& j, const Row& r) {
        if (!rowSeqAt(r)) return false;
        Journal* up = nullptr; Row* a = above(j, rowKey(r), rowSeq(r), &up);
        if (!a) return false;
        copyOriginal(r, *a); up->dirty = true; up->save();
        return true;
    }
};
