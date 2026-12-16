// ============================================================================
//  gencontainer.hpp  --  GenContainer: unified entry-point database facade
//  (c) 2026 Anthony Matarazzo  --  MIT License
//  Combines mapdb (native backend, separate schema/table files), Universal DB
//  (sqlite/mysql/postgresql/oracle/memory/csv/json/xml/yaml/ini), Entity Editor
//  (file import/export) and WebTableSystem (text entity, two-way sync).
//  New: memory_policy/memory_governor, field_format, governed joins.
//  Core C++17, zero deps; optional integrations auto-enable via __has_include.
// ============================================================================
#pragma once
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <ctime>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#if defined(__has_include)
#  if __has_include("mapdb.hpp")
#    include "mapdb.hpp"
#    define GC_HAS_MAPDB 1
#  endif
#  if __has_include(<universal_db/universal_db.hpp>)
#    include <universal_db/universal_db.hpp>
#    define GC_HAS_UDB 1
#  endif
#  if (__cplusplus >= 202002L) && __has_include("document_parser.hpp")
#    include "document_parser.hpp"
#    define GC_HAS_ENTITYEDITOR 1
#  endif
#endif
namespace gc {
namespace fs = std::filesystem;
struct gc_error     : std::runtime_error { using std::runtime_error::runtime_error; };
struct memory_error : gc_error           { using gc_error::gc_error; };

// ---------------------------------------------------------------------------
// value system (binary numbers + text, udb-compatible)
// ---------------------------------------------------------------------------
using blob  = std::vector<std::uint8_t>;
using value = std::variant<std::monostate, bool, std::int64_t, double, std::string, blob>;
enum class vt : std::uint8_t { nul=0, boolean=1, integer=2, real=3, text=4, binary=5 };
inline vt tag_of(const value& v) { return static_cast<vt>(v.index()); }
inline std::string vstr(const value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "";
    if (std::holds_alternative<bool>(v))           return std::get<bool>(v) ? "true" : "false";
    if (std::holds_alternative<std::int64_t>(v))   return std::to_string(std::get<std::int64_t>(v));
    if (std::holds_alternative<double>(v)) {
        std::ostringstream os; os << std::setprecision(15) << std::get<double>(v); return os.str();
    }
    if (std::holds_alternative<std::string>(v))   return std::get<std::string>(v);
    return "[BLOB]";
}
inline double vnum(const value& v) {
    if (std::holds_alternative<bool>(v))         return std::get<bool>(v) ? 1.0 : 0.0;
    if (std::holds_alternative<std::int64_t>(v)) return static_cast<double>(std::get<std::int64_t>(v));
    if (std::holds_alternative<double>(v))       return std::get<double>(v);
    if (std::holds_alternative<std::string>(v))  return std::strtod(std::get<std::string>(v).c_str(), nullptr);
    return 0.0;
}
inline std::int64_t vint(const value& v) {
    if (std::holds_alternative<bool>(v))         return std::get<bool>(v) ? 1 : 0;
    if (std::holds_alternative<std::int64_t>(v)) return std::get<std::int64_t>(v);
    if (std::holds_alternative<double>(v))       return static_cast<std::int64_t>(std::get<double>(v));
    if (std::holds_alternative<std::string>(v))  return std::strtoll(std::get<std::string>(v).c_str(), nullptr, 10);
    return 0;
}
inline bool vbool(const value& v) {
    if (std::holds_alternative<bool>(v)) return std::get<bool>(v);
    if (std::holds_alternative<std::string>(v)) {
        const std::string& s = std::get<std::string>(v);
        return s=="true"||s=="1"||s=="yes"||s=="on";
    }
    return vnum(v) != 0.0;
}
inline std::string trim(const std::string& s) {
    const char* ws = " \t\r\n";
    auto a = s.find_first_not_of(ws); if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(ws);  return s.substr(a, b-a+1);
}
inline value detect(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty()) return value{std::string("")};
    if (s=="true")  return value{true};
    if (s=="false") return value{false};
    char* end = nullptr;
    long long i = std::strtoll(s.c_str(), &end, 10);
    if (end && *end=='\0') return value{static_cast<std::int64_t>(i)};
    double d = std::strtod(s.c_str(), &end);
    if (end && *end=='\0') return value{d};
    return value{s};
}

// row: ordered column/value pairs (order matters for text entities)
using row = std::vector<std::pair<std::string, value>>;
inline const value* rget(const row& r, const std::string& k) {
    for (auto& kv : r) if (kv.first == k) return &kv.second;
    return nullptr;
}
inline void rset(row& r, const std::string& k, value v) {
    for (auto& kv : r) if (kv.first == k) { kv.second = std::move(v); return; }
    r.emplace_back(k, std::move(v));
}
inline std::string rstr(const row& r, const std::string& k) {
    const value* p = rget(r, k); return p ? vstr(*p) : std::string();
}

// ---------------------------------------------------------------------------
// FORMATTING LAYER: plain|int[:group]|dec:P[:nearest|up|down][:group]|sci:P
//   hex[:W][:pad0][:0x][:upper]|oct|bin|pct:P|cur:CODE[:P][:group]
//   bytes[:P][:iec|si]|measure:UNIT[:P]|dur|text:W[:align][:ellipsis]
//   date:<strftime>|img:<template %s>
// ---------------------------------------------------------------------------
enum class round_mode { nearest, up, down };
enum class text_align { left, right, center };
enum class num_kind { plain, decimal, scientific, hex, octal, binary, percent,
                      currency, bytes_si, bytes_iec, measure, duration, text, date, picture };
inline std::string group_digits(const std::string& digits) {
    std::string out; int cnt = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (cnt && cnt % 3 == 0 && std::isdigit(static_cast<unsigned char>(*it))) out.push_back(',');
        out.push_back(*it); ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return out;
}
inline double round_at(double x, int p, round_mode m) {
    if (p < 0) return x;
    double f = std::pow(10.0, p), y = x * f;
    switch (m) {
        case round_mode::up:   y = std::ceil(y);  break;
        case round_mode::down: y = std::floor(y); break;
        default:               y = std::round(y); break;
    }
    return y / f;
}
inline std::string fixed_str(double x, int p) {
    std::ostringstream os; os << std::fixed << std::setprecision(p < 0 ? 0 : p) << x; return os.str();
}
inline std::string group_fixed(double x, int p, bool grouping) {
    std::string s = fixed_str(x, p);
    if (!grouping) return s;
    auto dot = s.find('.');
    std::string ip = s.substr(0, dot), rest = (dot==std::string::npos) ? "" : s.substr(dot);
    bool neg = !ip.empty() && ip[0]=='-';
    if (neg) ip = ip.substr(1);
    return (neg ? "-" : "") + group_digits(ip) + rest;
}
struct field_format {
    num_kind   kind      = num_kind::plain;
    int        precision = -1;
    round_mode rounding  = round_mode::nearest;
    bool       grouping  = false;
    int        pad_width = 0;
    char       pad_char  = ' ';
    bool       prefix    = false;
    bool       upper     = false;
    std::string unit;
    int        width     = 0;
    text_align align     = text_align::left;
    bool       ellipsis  = false;
    std::string pattern;
    static field_format parse(const std::string& spec) {
        field_format f;
        std::string s = trim(spec);
        if (s.empty()) return f;
        auto colon = s.find(':');
        std::string head = s.substr(0, colon), rest = (colon==std::string::npos) ? "" : s.substr(colon+1);
        for (auto& c : head) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if      (head=="plain")                    f.kind = num_kind::plain;
        else if (head=="int"||head=="integer")   { f.kind = num_kind::plain; f.grouping = true; }
        else if (head=="dec"||head=="decimal"||head=="number") f.kind = num_kind::decimal;
        else if (head=="sci"||head=="scientific")  f.kind = num_kind::scientific;
        else if (head=="hex")                      f.kind = num_kind::hex;
        else if (head=="oct")                      f.kind = num_kind::octal;
        else if (head=="bin"||head=="binary")      f.kind = num_kind::binary;
        else if (head=="pct"||head=="percent")     f.kind = num_kind::percent;
        else if (head=="cur"||head=="currency")    f.kind = num_kind::currency;
        else if (head=="bytes")                    f.kind = num_kind::bytes_si;
        else if (head=="measure"||head=="si")      f.kind = num_kind::measure;
        else if (head=="dur"||head=="duration")    f.kind = num_kind::duration;
        else if (head=="text")                     f.kind = num_kind::text;
        else if (head=="date")                   { f.kind = num_kind::date;    f.pattern = rest; return f; }
        else if (head=="img"||head=="picture")   { f.kind = num_kind::picture; f.pattern = rest; return f; }
        else throw gc_error("unknown format spec: " + spec);
        std::stringstream ss(rest); std::string tok;
        while (std::getline(ss, tok, ':')) {
            if (tok.empty()) continue;
            std::string lt = tok;
            for (auto& c : lt) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if      (lt=="group")   f.grouping = true;
            else if (lt=="nearest") f.rounding = round_mode::nearest;
            else if (lt=="up")      f.rounding = round_mode::up;
            else if (lt=="down")    f.rounding = round_mode::down;
            else if (lt=="pad0")    f.pad_char = '0';
            else if (lt=="0x"||lt=="0b"||lt=="0o") f.prefix = true;
            else if (lt=="upper")   f.upper = true;
            else if (lt=="left")    f.align = text_align::left;
            else if (lt=="right")   f.align = text_align::right;
            else if (lt=="center")  f.align = text_align::center;
            else if (lt=="ellipsis")f.ellipsis = true;
            else if (lt=="iec")     f.kind = num_kind::bytes_iec;
            else if (lt=="si")      f.kind = num_kind::bytes_si;
            else if (lt.find_first_not_of("0123456789")==std::string::npos) {
                int n = std::atoi(lt.c_str());
                if (f.kind==num_kind::text) f.width = n;
                else if (f.kind==num_kind::hex||f.kind==num_kind::octal||f.kind==num_kind::binary) f.pad_width = n;
                else f.precision = n;
            }
            else f.unit = tok;
        }
        return f;
    }
    std::string apply(const value& v) const {
        std::string out;
        switch (kind) {
        case num_kind::text: {
            out = vstr(v);
            if (width > 0) {
                if (static_cast<int>(out.size()) > width)
                    out = ellipsis && width >= 4 ? out.substr(0, width-3) + "..." : out.substr(0, width);
                int pad = width - static_cast<int>(out.size());
                if (pad > 0) {
                    if (align==text_align::right)       out = std::string(pad,' ') + out;
                    else if (align==text_align::center) out = std::string(pad/2,' ') + out + std::string(pad-pad/2,' ');
                    else                                out = out + std::string(pad,' ');
                }
            }
            return out;
        }
        case num_kind::date: {
            std::string s = vstr(v);
            std::tm tm{}; std::istringstream is(s);
            is >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
            if (is.fail()) { is.clear(); is.str(s); is >> std::get_time(&tm, "%Y-%m-%d"); }
            if (is.fail()) return s;
            std::time_t t = std::mktime(&tm);
            char buf[128];
            std::strftime(buf, sizeof buf, pattern.empty() ? "%Y-%m-%d" : pattern.c_str(), std::localtime(&t));
            return buf;
        }
        case num_kind::picture: {
            std::string tpl = pattern.empty() ? "<img src='%s'/>" : pattern;
            std::string s = vstr(v); std::string r; size_t pos = 0;
            while (true) {
                auto p = tpl.find("%s", pos);
                if (p==std::string::npos) { r += tpl.substr(pos); break; }
                r += tpl.substr(pos, p-pos); r += s; pos = p+2;
            }
            return r;
        }
        case num_kind::duration: {
            long long sec = static_cast<long long>(vnum(v));
            std::ostringstream os;
            os << (sec/3600) << "h " << ((sec%3600)/60) << "m " << (sec%60) << "s";
            return os.str();
        }
        case num_kind::hex: case num_kind::octal: case num_kind::binary: {
            std::uint64_t u = static_cast<std::uint64_t>(vint(v));
            int base = kind==num_kind::hex ? 16 : kind==num_kind::octal ? 8 : 2;
            const char* dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
            std::string s;
            if (u==0) s = "0";
            while (u) { s.push_back(dig[u % base]); u /= base; }
            std::reverse(s.begin(), s.end());
            if (pad_width > static_cast<int>(s.size()))
                s = std::string(pad_width - s.size(), pad_char) + s;
            if (prefix) s = (kind==num_kind::hex ? "0x" : kind==num_kind::octal ? "0o" : "0b") + s;
            return s;
        }
        case num_kind::scientific: {
            std::ostringstream os; os << std::scientific << std::setprecision(precision<0?6:precision) << vnum(v);
            return os.str();
        }
        case num_kind::percent:
            return group_fixed(round_at(vnum(v)*100.0, precision<0?1:precision, rounding),
                               precision<0?1:precision, grouping) + "%";
        case num_kind::currency: {
            static const std::unordered_map<std::string,std::string> sym = {
                {"USD","$"},{"EUR","\xE2\x82\xAC"},{"GBP","\xC2\xA3"},{"JPY","\xC2\xA5"},
                {"CAD","C$"},{"AUD","A$"},{"INR","\xE2\x82\xB9"},{"CNY","\xC2\xA5"}};
            std::string code = unit.empty() ? "USD" : unit;
            std::string up = code;
            for (auto& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            auto it = sym.find(up);
            std::string s = it==sym.end() ? up + " " : it->second;
            double x = round_at(vnum(v), precision<0?2:precision, rounding);
            bool neg = x < 0;
            return (neg?"-":"") + s + group_fixed(std::fabs(x), precision<0?2:precision, grouping);
        }
        case num_kind::bytes_si: case num_kind::bytes_iec: {
            double div = kind==num_kind::bytes_iec ? 1024.0 : 1000.0;
            const char* sufs[] = {"B","KiB","MiB","GiB","TiB","PiB"};
            const char* sufd[] = {"B","kB","MB","GB","TB","PB"};
            double x = vnum(v); int i = 0;
            while (std::fabs(x) >= div && i < 5) { x /= div; ++i; }
            return fixed_str(round_at(x, precision<0?1:precision, rounding), precision<0?1:precision)
                   + " " + (kind==num_kind::bytes_iec ? sufs[i] : sufd[i]);
        }
        case num_kind::measure: {
            static const char* pre[] = {"n","u","m","","k","M","G","T"};
            double x = vnum(v); int i = 3;
            while (std::fabs(x) >= 1000.0 && i < 7) { x /= 1000.0; ++i; }
            while (std::fabs(x) > 0.0 && std::fabs(x) < 1.0 && i > 0) { x *= 1000.0; --i; }
            return fixed_str(round_at(x, precision<0?2:precision, rounding), precision<0?2:precision)
                   + " " + pre[i] + unit;
        }
        case num_kind::decimal:
            out = group_fixed(round_at(vnum(v), precision<0?2:precision, rounding),
                              precision<0?2:precision, grouping);
            break;
        case num_kind::plain:
        default:
            if (std::holds_alternative<std::int64_t>(v))
                out = grouping ? group_digits(std::to_string(std::get<std::int64_t>(v)))
                               : std::to_string(std::get<std::int64_t>(v));
            else if (std::holds_alternative<double>(v) && precision >= 0)
                out = group_fixed(round_at(vnum(v), precision, rounding), precision, grouping);
            else out = vstr(v);
            break;
        }
        if (pad_width > static_cast<int>(out.size()))
            out = std::string(pad_width - out.size(), pad_char) + out;
        return out;
    }
};

// ---------------------------------------------------------------------------
// MEMORY USAGE & BEHAVIOUR  -- the new mapdb / gencontainer memory feature
// ---------------------------------------------------------------------------
enum class eviction { none, lru, fifo };
enum class overflow { evict, spill, stream, throw_error };
struct memory_policy {
    std::size_t budget_bytes       = 64ull << 20;  // total RAM budget
    std::size_t cache_rows         = 50000;        // read-cache row cap
    gc::eviction eviction          = gc::eviction::lru;
    gc::overflow on_overflow       = gc::overflow::spill;
    std::string spill_dir;                         // default <store>/.spill
    std::size_t map_capacity_bytes = 0;            // per-table mapdb capacity
    std::size_t join_budget_bytes  = 0;            // 0 -> budget/4
    std::size_t scan_block_rows    = 4096;         // streaming / BNL block
    bool        track              = true;
    std::size_t effective_map_capacity() const {
        return map_capacity_bytes ? map_capacity_bytes
                                  : std::min<std::size_t>(budget_bytes, 64ull << 20);
    }
    std::size_t effective_join_budget() const {
        return join_budget_bytes ? join_budget_bytes : std::max<std::size_t>(budget_bytes / 4, 4096);
    }
};
struct memory_stats {
    std::size_t resident = 0, peak = 0;
    std::size_t evictions = 0, spills = 0, spill_reads = 0;
    std::size_t cache_hits = 0, cache_misses = 0;
    std::size_t joins_spilled = 0, joins_streamed = 0;
};
inline std::size_t row_bytes(const row& r) {
    std::size_t n = 48;
    for (auto& kv : r) {
        n += kv.first.size() + 24;
        if (std::holds_alternative<std::string>(kv.second)) n += std::get<std::string>(kv.second).size();
        else if (std::holds_alternative<blob>(kv.second))   n += std::get<blob>(kv.second).size();
        else n += 8;
    }
    return n;
}
inline void write_row(std::ostream& os, const row& r) {
    std::uint32_t n = static_cast<std::uint32_t>(r.size());
    os.write(reinterpret_cast<const char*>(&n), 4);
    for (auto& kv : r) {
        std::uint32_t l = static_cast<std::uint32_t>(kv.first.size());
        os.write(reinterpret_cast<const char*>(&l), 4);
        os.write(kv.first.data(), l);
        vt t = tag_of(kv.second);
        os.put(static_cast<char>(t));
        switch (t) {
        case vt::boolean: { char b = std::get<bool>(kv.second)?1:0; os.put(b); break; }
        case vt::integer: { std::int64_t x = std::get<std::int64_t>(kv.second);
                            os.write(reinterpret_cast<const char*>(&x), 8); break; }
        case vt::real:    { double x = std::get<double>(kv.second);
                            os.write(reinterpret_cast<const char*>(&x), 8); break; }
        case vt::text:    { const std::string& s = std::get<std::string>(kv.second);
                            l = static_cast<std::uint32_t>(s.size());
                            os.write(reinterpret_cast<const char*>(&l), 4); os.write(s.data(), l); break; }
        case vt::binary:  { const blob& b = std::get<blob>(kv.second);
                            l = static_cast<std::uint32_t>(b.size());
                            os.write(reinterpret_cast<const char*>(&l), 4);
                            os.write(reinterpret_cast<const char*>(b.data()), l); break; }
        default: break;
        }
    }
}
inline row read_row(std::istream& is) {
    row r; std::uint32_t n = 0;
    is.read(reinterpret_cast<char*>(&n), 4);
    for (std::uint32_t i = 0; i < n && is; ++i) {
        std::uint32_t l = 0; is.read(reinterpret_cast<char*>(&l), 4);
        std::string k(l, '\0'); if (l) is.read(&k[0], l);
        vt t = static_cast<vt>(is.get());
        value v;
        switch (t) {
        case vt::boolean: v = (is.get() != 0); break;
        case vt::integer: { std::int64_t x=0; is.read(reinterpret_cast<char*>(&x),8); v = x; break; }
        case vt::real:    { double x=0;       is.read(reinterpret_cast<char*>(&x),8); v = x; break; }
        case vt::text:    { is.read(reinterpret_cast<char*>(&l),4); std::string s(l,'\0');
                            if (l) is.read(&s[0],l);
                            v = std::move(s); break; }
        case vt::binary:  { is.read(reinterpret_cast<char*>(&l),4); blob b(l);
                            if (l) is.read(reinterpret_cast<char*>(b.data()),l);
                            v = std::move(b); break; }
        default: break;
        }
        r.emplace_back(std::move(k), std::move(v));
    }
    return r;
}
class memory_governor {
public:
    explicit memory_governor(memory_policy p) : pol_(p) {}
    const memory_policy& policy() const { return pol_; }
    memory_stats stats() const { return st_; }
    void set_spill_dir(const std::string& dir) { if (pol_.spill_dir.empty()) pol_.spill_dir = dir; }
    void note_join_spilled()  { ++st_.joins_spilled; }
    void note_join_streamed() { ++st_.joins_streamed; }
    bool reserve(std::size_t bytes) {
        if (!pol_.track) return true;
        while (st_.resident + bytes > pol_.budget_bytes && !order_.empty()) evict_one();
        if (st_.resident + bytes <= pol_.budget_bytes) { charge(bytes); return true; }
        return false;
    }
    void release(std::size_t bytes) {
        if (!pol_.track) return;
        st_.resident = bytes > st_.resident ? 0 : st_.resident - bytes;
    }
    std::optional<row> cache_get(const std::string& table, std::uint64_t id) {
        if (pol_.eviction == eviction::none) return std::nullopt;
        auto key = table + "#" + std::to_string(id);
        auto it = cache_.find(key);
        if (it == cache_.end()) { ++st_.cache_misses; return std::nullopt; }
        ++st_.cache_hits;
        if (pol_.eviction == eviction::lru) order_.splice(order_.end(), order_, it->second.pos);
        return it->second.data;
    }
    void cache_put(const std::string& table, std::uint64_t id, const row& r) {
        if (pol_.eviction == eviction::none) return;
        auto key = table + "#" + std::to_string(id);
        if (cache_.count(key)) return;
        std::size_t bytes = row_bytes(r);
        while ((st_.resident + bytes > pol_.budget_bytes || cache_.size() >= pol_.cache_rows)
               && !order_.empty())
            evict_one();
        if (st_.resident + bytes > pol_.budget_bytes) return;
        order_.push_back(key);
        cache_.emplace(key, entry{r, std::prev(order_.end()), bytes});
        charge(bytes);
    }
    void cache_drop_table(const std::string& table) {
        for (auto it = order_.begin(); it != order_.end();) {
            if (it->rfind(table + "#", 0) == 0) {
                auto e = cache_.find(*it);
                if (e != cache_.end()) { release(e->second.bytes); cache_.erase(e); }
                it = order_.erase(it);
            } else ++it;
        }
    }
    std::uint64_t spill_write(const std::string& tag, const row& r) {
        spill_file& sf = spill(tag);
        sf.out.seekp(0, std::ios::end);
        std::uint64_t off = static_cast<std::uint64_t>(sf.out.tellp());
        write_row(sf.out, r);
        sf.out.flush();
        sf.index[sf.next++] = off;
        ++st_.spills;
        return sf.next - 1;
    }
    row spill_read(const std::string& tag, std::uint64_t handle) {
        spill_file& sf = spill(tag);
        auto it = sf.index.find(handle);
        if (it == sf.index.end()) throw gc_error("spill handle lost: " + tag);
        // fresh read handle per read: always sees every flushed write
        std::ifstream in(sf.path, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(it->second));
        ++st_.spill_reads;
        return read_row(in);
    }
    std::vector<std::uint64_t> spill_handles(const std::string& tag) {
        std::vector<std::uint64_t> h;
        auto it = spills_.find(tag);
        if (it != spills_.end()) for (auto& kv : it->second.index) h.push_back(kv.first);
        std::sort(h.begin(), h.end());
        return h;
    }
    void spill_clear(const std::string& tag) {
        auto it = spills_.find(tag);
        if (it == spills_.end()) return;
        it->second.out.close();
        std::error_code ec; fs::remove(it->second.path, ec);
        spills_.erase(it);
    }
    ~memory_governor() {
        for (auto& kv : spills_) {
            kv.second.out.close();
            std::error_code ec; fs::remove(kv.second.path, ec);
        }
    }
private:
    struct entry { row data; std::list<std::string>::iterator pos; std::size_t bytes; };
    struct spill_file {
        std::string path; std::ofstream out;
        std::unordered_map<std::uint64_t, std::uint64_t> index;
        std::uint64_t next = 0;
    };
    void charge(std::size_t b) { st_.resident += b; st_.peak = std::max(st_.peak, st_.resident); }
    void evict_one() {
        std::string key = order_.front();
        order_.pop_front();
        auto it = cache_.find(key);
        if (it != cache_.end()) { release(it->second.bytes); cache_.erase(it); }
        ++st_.evictions;
    }
    spill_file& spill(const std::string& tag) {
        auto it = spills_.find(tag);
        if (it != spills_.end()) return it->second;
        std::string dir = pol_.spill_dir.empty() ? std::string(".") : pol_.spill_dir;
        std::error_code ec; fs::create_directories(dir, ec);
        spill_file sf;
        sf.path = dir + "/gc_spill_" + tag + "_" +
                  std::to_string(reinterpret_cast<std::uintptr_t>(this)) + ".tmp";
        sf.out.open(sf.path, std::ios::binary | std::ios::trunc);
        if (!sf.out.is_open()) throw gc_error("cannot open spill file in " + dir);
        return spills_.emplace(tag, std::move(sf)).first->second;
    }
    memory_policy pol_;
    memory_stats  st_;
    std::list<std::string> order_;
    std::unordered_map<std::string, entry> cache_;
    std::unordered_map<std::string, spill_file> spills_;
};

// ---------------------------------------------------------------------------
// SCHEMA -- WebTableSystem-compatible, kept in SEPARATE files from table data:
//   <store>/<table>.schema  (definition)   <store>/<table>.table  (records)
// ---------------------------------------------------------------------------
enum class col_type { text, integer, unsigned_, decimal, boolean, date, time, picture, blob };
inline std::string type_name(col_type t) {
    switch (t) {
    case col_type::integer:   return "Integer";
    case col_type::unsigned_: return "Unsigned";
    case col_type::decimal:   return "Decimal";
    case col_type::boolean:   return "Bool";
    case col_type::date:      return "Date";
    case col_type::time:      return "Time";
    case col_type::picture:   return "Picture";
    case col_type::blob:      return "Blob";
    default:                  return "Text";
    }
}
inline col_type type_from_name(const std::string& n) {
    std::string s = n;
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s=="integer"||s=="int")  return col_type::integer;
    if (s=="unsigned")           return col_type::unsigned_;
    if (s=="decimal"||s=="real"||s=="double"||s=="float") return col_type::decimal;
    if (s=="bool"||s=="boolean") return col_type::boolean;
    if (s=="date")               return col_type::date;
    if (s=="time")               return col_type::time;
    if (s=="picture")            return col_type::picture;
    if (s=="blob"||s=="binary")  return col_type::blob;
    return col_type::text;
}
struct relationship { std::string target_table, target_column; bool fuzzy = false; };
struct column {
    std::string name;
    col_type    type      = col_type::text;
    int         width     = 0;
    int         precision = -1;
    round_mode  rounding  = round_mode::nearest;
    bool        key       = false;
    std::string format_spec;
    std::optional<relationship> ref;
    column() = default;
    column(std::string n, col_type t = col_type::text) : name(std::move(n)), type(t) {}
    column& as_key()                   { key = true; return *this; }
    column& set_width(int w)           { width = w; return *this; }
    column& set_precision(int p)       { precision = p; return *this; }
    column& set_rounding(round_mode m) { rounding = m; return *this; }
    column& fmt(std::string spec)      { format_spec = std::move(spec); return *this; }
    column& references(std::string table, std::string col, bool fuzzy = false) {
        ref = relationship{std::move(table), std::move(col), fuzzy}; return *this;
    }
};
struct table_schema {
    std::string name;
    std::vector<column> columns;
    std::string separator = ",";
    std::vector<std::string> comments;
    const column* find(const std::string& n) const {
        for (auto& c : columns) if (c.name == n) return &c;
        return nullptr;
    }
    int index_of(const std::string& n) const {
        for (std::size_t i = 0; i < columns.size(); ++i)
            if (columns[i].name == n) return static_cast<int>(i);
        return -1;
    }
    const column* key_col() const {
        for (auto& c : columns) if (c.key) return &c;
        return nullptr;
    }
};
inline std::string join(const std::vector<std::string>& parts, const std::string& sep) {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) { if (i) out += sep; out += parts[i]; }
    return out;
}
inline std::vector<std::string> split_ws_quoted(const std::string& line) {
    std::vector<std::string> out; std::string cur; bool q = false;
    for (char c : line) {
        if (c == '"') { q = !q; continue; }
        if (!q && (c==' '||c=='\t')) { if (!cur.empty()) { out.push_back(cur); cur.clear(); } }
        else cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
inline std::vector<std::string> split_quoted(const std::string& line, const std::string& sep, char quote = '"') {
    std::vector<std::string> out; std::string cur; bool q = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (q && c == quote) {
            if (i + 1 < line.size() && line[i+1] == quote) { cur.push_back(quote); ++i; }
            else q = false;
        } else if (!q && c == quote) {
            q = true;
        } else if (!q && line.compare(i, sep.size(), sep) == 0) {
            out.push_back(cur); cur.clear(); i += sep.size() - 1;
        } else cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}
inline std::string quote_field(const std::string& s, const std::string& sep, char quote = '"') {
    bool need = s.find(sep) != std::string::npos || s.find(quote) != std::string::npos
             || s.find('\n') != std::string::npos || s.find('\r') != std::string::npos;
    if (!need) return s;
    std::string out(1, quote);
    for (char c : s) { if (c == quote) out.push_back(quote); out.push_back(c); }
    out.push_back(quote);
    return out;
}
inline value coerce(const std::string& text, col_type t) {
    switch (t) {
    case col_type::integer: case col_type::unsigned_: return value{vint(detect(text))};
    case col_type::decimal:  return value{vnum(detect(text))};
    case col_type::boolean:  return value{vbool(detect(text))};
    default:                 return value{text};
    }
}
inline std::string write_schema(const table_schema& s, bool with_marker = true) {
    std::ostringstream os;
    for (auto& c : s.comments) os << "# " << c << "\n";
    os << "Table " << s.name << "\n";
    if (s.separator != ",") os << "Separator " << s.separator << "\n";
    os << "Columns\n";
    for (auto& c : s.columns) {
        os << c.name << " " << type_name(c.type);
        if (c.key)            os << " Key";
        if (c.width)          os << " Width=" << c.width;
        if (c.precision >= 0) os << " Precision=" << c.precision;
        if (c.type == col_type::decimal && c.precision >= 0)
            os << " Rounding=" << (c.rounding==round_mode::up ? "Up"
                                 : c.rounding==round_mode::down ? "Down" : "Nearest");
        if (!c.format_spec.empty()) os << " Format=\"" << c.format_spec << "\"";
        if (c.ref) {
            os << " Ref=" << c.ref->target_table << "." << c.ref->target_column;
            if (c.ref->fuzzy) os << " Fuzzy";
        }
        os << "\n";
    }
    if (with_marker) os << "***\n";
    return os.str();
}
struct webtable_file {
    std::vector<table_schema> schemas;
    std::unordered_map<std::string, std::vector<row>> data;
};
inline webtable_file parse_webtable(const std::string& text) {
    webtable_file wf;
    std::istringstream is(text);
    std::string line;
    table_schema* cur = nullptr;
    bool in_columns = false, in_data = false;
    while (std::getline(is, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (cur && !in_data) cur->comments.push_back(trim(line.substr(1)));
            continue;
        }
        if (line.compare(0, 6, "Table ") == 0) {
            wf.schemas.emplace_back();
            cur = &wf.schemas.back();
            cur->name = trim(line.substr(6));
            in_columns = false; in_data = false;
            continue;
        }
        if (!cur) continue;
        if (line.compare(0, 10, "Separator ") == 0 && !in_data) {
            cur->separator = trim(line.substr(10));
            if (cur->separator.size() >= 2 && cur->separator.front()=='"' && cur->separator.back()=='"')
                cur->separator = cur->separator.substr(1, cur->separator.size()-2);
            continue;
        }
        if (line == "Columns") { in_columns = true; continue; }
        if (line == "***")     { in_columns = false; in_data = true; continue; }
        if (in_columns) {
            auto toks = split_ws_quoted(line);
            if (toks.size() < 2) continue;
            column c(toks[0], type_from_name(toks[1]));
            for (std::size_t i = 2; i < toks.size(); ++i) {
                const std::string& t = toks[i];
                if (t == "Key") c.key = true;
                else if (t == "Fuzzy") { if (c.ref) c.ref->fuzzy = true; }
                else if (t.compare(0,6,"Width=")==0)      c.width = std::atoi(t.c_str()+6);
                else if (t.compare(0,10,"Precision=")==0) c.precision = std::atoi(t.c_str()+10);
                else if (t.compare(0,9,"Rounding=")==0) {
                    std::string r = t.substr(9);
                    c.rounding = r=="Up" ? round_mode::up : r=="Down" ? round_mode::down : round_mode::nearest;
                }
                else if (t.compare(0,7,"Format=")==0) c.format_spec = t.substr(7);
                else if (t.compare(0,4,"Ref=")==0) {
                    auto dot = t.find('.');
                    if (dot != std::string::npos)
                        c.ref = relationship{t.substr(4, dot-4), t.substr(dot+1), false};
                }
            }
            cur->columns.push_back(std::move(c));
            continue;
        }
        if (in_data) {
            auto fields = split_quoted(line, cur->separator);
            row r;
            for (std::size_t i = 0; i < fields.size() && i < cur->columns.size(); ++i)
                r.emplace_back(cur->columns[i].name, coerce(fields[i], cur->columns[i].type));
            wf.data[cur->name].push_back(std::move(r));
        }
    }
    return wf;
}
inline std::string write_webtable(const std::vector<table_schema>& schemas,
                                  const std::unordered_map<std::string, std::vector<row>>& data) {
    std::ostringstream os;
    for (auto& s : schemas) {
        os << write_schema(s);
        auto it = data.find(s.name);
        if (it != data.end())
            for (auto& r : it->second) {
                std::vector<std::string> fields;
                for (auto& c : s.columns) fields.push_back(quote_field(rstr(r, c.name), s.separator));
                os << join(fields, s.separator) << "\n";
            }
        os << "\n";
    }
    return os.str();
}
inline int levenshtein(const std::string& a, const std::string& b) {
    std::vector<int> prev(b.size()+1), cur(b.size()+1);
    for (std::size_t j = 0; j <= b.size(); ++j) prev[j] = static_cast<int>(j);
    for (std::size_t i = 1; i <= a.size(); ++i) {
        cur[0] = static_cast<int>(i);
        for (std::size_t j = 1; j <= b.size(); ++j) {
            int cost = a[i-1] == b[j-1] ? 0 : 1;
            cur[j] = std::min({prev[j]+1, cur[j-1]+1, prev[j-1]+cost});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

// POD RECORD -- trivially copyable so it can live inside mapdb::Storage<T>
#ifndef GC_MAX_COLS
#define GC_MAX_COLS 24
#endif
#ifndef GC_SLOT_BYTES
#define GC_SLOT_BYTES 80
#endif
struct pod_row {
    std::uint64_t id;
    std::uint64_t stamp;
    std::uint8_t  live;                     // 0 empty | 1 live | 2 tombstone
    std::uint8_t  pad[7];
    char slot[GC_MAX_COLS][GC_SLOT_BYTES];
};
static_assert(std::is_trivially_copyable<pod_row>::value,
              "pod_row must stay trivially copyable for mapdb::Storage");
inline pod_row encode_pod(const table_schema& s, std::uint64_t id, std::uint64_t stamp,
                          std::uint8_t live, const row& r) {
    pod_row p{};
    p.id = id; p.stamp = stamp; p.live = live;
    for (std::size_t i = 0; i < s.columns.size() && i < GC_MAX_COLS; ++i) {
        const value* v = rget(r, s.columns[i].name);
        if (!v) continue;
        char* dst = p.slot[i];
        switch (s.columns[i].type) {
        case col_type::integer: case col_type::unsigned_: case col_type::boolean: {
            std::int64_t x = vint(*v); std::memcpy(dst, &x, sizeof x); break;
        }
        case col_type::decimal: { double x = vnum(*v); std::memcpy(dst, &x, sizeof x); break; }
        case col_type::blob: {
            if (std::holds_alternative<blob>(*v)) {
                const blob& b = std::get<blob>(*v);
                std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(b.size(), GC_SLOT_BYTES-4));
                std::memcpy(dst, &n, 4); std::memcpy(dst+4, b.data(), n);
            }
            break;
        }
        default: {
            std::string t = vstr(*v);
            std::strncpy(dst, t.c_str(), GC_SLOT_BYTES-1);
            dst[GC_SLOT_BYTES-1] = '\0';
        }
        }
    }
    return p;
}
inline row decode_pod(const table_schema& s, const pod_row& p) {
    row r;
    for (std::size_t i = 0; i < s.columns.size() && i < GC_MAX_COLS; ++i) {
        const char* src = p.slot[i];
        value v;
        switch (s.columns[i].type) {
        case col_type::integer: case col_type::unsigned_: {
            std::int64_t x = 0; std::memcpy(&x, src, sizeof x); v = x; break;
        }
        case col_type::boolean: { std::int64_t x = 0; std::memcpy(&x, src, sizeof x); v = (x != 0); break; }
        case col_type::decimal: { double x = 0; std::memcpy(&x, src, sizeof x); v = x; break; }
        case col_type::blob: {
            std::uint32_t n = 0; std::memcpy(&n, src, 4);
            if (n > GC_SLOT_BYTES-4) n = 0;
            blob b(n); if (n) std::memcpy(b.data(), src+4, n); v = std::move(b); break;
        }
        default: v = std::string(src); break;
        }
        r.emplace_back(s.columns[i].name, std::move(v));
    }
    return r;
}

// ---------------------------------------------------------------------------
// STORAGE BACKENDS
// ---------------------------------------------------------------------------
struct istore {
    virtual ~istore() = default;
    virtual std::string kind() const = 0;
    virtual void create_table(const table_schema& s) = 0;
    virtual void evolve_schema(const table_schema& s) = 0;
    virtual bool has_table(const std::string& n) const = 0;
    virtual std::vector<std::string> tables() const = 0;
    virtual table_schema schema(const std::string& n) const = 0;
    virtual std::uint64_t insert(const std::string& t, const row& r) = 0;
    virtual bool update(const std::string& t, std::uint64_t id, const row& r) = 0;
    virtual bool remove(const std::string& t, std::uint64_t id) = 0;
    virtual std::optional<row> get(const std::string& t, std::uint64_t id) = 0;
    virtual std::size_t count(const std::string& t) = 0;
    virtual void scan(const std::string& t,
                      const std::function<bool(std::uint64_t, const row&)>& cb) = 0;
    virtual std::vector<std::uint64_t> find(const std::string& t, const std::string& col,
                                            const value& v) = 0;
    virtual void flush() = 0;
};
struct pod_sink {
    virtual ~pod_sink() = default;
    virtual void append(const pod_row& p) = 0;
    virtual pod_row read_at(std::size_t ordinal) = 0;
    virtual std::size_t size() = 0;
    virtual void flush() = 0;
    virtual bool rewritable() const { return false; }
    virtual void rewrite(const std::vector<pod_row>&) {}
};
struct ram_pod_sink : pod_sink {
    std::vector<pod_row> pods;
    void append(const pod_row& p) override { pods.push_back(p); }
    void flush() override {}
    pod_row read_at(std::size_t o) override { return pods.at(o); }
    std::size_t size() override { return pods.size(); }
    bool rewritable() const override { return true; }
    void rewrite(const std::vector<pod_row>& v) override { pods = v; }
};
struct file_pod_sink : pod_sink {
    struct header { char magic[8]; std::uint64_t capacity, rowsize, used; };
    std::string path;
    std::fstream io;
    header hdr{};
    file_pod_sink(const std::string& p, std::size_t capacity_bytes) : path(p) {
        std::size_t cap = std::max<std::size_t>(1, capacity_bytes / sizeof(pod_row));
        bool exists = fs::exists(path);
        if (!exists) { std::ofstream create(path, std::ios::binary); }
        io.open(path, std::ios::in | std::ios::out | std::ios::binary);
        if (!io.is_open()) throw gc_error("cannot open table file: " + path);
        if (!exists) {
            std::memcpy(hdr.magic, "GCMAP001", 8);
            hdr.capacity = cap; hdr.rowsize = sizeof(pod_row); hdr.used = 0;
            io.write(reinterpret_cast<const char*>(&hdr), sizeof hdr);
            io.flush();
        } else {
            io.read(reinterpret_cast<char*>(&hdr), sizeof hdr);
            if (std::memcmp(hdr.magic, "GCMAP001", 8) != 0)
                throw gc_error("not a gencontainer/mapdb table file: " + path);
            if (hdr.rowsize != sizeof(pod_row))
                throw gc_error("record layout mismatch in " + path +
                               " (GC_MAX_COLS/GC_SLOT_BYTES changed); rebuild the table");
        }
    }
    void append(const pod_row& p) override {
        if (hdr.used >= hdr.capacity)
            throw gc_error("table file full: " + path +
                           " -- raise memory_policy.map_capacity_bytes");
        io.seekp(static_cast<std::streamoff>(sizeof(hdr) + hdr.used * hdr.rowsize));
        io.write(reinterpret_cast<const char*>(&p), sizeof p);
        ++hdr.used;
        io.seekp(0);
        io.write(reinterpret_cast<const char*>(&hdr), sizeof hdr);
        io.flush();
    }
    pod_row read_at(std::size_t o) override {
        if (o >= hdr.used) throw gc_error("pod ordinal out of range");
        pod_row p{};
        io.seekg(static_cast<std::streamoff>(sizeof(hdr) + o * hdr.rowsize));
        io.read(reinterpret_cast<char*>(&p), sizeof p);
        return p;
    }
    std::size_t size() override { return hdr.used; }
    void flush() override { io.flush(); }
    bool rewritable() const override { return true; }
    void rewrite(const std::vector<pod_row>& v) override {
        io.close();
        io.open(path, std::ios::out | std::ios::binary | std::ios::trunc);
        hdr.used = v.size();
        io.write(reinterpret_cast<const char*>(&hdr), sizeof hdr);
        for (auto& p : v) io.write(reinterpret_cast<const char*>(&p), sizeof p);
        io.flush(); io.close();
        io.open(path, std::ios::in | std::ios::out | std::ios::binary);
        io.seekg(0); io.read(reinterpret_cast<char*>(&hdr), sizeof hdr);
    }
};
#if GC_HAS_MAPDB
// Real mapdb backend: one mapdb::Storage<pod_row> per table; capacity comes
// from gc::memory_policy -- the memory feature wired straight into mapdb.
struct mapdb_pod_sink : pod_sink {
    mapdb::Storage<pod_row> st;
    std::vector<pod_row*> ptrs;
    bool dirty = true;
    mapdb_pod_sink(const std::string& path, std::size_t capacity_bytes)
        : st(path, capacity_bytes) {
        st.addHashIndex(&pod_row::id);
    }
    void refresh() { if (dirty) { ptrs = st.all(); dirty = false; } }
    void append(const pod_row& p) override { st.insert(p); dirty = true; }
    pod_row read_at(std::size_t o) override { refresh(); return *ptrs.at(o); }
    std::size_t size() override { refresh(); return ptrs.size(); }
    void flush() override { st.flush(); }
};
#endif
// native store: separate .schema and .table files per table
class map_store : public istore {
public:
    map_store(const std::string& dir, memory_governor& gov) : dir_(dir), gov_(gov) {
        if (!dir_.empty()) {
            fs::create_directories(dir_);
            for (auto& e : fs::directory_iterator(dir_)) {
                if (e.path().extension() != ".schema") continue;
                std::ifstream in(e.path());
                std::stringstream ss; ss << in.rdbuf();
                for (auto& s : parse_webtable(ss.str()).schemas) open_table(s, false);
            }
        }
    }
    std::string kind() const override {
#if GC_HAS_MAPDB
        return dir_.empty() ? "memory" : "mapdb";
#else
        return dir_.empty() ? "memory" : "mapdb(portable)";
#endif
    }
    void create_table(const table_schema& s) override {
        if (tables_.count(s.name)) throw gc_error("table exists: " + s.name);
        if (s.columns.size() > GC_MAX_COLS) throw gc_error("too many columns (GC_MAX_COLS)");
        open_table(s, true);
    }
    void evolve_schema(const table_schema& s) override {
        auto it = tables_.find(s.name);
        if (it == tables_.end()) { create_table(s); return; }
        if (s.columns.size() > GC_MAX_COLS) throw gc_error("too many columns (GC_MAX_COLS)");
        it->second.schema = s;
        write_schema_file(s);
        rebuild_column_index(it->second);
    }
    bool has_table(const std::string& n) const override { return tables_.count(n) != 0; }
    std::vector<std::string> tables() const override {
        std::vector<std::string> out;
        for (auto& kv : tables_) out.push_back(kv.first);
        std::sort(out.begin(), out.end());
        return out;
    }
    table_schema schema(const std::string& n) const override { return at(n).schema; }
    std::uint64_t insert(const std::string& t, const row& r) override {
        table& tb = at(t);
        std::uint64_t id = ++tb.next_id;
        pod_row p = encode_pod(tb.schema, id, ++tick_, 1, r);
        std::size_t ord = tb.sink->size();
        tb.sink->append(p);
        tb.latest[id] = {++tb.stamp_seq, ord};
        index_add(tb, id, r);
        gov_.cache_drop_table(t);
        return id;
    }
    bool update(const std::string& t, std::uint64_t id, const row& r) override {
        table& tb = at(t);
        auto it = tb.latest.find(id);
        if (it == tb.latest.end()) return false;
        row merged = decode_pod(tb.schema, tb.sink->read_at(it->second.second));
        for (auto& kv : r) rset(merged, kv.first, kv.second);
        index_remove(tb, id);
        pod_row p = encode_pod(tb.schema, id, ++tick_, 1, merged);
        std::size_t ord = tb.sink->size();
        tb.sink->append(p);
        it->second = {++tb.stamp_seq, ord};
        index_add(tb, id, merged);
        gov_.cache_drop_table(t);
        return true;
    }
    bool remove(const std::string& t, std::uint64_t id) override {
        table& tb = at(t);
        auto it = tb.latest.find(id);
        if (it == tb.latest.end()) return false;
        index_remove(tb, id);
        pod_row p = encode_pod(tb.schema, id, ++tick_, 2, {});
        tb.sink->append(p);
        tb.latest.erase(it);
        gov_.cache_drop_table(t);
        return true;
    }
    std::optional<row> get(const std::string& t, std::uint64_t id) override {
        if (auto c = gov_.cache_get(t, id)) return c;
        table& tb = at(t);
        auto it = tb.latest.find(id);
        if (it == tb.latest.end()) return std::nullopt;
        row r = decode_pod(tb.schema, tb.sink->read_at(it->second.second));
        gov_.cache_put(t, id, r);
        return r;
    }
    std::size_t count(const std::string& t) override { return at(t).latest.size(); }
    void scan(const std::string& t,
              const std::function<bool(std::uint64_t, const row&)>& cb) override {
        table& tb = at(t);
        std::vector<std::uint64_t> ids;
        ids.reserve(tb.latest.size());
        for (auto& kv : tb.latest) ids.push_back(kv.first);
        std::sort(ids.begin(), ids.end());
        for (std::uint64_t id : ids) {                    // streaming: no cache charge
            row r = decode_pod(tb.schema, tb.sink->read_at(tb.latest[id].second));
            if (!cb(id, r)) break;
        }
    }
    std::vector<std::uint64_t> find(const std::string& t, const std::string& col,
                                    const value& v) override {
        table& tb = at(t);
        auto ci = tb.colidx.find(col);
        if (ci != tb.colidx.end()) {
            auto k = ci->second.find(vstr(v));
            return k == ci->second.end() ? std::vector<std::uint64_t>{} : k->second;
        }
        std::vector<std::uint64_t> out;
        scan(t, [&](std::uint64_t id, const row& r) {
            if (rstr(r, col) == vstr(v)) out.push_back(id);
            return true;
        });
        return out;
    }
    void flush() override {
        for (auto& kv : tables_) {
            kv.second.sink->flush();
            write_schema_file(kv.second.schema);
        }
    }
    void compact(const std::string& t) {
        table& tb = at(t);
        if (!tb.sink->rewritable()) return;
        std::vector<pod_row> live;
        for (auto& kv : tb.latest) live.push_back(tb.sink->read_at(kv.second.second));
        tb.sink->rewrite(live);
        rebuild_all_indexes(tb);
    }
private:
    struct table {
        table_schema schema;
        std::unique_ptr<pod_sink> sink;
        std::unordered_map<std::uint64_t, std::pair<std::uint64_t, std::size_t>> latest;
        std::unordered_map<std::string, std::unordered_map<std::string, std::vector<std::uint64_t>>> colidx;
        std::uint64_t next_id = 0, stamp_seq = 0;
        bool indexed = true;
    };
    table& at(const std::string& n) {
        auto it = tables_.find(n);
        if (it == tables_.end()) throw gc_error("no such table: " + n);
        return it->second;
    }
    const table& at(const std::string& n) const {
        auto it = tables_.find(n);
        if (it == tables_.end()) throw gc_error("no such table: " + n);
        return it->second;
    }
    void write_schema_file(const table_schema& s) {
        if (dir_.empty()) return;
        std::ofstream out(dir_ + "/" + s.name + ".schema");
        out << write_schema(s);
    }
    void open_table(const table_schema& s, bool fresh) {
        table tb;
        tb.schema = s;
        std::size_t cap = gov_.policy().effective_map_capacity();
        if (dir_.empty()) tb.sink.reset(new ram_pod_sink());
#if GC_HAS_MAPDB
        else tb.sink.reset(new mapdb_pod_sink(dir_ + "/" + s.name + ".table", cap));
#else
        else tb.sink.reset(new file_pod_sink(dir_ + "/" + s.name + ".table", cap));
#endif
        if (fresh) write_schema_file(s);
        rebuild_all_indexes(tb);
        tables_.emplace(s.name, std::move(tb));
    }
    void rebuild_all_indexes(table& tb) {
        tb.latest.clear(); tb.colidx.clear(); tb.next_id = 0; tb.stamp_seq = 0;
        std::size_t n = tb.sink->size();
        for (std::size_t o = 0; o < n; ++o) {
            pod_row p = tb.sink->read_at(o);
            if (p.live == 1)      tb.latest[p.id] = {++tb.stamp_seq, o};
            else if (p.live == 2) tb.latest.erase(p.id);
            tb.next_id = std::max(tb.next_id, p.id);
        }
        rebuild_column_index(tb);
    }
    void rebuild_column_index(table& tb) {
        tb.colidx.clear();
        std::size_t est = tb.latest.size() * 96;
        tb.indexed = gov_.reserve(est);
        if (!tb.indexed) {
            if (gov_.policy().on_overflow == overflow::throw_error)
                throw memory_error("index budget exceeded for table " + tb.schema.name);
            return;                                   // stream behaviour: scan-based find
        }
        for (auto& kv : tb.latest) {
            row r = decode_pod(tb.schema, tb.sink->read_at(kv.second.second));
            index_add(tb, kv.first, r);
        }
    }
    void index_add(table& tb, std::uint64_t id, const row& r) {
        if (!tb.indexed) return;
        for (auto& c : tb.schema.columns)
            tb.colidx[c.name][rstr(r, c.name)].push_back(id);
    }
    void index_remove(table& tb, std::uint64_t id) {
        if (!tb.indexed) return;
        for (auto& ci : tb.colidx)
            for (auto& kv : ci.second) {
                auto& v = kv.second;
                v.erase(std::remove(v.begin(), v.end(), id), v.end());
            }
    }
    std::string dir_;
    memory_governor& gov_;
    std::unordered_map<std::string, table> tables_;
    std::uint64_t tick_ = 0;
};

// ---------------------------------------------------------------------------
// UNIVERSAL DB BACKEND -- every udb engine can back a GenContainer:
//   memory|sqlite|mysql|postgresql|oracle|csv|json|xml|yaml|ini
// ---------------------------------------------------------------------------
#if GC_HAS_UDB
inline udb::Row gc_to_udb(const row& r) {
    udb::Row out;
    for (auto& kv : r) {
        const value& v = kv.second;
        if (std::holds_alternative<std::monostate>(v))      out[kv.first] = std::monostate{};
        else if (std::holds_alternative<bool>(v))           out[kv.first] = std::get<bool>(v);
        else if (std::holds_alternative<std::int64_t>(v))   out[kv.first] = static_cast<long long>(std::get<std::int64_t>(v));
        else if (std::holds_alternative<double>(v))         out[kv.first] = std::get<double>(v);
        else if (std::holds_alternative<std::string>(v))    out[kv.first] = std::get<std::string>(v);
        else                                                out[kv.first] = std::get<blob>(v);
    }
    return out;
}
inline row udb_to_gc(const udb::Row& r) {
    row out;
    for (auto& kv : r) {
        if (kv.first == "__gc_id") continue;
        const auto& v = kv.second;
        if (std::holds_alternative<std::monostate>(v))        out.emplace_back(kv.first, value{});
        else if (std::holds_alternative<int>(v))              out.emplace_back(kv.first, value{static_cast<std::int64_t>(std::get<int>(v))});
        else if (std::holds_alternative<long long>(v))        out.emplace_back(kv.first, value{static_cast<std::int64_t>(std::get<long long>(v))});
        else if (std::holds_alternative<double>(v))           out.emplace_back(kv.first, value{std::get<double>(v)});
        else if (std::holds_alternative<bool>(v))             out.emplace_back(kv.first, value{std::get<bool>(v)});
        else if (std::holds_alternative<std::string>(v))      out.emplace_back(kv.first, value{std::get<std::string>(v)});
        else out.emplace_back(kv.first, value{std::get<std::vector<std::uint8_t>>(v)});
    }
    return out;
}
inline std::string sql_literal(const value& v) {
    if (std::holds_alternative<std::string>(v)) {
        std::string s = std::get<std::string>(v), out = "'";
        for (char c : s) { if (c == '\'') out += '\''; out += c; }
        return out + "'";
    }
    if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "1" : "0";
    return vstr(v);
}
class udb_store : public istore {
public:
    udb_store(const std::string& driver, const std::string& conn, const std::string& meta_dir)
        : driver_(driver), db_(udb::db(driver, conn)), meta_(meta_dir) {
        if (!meta_.empty()) {
            fs::create_directories(meta_);
            for (auto& e : fs::directory_iterator(meta_)) {
                if (e.path().extension() != ".schema") continue;
                std::ifstream in(e.path());
                std::stringstream ss; ss << in.rdbuf();
                for (auto& s : parse_webtable(ss.str()).schemas) schemas_[s.name] = s;
            }
        }
    }
    std::string kind() const override { return driver_; }
    void create_table(const table_schema& s) override {
        std::vector<std::pair<std::string, std::string>> cols;
        cols.emplace_back("__gc_id", "BIGINT");
        for (auto& c : s.columns) {
            std::string t = "TEXT";
            switch (c.type) {
            case col_type::integer: case col_type::unsigned_: t = "BIGINT"; break;
            case col_type::decimal: t = "DOUBLE";  break;
            case col_type::boolean: t = "BOOLEAN"; break;
            case col_type::date:    t = "DATE";    break;
            case col_type::time:    t = "TIME";    break;
            case col_type::blob:    t = "BLOB";    break;
            default: break;
            }
            cols.emplace_back(c.name, t);
        }
        db_.table(s.name).create(cols);
        schemas_[s.name] = s;
        save_meta(s);
    }
    void evolve_schema(const table_schema& s) override {
        if (!schemas_.count(s.name)) { create_table(s); return; }
        schemas_[s.name] = s; save_meta(s);
    }
    bool has_table(const std::string& n) const override { return schemas_.count(n) != 0; }
    std::vector<std::string> tables() const override {
        std::vector<std::string> out;
        for (auto& kv : schemas_) out.push_back(kv.first);
        std::sort(out.begin(), out.end());
        return out;
    }
    table_schema schema(const std::string& n) const override {
        auto it = schemas_.find(n);
        if (it == schemas_.end()) throw gc_error("no such table: " + n);
        return it->second;
    }
    std::uint64_t insert(const std::string& t, const row& r) override {
        std::uint64_t id = ++seq_;
        udb::Row ur = gc_to_udb(r);
        ur["__gc_id"] = static_cast<long long>(id);
        db_.table(t).insert(ur);
        return id;
    }
    bool update(const std::string& t, std::uint64_t id, const row& r) override {
        db_.table(t).update(gc_to_udb(r), "__gc_id = " + std::to_string(id));
        return true;
    }
    bool remove(const std::string& t, std::uint64_t id) override {
        db_.table(t).remove("__gc_id = " + std::to_string(id));
        return true;
    }
    std::optional<row> get(const std::string& t, std::uint64_t id) override {
        auto res = db_.table(t).where("__gc_id = " + std::to_string(id)).select("*").execute();
        row r = res.first();
        if (r.empty()) return std::nullopt;
        return udb_to_gc(r);
    }
    std::size_t count(const std::string& t) override { return db_.table(t).count(); }
    void scan(const std::string& t,
              const std::function<bool(std::uint64_t, const row&)>& cb) override {
        auto res = db_.table(t).select("*").execute();
        for (auto& ur : res) {
            std::uint64_t id = 0;
            auto it = ur.find("__gc_id");
            if (it != ur.end()) id = static_cast<std::uint64_t>(udb::value_to_int(it->second));
            if (!cb(id, udb_to_gc(ur))) break;
        }
    }
    std::vector<std::uint64_t> find(const std::string& t, const std::string& col,
                                    const value& v) override {
        std::vector<std::uint64_t> out;
        auto res = db_.table(t).where(col + " = " + sql_literal(v)).select("*").execute();
        for (auto& ur : res) {
            auto it = ur.find("__gc_id");
            if (it != ur.end()) out.push_back(static_cast<std::uint64_t>(udb::value_to_int(it->second)));
        }
        return out;
    }
    void flush() override { for (auto& kv : schemas_) save_meta(kv.second); }
private:
    void save_meta(const table_schema& s) {
        if (meta_.empty()) return;
        std::ofstream out(meta_ + "/" + s.name + ".schema");
        out << write_schema(s);
    }
    std::string driver_;
    udb::Database db_;
    std::string meta_;
    std::unordered_map<std::string, table_schema> schemas_;
    std::uint64_t seq_ = 0;
};
#endif // GC_HAS_UDB

// ---------------------------------------------------------------------------
// minimal JSON (import + sync state); full fidelity via Entity Editor if present
// ---------------------------------------------------------------------------
struct jval {
    enum class kind { nul, boolean, number, string, array, object } k = kind::nul;
    bool b = false; double num = 0; std::string str;
    std::vector<jval> arr;
    std::vector<std::pair<std::string, jval>> obj;
};
inline std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8]; std::snprintf(buf, sizeof buf, "\\u%04x", c); out += buf;
            } else out += c;
        }
    }
    return out;
}
class json_parser {
public:
    explicit json_parser(const std::string& s) : s_(s) {}
    jval parse() { skip(); jval v = value_(); skip(); return v; }
private:
    [[noreturn]] void fail(const std::string& m) {
        throw gc_error("JSON: " + m + " at " + std::to_string(i_));
    }
    void skip() { while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_; }
    char peek() { skip(); if (i_ >= s_.size()) fail("unexpected end"); return s_[i_]; }
    jval value_() {
        char c = peek();
        if (c == '{') return object_();
        if (c == '[') return array_();
        if (c == '"') { jval v; v.k = jval::kind::string; v.str = string_(); return v; }
        if (s_.compare(i_, 4, "true") == 0)  { i_ += 4; jval v; v.k = jval::kind::boolean; v.b = true;  return v; }
        if (s_.compare(i_, 5, "false") == 0) { i_ += 5; jval v; v.k = jval::kind::boolean; v.b = false; return v; }
        if (s_.compare(i_, 4, "null") == 0)  { i_ += 4; return jval{}; }
        char* end = nullptr;
        double d = std::strtod(s_.c_str() + i_, &end);
        if (end == s_.c_str() + i_) fail("bad token");
        jval v; v.k = jval::kind::number; v.num = d;
        i_ = static_cast<std::size_t>(end - s_.c_str());
        return v;
    }
    std::string string_() {
        if (peek() != '"') fail("expected string");
        ++i_; std::string out;
        while (i_ < s_.size() && s_[i_] != '"') {
            char c = s_[i_++];
            if (c == '\\' && i_ < s_.size()) {
                char e = s_[i_++];
                switch (e) {
                case 'n': out += '\n'; break; case 't': out += '\t'; break;
                case 'r': out += '\r'; break; case 'b': out += '\b'; break;
                case 'f': out += '\f'; break; case '"': out += '"'; break;
                case '\\': out += '\\'; break; case '/': out += '/'; break;
                case 'u': {
                    if (i_ + 4 > s_.size()) fail("bad \\u");
                    unsigned cp = static_cast<unsigned>(std::stoul(s_.substr(i_, 4), nullptr, 16));
                    i_ += 4;
                    if (cp < 0x80) out += static_cast<char>(cp);
                    else if (cp < 0x800) {
                        out += static_cast<char>(0xC0 | (cp >> 6));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        out += static_cast<char>(0xE0 | (cp >> 12));
                        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: out += e;
                }
            } else out += c;
        }
        if (i_ >= s_.size()) fail("unterminated string");
        ++i_;
        return out;
    }
    jval array_() {
        jval v; v.k = jval::kind::array; ++i_;
        if (peek() == ']') { ++i_; return v; }
        while (true) {
            v.arr.push_back(value_());
            char c = peek();
            if (c == ',') { ++i_; continue; }
            if (c == ']') { ++i_; break; }
            fail("expected ',' or ']'");
        }
        return v;
    }
    jval object_() {
        jval v; v.k = jval::kind::object; ++i_;
        if (peek() == '}') { ++i_; return v; }
        while (true) {
            std::string k = string_();
            if (peek() != ':') fail("expected ':'");
            ++i_;
            v.obj.emplace_back(std::move(k), value_());
            char c = peek();
            if (c == ',') { ++i_; continue; }
            if (c == '}') { ++i_; break; }
            fail("expected ',' or '}'");
        }
        return v;
    }
    const std::string& s_;
    std::size_t i_ = 0;
};
inline value jval_to_value(const jval& j) {
    switch (j.k) {
    case jval::kind::boolean: return value{j.b};
    case jval::kind::number:
        if (j.num == static_cast<double>(static_cast<std::int64_t>(j.num)))
            return value{static_cast<std::int64_t>(j.num)};
        return value{j.num};
    case jval::kind::string: return value{j.str};
    default: return value{};
    }
}
inline std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) throw gc_error("cannot read file: " + path);
    std::stringstream ss; ss << in.rdbuf();
    return ss.str();
}
inline void write_file(const std::string& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) throw gc_error("cannot write file: " + path);
    out << content;
}
inline std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}
inline std::uint64_t file_mtime(const std::string& path) {
    std::error_code ec;
    auto t = fs::last_write_time(path, ec);
    if (ec) return 0;
    return static_cast<std::uint64_t>(t.time_since_epoch().count());
}

// ---------------------------------------------------------------------------
// ENTITY EDITOR BRIDGE -- read a file into the container, publish it back out.
// Standalone: CSV/TSV, JSON, HTML <table>. With document_parser.hpp present:
// also XML/XHTML/XSL, YAML, CSS and full CSV/JSON fidelity via DocumentEditor.
// ---------------------------------------------------------------------------
struct imported_entity { table_schema schema; std::vector<row> rows; };
inline table_schema infer_schema(const std::string& name, const std::vector<row>& rows) {
    table_schema s; s.name = name;
    std::vector<std::string> order;
    std::unordered_set<std::string> seen;
    for (auto& r : rows)
        for (auto& kv : r)
            if (!seen.count(kv.first)) { seen.insert(kv.first); order.push_back(kv.first); }
    for (auto& cn : order) {
        bool any = false, all_int = true, all_bool = true, any_real = false;
        for (auto& r : rows) {
            const value* v = rget(r, cn);
            if (!v || std::holds_alternative<std::monostate>(*v)) continue;
            any = true;
            if (std::holds_alternative<double>(*v)) any_real = true;
            if (!std::holds_alternative<std::int64_t>(*v)) all_int = false;
            if (!std::holds_alternative<bool>(*v)) all_bool = false;
        }
        col_type t = col_type::text;
        if (any) {
            if (all_bool) t = col_type::boolean;
            else if (all_int && !any_real) t = col_type::integer;
            else if (any_real) t = col_type::decimal;
        }
        s.columns.emplace_back(cn, t);
    }
    return s;
}
inline std::string decode_entities(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            auto sc = s.find(';', i);
            if (sc != std::string::npos && sc - i <= 10) {
                std::string e = s.substr(i+1, sc-i-1);
                if      (e == "amp")  { out += '&';  i = sc; continue; }
                else if (e == "lt")   { out += '<';  i = sc; continue; }
                else if (e == "gt")   { out += '>';  i = sc; continue; }
                else if (e == "quot") { out += '"';  i = sc; continue; }
                else if (e == "#39" || e == "#x27") { out += '\''; i = sc; continue; }
                else if (e == "nbsp") { out += ' ';  i = sc; continue; }
            }
        }
        out += s[i];
    }
    return out;
}
inline std::string strip_tags(const std::string& s) {
    std::string out; bool in = false;
    for (char c : s) {
        if (c == '<') in = true;
        else if (c == '>') in = false;
        else if (!in) out += c;
    }
    return trim(decode_entities(out));
}
inline std::vector<std::vector<std::string>> html_table_rows(const std::string& html) {
    std::string low = html;
    for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    auto t0 = low.find("<table");
    if (t0 == std::string::npos) return {};
    auto t1 = low.find("</table", t0);
    if (t1 == std::string::npos) t1 = low.size();
    std::vector<std::vector<std::string>> rows;
    std::size_t pos = t0;
    while (true) {
        auto r0 = low.find("<tr", pos);
        if (r0 == std::string::npos || r0 >= t1) break;
        auto r1 = low.find("</tr", r0);
        if (r1 == std::string::npos || r1 > t1) r1 = t1;
        std::vector<std::string> cells;
        std::size_t cp = r0;
        while (true) {
            auto c0 = low.find("<td", cp);
            auto h0 = low.find("<th", cp);
            std::size_t cell = std::min(c0, h0);
            if (cell == std::string::npos || cell >= r1) break;
            auto open = low.find('>', cell);
            if (open == std::string::npos || open >= r1) break;
            bool is_th = (h0 != std::string::npos && h0 < c0);
            std::string close = is_th ? "</th" : "</td";
            auto c1 = low.find(close, open);
            if (c1 == std::string::npos || c1 > r1) c1 = r1;
            cells.push_back(strip_tags(html.substr(open+1, c1-open-1)));
            cp = c1 + 4;
        }
        if (!cells.empty()) rows.push_back(std::move(cells));
        pos = r1 + 4;
    }
    return rows;
}
inline imported_entity import_entity(const std::string& path, const std::string& table_name = "") {
    std::string ext = fs::path(path).extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string name = table_name.empty() ? fs::path(path).stem().string() : table_name;
#if GC_HAS_ENTITYEDITOR
    if (ext==".xml"||ext==".xhtml"||ext==".xsl"||ext==".xslt"||
        ext==".yaml"||ext==".yml"||ext==".css") {
        DocumentEditor ed;
        if (!ed.loadFile(path)) throw gc_error("entityeditor: " + ed.lastError());
        imported_entity imp;
        auto root = ed.root();
        if (root)
            for (auto& rec : root->children()) {
                if (rec->children().empty()) continue;
                row r;
                for (auto& f : rec->children())
                    r.emplace_back(f->name(), detect(f->getTextContent()));
                imp.rows.push_back(std::move(r));
            }
        imp.schema = infer_schema(name, imp.rows);
        return imp;
    }
    if (ext==".csv"||ext==".tsv"||ext==".json"||ext==".html"||ext==".htm") {
        DocumentEditor ed;
        if (!ed.loadFile(path)) throw gc_error("entityeditor: " + ed.lastError());
        imported_entity imp;
        if (ext==".csv"||ext==".tsv") {
            auto headers = ed.getCSVHeaders();
            for (auto& tr : ed.getCSVData()) {
                row r;
                for (std::size_t i = 0; i < tr.size() && i < headers.size(); ++i) {
                    const auto& tv = tr[i];
                    switch (tv.type()) {
                    case ValueType::Integer: r.emplace_back(headers[i], value{static_cast<std::int64_t>(tv.asInt())}); break;
                    case ValueType::Double:  r.emplace_back(headers[i], value{tv.asDouble()}); break;
                    case ValueType::Boolean: r.emplace_back(headers[i], value{tv.asBool()}); break;
                    default:                 r.emplace_back(headers[i], value{tv.asString()}); break;
                    }
                }
                imp.rows.push_back(std::move(r));
            }
        } else if (ext==".html"||ext==".htm") {
            auto trs = ed.findByTagName("tr");
            bool first = true;
            std::vector<std::string> headers;
            for (auto& tr : trs) {
                std::vector<std::string> cells;
                for (auto& cell : tr->children()) cells.push_back(cell->getTextContent());
                if (first) { headers = cells; first = false; continue; }
                row r;
                for (std::size_t i = 0; i < cells.size() && i < headers.size(); ++i)
                    r.emplace_back(headers[i], detect(cells[i]));
                imp.rows.push_back(std::move(r));
            }
        } else {
            auto root = ed.root();
            if (root)
                for (auto& rec : root->children()) {
                    row r;
                    for (auto& f : rec->children())
                        r.emplace_back(f->name(), detect(f->getTextContent()));
                    if (!r.empty()) imp.rows.push_back(std::move(r));
                }
        }
        imp.schema = infer_schema(name, imp.rows);
        return imp;
    }
#endif
    imported_entity imp;
    std::string content = read_file(path);
    if (ext == ".json") {
        jval j = json_parser(content).parse();
        if (j.k == jval::kind::array) {
            for (auto& el : j.arr) {
                row r;
                if (el.k == jval::kind::object)
                    for (auto& kv : el.obj) r.emplace_back(kv.first, jval_to_value(kv.second));
                imp.rows.push_back(std::move(r));
            }
        } else if (j.k == jval::kind::object) {
            row r;
            for (auto& kv : j.obj) r.emplace_back(kv.first, jval_to_value(kv.second));
            imp.rows.push_back(std::move(r));
        }
        imp.schema = infer_schema(name, imp.rows);
        return imp;
    }
    std::vector<std::vector<std::string>> grid;
    if (ext == ".csv" || ext == ".tsv") {
        std::string sep = ext == ".tsv" ? "\t" : ",";
        std::istringstream is(content);
        std::string line;
        while (std::getline(is, line)) {
            line = trim(line);
            if (line.empty()) continue;
            grid.push_back(split_quoted(line, sep));
        }
    } else if (ext == ".html" || ext == ".htm") {
        grid = html_table_rows(content);
    } else {
        throw gc_error("import of '" + ext +
                       "' requires entityeditor (document_parser.hpp) on the include path");
    }
    if (grid.empty()) { imp.schema.name = name; return imp; }
    const auto& header = grid.front();
    for (std::size_t i = 1; i < grid.size(); ++i) {
        row r;
        for (std::size_t c = 0; c < grid[i].size() && c < header.size(); ++c)
            r.emplace_back(header[c], detect(grid[i][c]));
        imp.rows.push_back(std::move(r));
    }
    imp.schema = infer_schema(name, imp.rows);
    return imp;
}

// ---------------------------------------------------------------------------
// PUBLISHING -- visitor-based output with the formatting layer applied
// ---------------------------------------------------------------------------
using field_visitor = std::function<std::string(const std::string& table,
                                                const std::string& col,
                                                const value& v,
                                                const std::string& formatted)>;
inline std::string formatted_field(const table_schema& s, const std::string& col, const value& v) {
    const column* c = s.find(col);
    std::string spec = c ? c->format_spec : "";
    if (spec.empty() && c) {
        if (c->type == col_type::picture) spec = "img:";
        else if (c->type == col_type::decimal && c->precision >= 0) {
            spec = "dec:" + std::to_string(c->precision);
            spec += c->rounding == round_mode::up ? ":up"
                  : c->rounding == round_mode::down ? ":down" : ":nearest";
        }
        else if (c->width > 0 && c->type == col_type::text)
            spec = "text:" + std::to_string(c->width);
    }
    if (spec.empty()) return vstr(v);
    return field_format::parse(spec).apply(v);
}
inline std::string html_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}
inline std::string render(const table_schema& s, const std::vector<row>& rows,
                          const std::string& format, const field_visitor& visitor = {}) {
    std::ostringstream os;
    auto fmt_cell = [&](const std::string& cn, const value& v) -> std::string {
        std::string f = formatted_field(s, cn, v);
        if (visitor) { std::string custom = visitor(s.name, cn, v, f); if (!custom.empty()) return custom; }
        return f;
    };
    if (format == "html") {
        os << "<h1>" << html_escape(s.name) << "</h1>\n";
        for (auto& r : rows) {
            os << "<div class=\"record\">";
            for (auto& c : s.columns) {
                const value* v = rget(r, c.name);
                value empty{};
                std::string f = fmt_cell(c.name, v ? *v : empty);
                const column* cc = s.find(c.name);
                bool is_pic = cc && cc->type == col_type::picture;
                os << (is_pic ? f : "<span>" + html_escape(f) + "</span>");
            }
            os << "<br/></div>\n";
        }
    } else if (format == "csv") {
        std::vector<std::string> names;
        for (auto& c : s.columns) names.push_back(c.name);
        os << join(names, ",") << "\n";
        for (auto& r : rows) {
            std::vector<std::string> fields;
            for (auto& c : s.columns) {
                const value* v = rget(r, c.name);
                fields.push_back(quote_field(fmt_cell(c.name, v ? *v : value{}), ","));
            }
            os << join(fields, ",") << "\n";
        }
    } else if (format == "json") {
        os << "[\n";
        for (std::size_t i = 0; i < rows.size(); ++i) {
            os << "  {";
            for (std::size_t c = 0; c < s.columns.size(); ++c) {
                if (c) os << ", ";
                const column& col = s.columns[c];
                const value* v = rget(rows[i], col.name);
                os << "\"" << json_escape(col.name) << "\": ";
                bool has_fmt = !col.format_spec.empty() || col.type == col_type::picture;
                if (has_fmt || !v) os << "\"" << json_escape(fmt_cell(col.name, v ? *v : value{})) << "\"";
                else if (std::holds_alternative<std::int64_t>(*v)) os << std::get<std::int64_t>(*v);
                else if (std::holds_alternative<double>(*v)) os << std::setprecision(15) << std::get<double>(*v);
                else if (std::holds_alternative<bool>(*v)) os << (std::get<bool>(*v) ? "true" : "false");
                else os << "\"" << json_escape(vstr(*v)) << "\"";
            }
            os << "}" << (i+1 < rows.size() ? "," : "") << "\n";
        }
        os << "]\n";
    } else if (format == "xml") {
        os << "<table name=\"" << html_escape(s.name) << "\">\n";
        for (auto& r : rows) {
            os << "  <record>\n";
            for (auto& c : s.columns) {
                const value* v = rget(r, c.name);
                os << "    <" << c.name << ">" << html_escape(fmt_cell(c.name, v ? *v : value{}))
                   << "</" << c.name << ">\n";
            }
            os << "  </record>\n";
        }
        os << "</table>\n";
    } else if (format == "yaml") {
        for (auto& r : rows) {
            bool first = true;
            for (auto& c : s.columns) {
                const value* v = rget(r, c.name);
                std::string f = fmt_cell(c.name, v ? *v : value{});
                bool quote = f.find(':') != std::string::npos || f.find('#') != std::string::npos;
                os << (first ? "- " : "  ") << c.name << ": "
                   << (quote ? "\"" + json_escape(f) + "\"" : f) << "\n";
                first = false;
            }
        }
    } else if (format == "text") {
        std::vector<std::size_t> w;
        for (auto& c : s.columns)
            w.push_back(std::max<std::size_t>(c.name.size(), c.width > 0 ? c.width : 0));
        std::vector<std::vector<std::string>> cells;
        for (auto& r : rows) {
            std::vector<std::string> line;
            for (std::size_t c = 0; c < s.columns.size(); ++c) {
                const value* v = rget(r, s.columns[c].name);
                std::string f = fmt_cell(s.columns[c].name, v ? *v : value{});
                w[c] = std::max(w[c], f.size());
                line.push_back(std::move(f));
            }
            cells.push_back(std::move(line));
        }
        for (std::size_t c = 0; c < s.columns.size(); ++c)
            os << s.columns[c].name << std::string(w[c]-s.columns[c].name.size()+2, ' ');
        os << "\n";
        for (auto& line : cells) {
            for (std::size_t c = 0; c < line.size(); ++c)
                os << line[c] << std::string(w[c]-line[c].size()+2, ' ');
            os << "\n";
        }
    } else {
        throw gc_error("unknown publish format: " + format);
    }
    return os.str();
}

// ---------------------------------------------------------------------------
// DUAL-ENTITY SYNC -- text file <-> database, seamless two-way
// ---------------------------------------------------------------------------
enum class sync_mode { off, text_to_db, db_to_text, two_way };
struct text_attachment {
    std::string path;
    sync_mode mode = sync_mode::two_way;
    std::vector<std::string> tables;
    std::uint64_t mtime = 0, hash = 0, db_gen = 0;
};

// ---------------------------------------------------------------------------
// GENCONTAINER -- the first entry point
// ---------------------------------------------------------------------------
class container;
class table_ref {
public:
    table_ref(container& c, std::string name) : c_(&c), name_(std::move(name)) {}
    table_ref& create(const std::vector<column>& cols, const std::string& sep = ",");
    table_ref& create(const table_schema& s);
    table_ref& schema_from_file(const std::string& path);
    table_ref& insert(const row& r);
    table_ref& insert(const std::vector<row>& rs);
    table_ref& update(std::uint64_t id, const row& r);
    table_ref& remove(std::uint64_t id);
    std::optional<row> get(std::uint64_t id);
    std::vector<row> find(const std::string& col, const value& v);
    std::vector<row> select(const std::function<bool(const row&)>& pred = {});
    void scan(const std::function<bool(std::uint64_t, const row&)>& cb);
    std::size_t count();
    table_ref& fmt(const std::string& col, const std::string& spec);
    table_schema schema();
    const std::string& name() const { return name_; }
private:
    container* c_;
    std::string name_;
};
class container {
public:
    explicit container(std::string name = "gencontainer", memory_policy p = {})
        : name_(std::move(name)), policy_(p) {}
    // memory usage & behaviour (call before opening a backend)
    container& memory(memory_policy p) {
        if (store_) throw gc_error("memory() must be called before the backend is opened");
        policy_ = p;
        return *this;
    }
    gc::memory_stats mem_stats() const { return gov_ ? gov_->stats() : gc::memory_stats{}; }
    // mapdb | memory | sqlite | mysql | postgresql | oracle | csv | json | xml | yaml | ini
    container& backend(const std::string& kind, const std::string& uri) {
        if (store_) throw gc_error("backend already opened");
        kind_ = kind; uri_ = uri;
        return *this;
    }
    // WebTable text entity: transform into container input, optional sync
    container& attach_text(const std::string& path, sync_mode mode = sync_mode::two_way) {
        ensure_store();
        webtable_file wf = parse_webtable(read_file(path));
        text_attachment att;
        att.path = path; att.mode = mode; att.db_gen = db_gen_;
        for (auto& s : wf.schemas) {
            upsert_schema(s);
            att.tables.push_back(s.name);
            const column* key = s.key_col();
            for (auto& r : wf.data[s.name]) {
                if (key) {
                    const value* kv = rget(r, key->name);
                    auto ids = kv ? store_->find(s.name, key->name, *kv) : std::vector<std::uint64_t>{};
                    if (!ids.empty()) { store_->update(s.name, ids[0], r); continue; }
                }
                store_->insert(s.name, r);
            }
        }
        resolve_refs(wf.schemas);
        att.mtime = file_mtime(path);
        att.hash = fnv1a(read_file(path));
        attachments_.push_back(std::move(att));
        ++db_gen_;
        return *this;
    }
    // Entity Editor import: read a file into a table
    std::string import_file(const std::string& path, const std::string& table_name = "") {
        ensure_store();
        imported_entity imp = import_entity(path, table_name);
        if (!store_->has_table(imp.schema.name)) store_->create_table(imp.schema);
        for (auto& r : imp.rows) store_->insert(imp.schema.name, r);
        ++db_gen_;
        return imp.schema.name;
    }
    table_ref table(const std::string& name) { ensure_store(); return table_ref(*this, name); }
    container& fmt(const std::string& t, const std::string& col, const std::string& spec) {
        ensure_store();
        table_schema s = store_->schema(t);
        for (auto& c : s.columns)
            if (c.name == col) { c.format_spec = spec; break; }
        store_->evolve_schema(s);
        ++db_gen_;
        return *this;
    }
    // governed joins: hash build -> spill partitions -> block nested loop
    void join(const std::string& lt, const std::string& lc,
              const std::string& rt, const std::string& rc,
              const std::function<void(const row&, const row&)>& cb) {
        ensure_store();
        bool build_left = store_->count(lt) <= store_->count(rt);
        const std::string& bt = build_left ? lt : rt;
        const std::string& bc = build_left ? lc : rc;
        const std::string& pt = build_left ? rt : lt;
        const std::string& pc = build_left ? rc : lc;
        auto emit = [&](const row& b, const row& p) { if (build_left) cb(b, p); else cb(p, b); };
        std::size_t budget = gov_->policy().effective_join_budget();
        std::unordered_multimap<std::string, row> hash;
        std::size_t charged = 0; bool ok = true;
        store_->scan(bt, [&](std::uint64_t, const row& r) {
            std::size_t bytes = row_bytes(r) + 64;
            if (charged + bytes > budget || !gov_->reserve(bytes)) { ok = false; return false; }
            charged += bytes;
            hash.emplace(rstr(r, bc), r);
            return true;
        });
        if (ok) {
            store_->scan(pt, [&](std::uint64_t, const row& p) {
                auto range = hash.equal_range(rstr(p, pc));
                for (auto it = range.first; it != range.second; ++it) emit(it->second, p);
                return true;
            });
            gov_->release(charged);
            return;
        }
        gov_->release(charged);
        hash.clear();
        switch (gov_->policy().on_overflow) {
        case overflow::throw_error:
            throw memory_error("join build side exceeds join_budget_bytes");
        case overflow::spill:
            join_spilled(bt, bc, pt, pc, emit, budget);
            break;
        default:
            join_streamed(bt, bc, pt, pc, emit, budget);
            break;
        }
    }
    std::vector<std::pair<row, row>> join(const std::string& lt, const std::string& lc,
                                          const std::string& rt, const std::string& rc) {
        std::vector<std::pair<row, row>> out;
        join(lt, lc, rt, rc, [&](const row& l, const row& r) { out.emplace_back(l, r); });
        return out;
    }
    std::string publish(const std::string& t, const std::string& format,
                        const std::string& path = "", const field_visitor& visitor = {}) {
        ensure_store();
        table_schema s = store_->schema(t);
        std::vector<row> rows;
        store_->scan(t, [&](std::uint64_t, const row& r) { rows.push_back(r); return true; });
        std::string out = render(s, rows, format, visitor);
        if (!path.empty()) write_file(path, out);
        return out;
    }
    void save() {
        ensure_store();
        store_->flush();
        ++db_gen_;
        for (auto& att : attachments_) {
            if (att.mode != sync_mode::db_to_text && att.mode != sync_mode::two_way) continue;
            std::vector<table_schema> schemas;
            std::unordered_map<std::string, std::vector<row>> data;
            for (auto& tn : att.tables) {
                if (!store_->has_table(tn)) continue;
                schemas.push_back(store_->schema(tn));
                store_->scan(tn, [&](std::uint64_t, const row& r) {
                    data[tn].push_back(r); return true;
                });
            }
            write_file(att.path, write_webtable(schemas, data));
            att.mtime = file_mtime(att.path);
            att.hash = fnv1a(read_file(att.path));
            att.db_gen = db_gen_;
        }
        write_state();
    }
    void load() {
        ensure_store();
        read_state();
        for (auto& att : attachments_) {
            if (att.mode == sync_mode::off || att.mode == sync_mode::db_to_text) continue;
            if (!fs::exists(att.path)) continue;
            std::string content = read_file(att.path);
            std::uint64_t h = fnv1a(content);
            if (h == att.hash && file_mtime(att.path) == att.mtime) continue;
            webtable_file wf = parse_webtable(content);      // external edit -> db
            for (auto& s : wf.schemas) {
                upsert_schema(s);
                const column* key = s.key_col();
                for (auto& r : wf.data[s.name]) {
                    if (key) {
                        const value* kv = rget(r, key->name);
                        auto ids = kv ? store_->find(s.name, key->name, *kv) : std::vector<std::uint64_t>{};
                        if (!ids.empty()) { store_->update(s.name, ids[0], r); continue; }
                    }
                    store_->insert(s.name, r);
                }
            }
            resolve_refs(wf.schemas);
            att.hash = h; att.mtime = file_mtime(att.path);
            ++db_gen_;
        }
    }
    istore& store() { ensure_store(); return *store_; }
    const std::string& meta_dir() const { return meta_; }
    std::string backend_kind() { ensure_store(); return store_->kind(); }
private:
    friend class table_ref;
    void ensure_store() {
        if (store_) return;
        gov_.reset(new memory_governor(policy_));
        meta_ = kind_ == "mapdb" ? uri_ : (kind_ == "memory" ? "" : name_ + ".gcmeta");
        gov_->set_spill_dir(meta_.empty() ? std::string(".gcspill") : meta_ + "/.spill");
        if (kind_ == "mapdb")       store_.reset(new map_store(uri_, *gov_));
        else if (kind_ == "memory") store_.reset(new map_store("", *gov_));
        else {
#if GC_HAS_UDB
            store_.reset(new udb_store(kind_, uri_, meta_));
#else
            throw gc_error("backend '" + kind_ +
                           "' requires universal_db/universal_db.hpp on the include path");
#endif
        }
    }
    void upsert_schema(const table_schema& incoming) {
        if (!store_->has_table(incoming.name)) { store_->create_table(incoming); return; }
        table_schema s = store_->schema(incoming.name);
        for (auto& c : incoming.columns) {
            bool found = false;
            for (auto& ec : s.columns)
                if (ec.name == c.name) {
                    ec.format_spec = c.format_spec.empty() ? ec.format_spec : c.format_spec;
                    ec.ref = c.ref ? c.ref : ec.ref;
                    ec.key = ec.key || c.key;
                    found = true; break;
                }
            if (!found) s.columns.push_back(c);
        }
        if (!incoming.comments.empty()) s.comments = incoming.comments;
        store_->evolve_schema(s);
    }
    void resolve_refs(const std::vector<table_schema>& schemas) {
        for (auto& s : schemas) {
            if (!store_->has_table(s.name)) continue;
            for (auto& c : s.columns) {
                if (!c.ref || !store_->has_table(c.ref->target_table)) continue;
                table_schema ts = store_->schema(c.ref->target_table);
                const column* tk = ts.key_col();
                if (!tk) continue;
                std::vector<std::pair<std::uint64_t, std::string>> pending;
                store_->scan(s.name, [&](std::uint64_t id, const row& r) {
                    std::string cur = rstr(r, c.name);
                    if (!cur.empty()) pending.emplace_back(id, cur);
                    return true;
                });
                for (auto& pr : pending) {
                    const std::string& cur = pr.second;
                    if (!store_->find(c.ref->target_table, tk->name, value{cur}).empty())
                        continue;                                   // already an ID
                    auto ids = store_->find(c.ref->target_table, c.ref->target_column, value{cur});
                    if (ids.empty() && c.ref->fuzzy) {
                        int best = INT_MAX; std::uint64_t best_id = 0;
                        store_->scan(c.ref->target_table, [&](std::uint64_t id, const row& r) {
                            int d = levenshtein(cur, rstr(r, c.ref->target_column));
                            if (d < best) { best = d; best_id = id; }
                            return true;
                        });
                        int threshold = std::max<int>(2, static_cast<int>(cur.size()) / 3);
                        if (best_id && best <= threshold) ids.push_back(best_id);
                    }
                    if (ids.empty()) continue;
                    auto target = store_->get(c.ref->target_table, ids[0]);
                    if (target)
                        store_->update(s.name, pr.first,
                                       row{{c.name, value{rstr(*target, tk->name)}}});
                }
            }
        }
    }
    void join_spilled(const std::string& bt, const std::string& bc,
                      const std::string& pt, const std::string& pc,
                      const std::function<void(const row&, const row&)>& emit,
                      std::size_t budget) {
        const std::size_t P = 8;
        std::string base = "j" + std::to_string(++join_seq_);
        auto part = [&](const std::string& k) { return std::hash<std::string>{}(k) % P; };
        store_->scan(bt, [&](std::uint64_t, const row& r) {
            gov_->spill_write(base + "b" + std::to_string(part(rstr(r, bc))), r); return true;
        });
        store_->scan(pt, [&](std::uint64_t, const row& r) {
            gov_->spill_write(base + "p" + std::to_string(part(rstr(r, pc))), r); return true;
        });
        std::size_t block = std::max<std::size_t>(1, gov_->policy().scan_block_rows);
        for (std::size_t p = 0; p < P; ++p) {
            std::string btag = base + "b" + std::to_string(p);
            std::string ptag = base + "p" + std::to_string(p);
            auto bh = gov_->spill_handles(btag);
            auto ph = gov_->spill_handles(ptag);
            std::unordered_multimap<std::string, row> h;
            std::size_t charged = 0; bool ok = true;
            for (auto hn : bh) {
                row r = gov_->spill_read(btag, hn);
                std::size_t bytes = row_bytes(r) + 64;
                if (charged + bytes > budget || !gov_->reserve(bytes)) { ok = false; break; }
                charged += bytes;
                h.emplace(rstr(r, bc), std::move(r));
            }
            if (ok) {
                for (auto hn : ph) {
                    row probe = gov_->spill_read(ptag, hn);
                    auto range = h.equal_range(rstr(probe, pc));
                    for (auto it = range.first; it != range.second; ++it) emit(it->second, probe);
                }
            } else {
                gov_->release(charged); charged = 0; h.clear();
                for (std::size_t i = 0; i < bh.size(); i += block) {
                    std::vector<row> blk;
                    for (std::size_t j = i; j < std::min(bh.size(), i + block); ++j)
                        blk.push_back(gov_->spill_read(btag, bh[j]));
                    for (auto hn : ph) {
                        row probe = gov_->spill_read(ptag, hn);
                        std::string k = rstr(probe, pc);
                        for (auto& b : blk) if (rstr(b, bc) == k) emit(b, probe);
                    }
                }
            }
            gov_->release(charged);
            gov_->spill_clear(btag);
            gov_->spill_clear(ptag);
        }
        gov_->note_join_spilled();
    }
    void join_streamed(const std::string& bt, const std::string& bc,
                       const std::string& pt, const std::string& pc,
                       const std::function<void(const row&, const row&)>& emit,
                       std::size_t budget) {
        std::size_t block = std::max<std::size_t>(1, gov_->policy().scan_block_rows);
        std::size_t skip = 0; bool more = true;
        while (more) {
            std::vector<row> blk;
            std::size_t charged = 0, seen = 0;
            more = false;
            store_->scan(bt, [&](std::uint64_t, const row& r) {
                if (seen++ < skip) return true;
                std::size_t bytes = row_bytes(r) + 64;
                if (blk.size() >= block || charged + bytes > budget || !gov_->reserve(bytes)) {
                    more = true; return false;
                }
                charged += bytes;
                blk.push_back(r);
                return true;
            });
            if (blk.empty()) {
                if (more) throw memory_error("a single row exceeds the join budget");
                break;
            }
            skip += blk.size();
            store_->scan(pt, [&](std::uint64_t, const row& p) {
                std::string k = rstr(p, pc);
                for (auto& b : blk) if (rstr(b, bc) == k) emit(b, p);
                return true;
            });
            gov_->release(charged);
        }
        gov_->note_join_streamed();
    }
    void write_state() {
        if (meta_.empty()) return;
        fs::create_directories(meta_);
        std::ostringstream os;
        os << "{\"db_gen\":" << db_gen_ << ",\"attachments\":[";
        for (std::size_t i = 0; i < attachments_.size(); ++i) {
            auto& a = attachments_[i];
            if (i) os << ",";
            os << "{\"path\":\"" << json_escape(a.path) << "\",\"mode\":" << static_cast<int>(a.mode)
               << ",\"mtime\":" << a.mtime << ",\"hash\":" << a.hash
               << ",\"db_gen\":" << a.db_gen << ",\"tables\":[";
            for (std::size_t t = 0; t < a.tables.size(); ++t) {
                if (t) os << ",";
                os << "\"" << json_escape(a.tables[t]) << "\"";
            }
            os << "]}";
        }
        os << "]}";
        write_file(meta_ + "/sync.json", os.str());
    }
    void read_state() {
        if (meta_.empty()) return;
        std::string p = meta_ + "/sync.json";
        if (!fs::exists(p)) return;
        jval j = json_parser(read_file(p)).parse();
        for (auto& kv : j.obj) {
            if (kv.first == "db_gen") db_gen_ = static_cast<std::uint64_t>(kv.second.num);
            if (kv.first == "attachments")
                for (auto& a : kv.second.arr) {
                    text_attachment att;
                    for (auto& f : a.obj) {
                        if (f.first == "path")   att.path = f.second.str;
                        if (f.first == "mode")   att.mode = static_cast<sync_mode>(static_cast<int>(f.second.num));
                        if (f.first == "mtime")  att.mtime = static_cast<std::uint64_t>(f.second.num);
                        if (f.first == "hash")   att.hash = static_cast<std::uint64_t>(f.second.num);
                        if (f.first == "db_gen") att.db_gen = static_cast<std::uint64_t>(f.second.num);
                        if (f.first == "tables")
                            for (auto& t : f.second.arr) att.tables.push_back(t.str);
                    }
                    bool dup = false;
                    for (auto& e : attachments_) if (e.path == att.path) dup = true;
                    if (!dup) attachments_.push_back(std::move(att));
                }
        }
    }
    std::string name_, kind_ = "memory", uri_, meta_;
    memory_policy policy_;
    std::unique_ptr<memory_governor> gov_;
    std::unique_ptr<istore> store_;
    std::vector<text_attachment> attachments_;
    std::uint64_t db_gen_ = 0, join_seq_ = 0;
};
inline table_ref& table_ref::create(const std::vector<column>& cols, const std::string& sep) {
    table_schema s; s.name = name_; s.columns = cols; s.separator = sep;
    return create(s);
}
inline table_ref& table_ref::create(const table_schema& s) {
    table_schema copy = s; copy.name = name_;
    c_->store().create_table(copy);
    ++c_->db_gen_;
    return *this;
}
inline table_ref& table_ref::schema_from_file(const std::string& path) {
    auto wf = parse_webtable(read_file(path));
    if (wf.schemas.empty()) throw gc_error("no schema found in " + path);
    table_schema s = wf.schemas.front();
    s.name = name_;
    if (c_->store().has_table(name_)) c_->store().evolve_schema(s);
    else c_->store().create_table(s);
    ++c_->db_gen_;
    return *this;
}
inline table_ref& table_ref::insert(const row& r) {
    c_->store().insert(name_, r); ++c_->db_gen_; return *this;
}
inline table_ref& table_ref::insert(const std::vector<row>& rs) {
    for (auto& r : rs) c_->store().insert(name_, r);
    ++c_->db_gen_; return *this;
}
inline table_ref& table_ref::update(std::uint64_t id, const row& r) {
    c_->store().update(name_, id, r); ++c_->db_gen_; return *this;
}
inline table_ref& table_ref::remove(std::uint64_t id) {
    c_->store().remove(name_, id); ++c_->db_gen_; return *this;
}
inline std::optional<row> table_ref::get(std::uint64_t id) { return c_->store().get(name_, id); }
inline std::vector<row> table_ref::find(const std::string& col, const value& v) {
    std::vector<row> out;
    for (auto id : c_->store().find(name_, col, v))
        if (auto r = c_->store().get(name_, id)) out.push_back(std::move(*r));
    return out;
}
inline std::vector<row> table_ref::select(const std::function<bool(const row&)>& pred) {
    std::vector<row> out;
    c_->store().scan(name_, [&](std::uint64_t, const row& r) {
        if (!pred || pred(r)) out.push_back(r);
        return true;
    });
    return out;
}
inline void table_ref::scan(const std::function<bool(std::uint64_t, const row&)>& cb) {
    c_->store().scan(name_, cb);
}
inline std::size_t table_ref::count() { return c_->store().count(name_); }
inline table_ref& table_ref::fmt(const std::string& col, const std::string& spec) {
    c_->fmt(name_, col, spec); return *this;
}
inline table_schema table_ref::schema() { return c_->store().schema(name_); }
} // namespace gc
