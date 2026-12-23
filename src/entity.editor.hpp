// entity_editor.hpp -- Read/write entity files into/from row collections.
//
// Formats: csv, tsv, json, jsonl (ndjson), xml, yaml, ini, rss, atom.
// A "row" is a map of column -> typed value (null, bool, integer, double, string).
//
// Rules that apply to every parser
//   * Malformed input throws entityeditor::ParseError (with a line number);
//     it is never silently turned into an empty result.
//   * Numbers are typed only when the text is a canonical number (no leading
//     zeros, no '+', no hex, no "nan"/"inf"), so "00123" and "0x1A" stay text.
//   * Nested structures (json/yaml/xml) are flattened to column names joined
//     with '_' ("address_city"); arrays become compact JSON text.
//   * UTF-8 is passed through unchanged; a leading BOM is removed.
//
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif
namespace entityeditor {
namespace fs = std::filesystem;

using Value = std::variant<std::monostate, bool, long long, double, std::string>;
using Row   = std::unordered_map<std::string, Value>;

struct ParseError : std::runtime_error { using std::runtime_error::runtime_error; };

// ---- shared helpers ---------------------------------------------------------
inline std::string fmt_double(double d) {
    if (std::isnan(d)) return "nan";
    if (std::isinf(d)) return d < 0 ? "-inf" : "inf";
    char b[40];
    for (int p = 15; p <= 17; ++p) {
        std::snprintf(b, sizeof b, "%.*g", p, d);
        if (std::strtod(b, nullptr) == d) break;
    }
    return b;
}
inline std::string value_to_string(const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "";
    if (std::holds_alternative<bool>(v))       return std::get<bool>(v) ? "true" : "false";
    if (std::holds_alternative<long long>(v))  return std::to_string(std::get<long long>(v));
    if (std::holds_alternative<double>(v))     return fmt_double(std::get<double>(v));
    return std::get<std::string>(v);
}
inline std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");  return s.substr(a, b - a + 1);
}
inline void strip_bom(std::string& s) { if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) s.erase(0, 3); }
inline size_t line_of(const std::string& t, size_t pos) {
    return 1 + std::count(t.begin(), t.begin() + std::min(pos, t.size()), '\n');
}
[[noreturn]] inline void fail_at(const char* what, const std::string& text, size_t pos, const std::string& msg) {
    throw ParseError(std::string(what) + ": line " + std::to_string(line_of(text, pos)) + ": " + msg);
}
inline void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
    else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F));
           out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
}
// "-?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?" -- the only text typed as a number.
inline bool number_token(const std::string& s, bool& is_int) {
    size_t i = 0, n = s.size();
    auto digits = [&] { size_t a = i; while (i < n && s[i] >= '0' && s[i] <= '9') ++i; return i > a; };
    is_int = true;
    if (i < n && s[i] == '-') ++i;
    if (i < n && s[i] == '0') ++i; else if (!digits()) return false;
    if (i < n && s[i] == '.') { is_int = false; ++i;
    if (!digits()) return false; }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        is_int = false; ++i;
    if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
    if (!digits()) return false; }
    return i == n && n > 0;
}
inline Value number_value(const std::string& s, bool is_int) {
    errno = 0;
    if (is_int) { long long v = std::strtoll(s.c_str(), nullptr, 10);
    if (errno != ERANGE) return v; }
    errno = 0;
    double d = std::strtod(s.c_str(), nullptr);
    if (errno == ERANGE && std::isinf(d)) return s;     // out of range: keep the text
    return d;
}
// Type detection for unquoted text: empty -> null, true/false, number, else text.
inline Value detect(const std::string& raw);
inline Value detect_lossless(const std::string& s) {
    if (s == "true") return true;
    if (s == "false") return false;
    bool is_int;
    if (number_token(s, is_int)) {
        Value v = number_value(s, is_int);
        if (!std::holds_alternative<std::string>(v) && value_to_string(v) == s) return v;
    }
    return s;
}
inline Value detect(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty()) return std::monostate{};
    if (s == "true")  return true;
    if (s == "false") return false;
    bool is_int;
    if (number_token(s, is_int)) return number_value(s, is_int);
    return s;
}
inline std::string ext_of(const std::string& path) {
    std::string e = fs::path(path).extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return std::tolower(c); });
    return e;
}
inline std::string sanitize_key(const std::string& k) {   // identifier-safe column name
    std::string o; for (unsigned char c : k) o += (std::isalnum(c) || c == '_') ? char(c) : '_';
    if (o.empty()) return "_";
    if (std::isdigit((unsigned char)o[0])) o = "_" + o;
    return o;
}
inline void add_unique(Row& r, const std::string& key, Value v) {
    if (!r.count(key)) { r[key] = std::move(v); return; }
    for (int n = 2;; ++n) { auto k = key + "_" + std::to_string(n);
    if (!r.count(k)) { r[k] = std::move(v); return; } }
}
inline std::vector<std::string> columns_of(const std::vector<Row>& rows) {   // union, sorted
    std::set<std::string> s; for (auto& r : rows) for (auto& kv : r) s.insert(kv.first);
    return {s.begin(), s.end()};
}

// ---- dates (RFC 822 / ISO 8601 -> "YYYY-MM-DDTHH:MM:SSZ") -------------------
inline long long days_from_civil(long long y, unsigned m, unsigned d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = unsigned(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}
inline std::string iso_from_epoch(long long t) {
    long long z = t / 86400, secs = t % 86400;
    if (secs < 0) { secs += 86400; --z; }
    z += 719468; long long era = (z >= 0 ? z : z - 146096) / 146097; unsigned doe = unsigned(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; long long y = yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100); unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9; y += m <= 2;
    char b[96]; std::snprintf(b, sizeof b, "%04lld-%02u-%02uT%02lld:%02lld:%02lldZ", y, m, d, secs / 3600, secs % 3600 / 60, secs % 60);
    return b;
}
inline bool date_to_iso(const std::string& in, std::string& out) {
    std::string s = trim(in); int Y, M, D, h = 0, mi = 0, sec = 0, n = 0;
    if (std::sscanf(s.c_str(), "%4d-%2d-%2d%n", &Y, &M, &D, &n) == 3 && n == 10) {         // ISO 8601
        size_t p = n; long long off = 0;
        if (p < s.size() && (s[p] == 'T' || s[p] == ' ')) {
            if (std::sscanf(s.c_str() + p + 1, "%2d:%2d%n", &h, &mi, &n) != 2) return false;
            p += 1 + n;
            if (p < s.size() && s[p] == ':') { if (std::sscanf(s.c_str() + p + 1, "%2d%n", &sec, &n) != 1) return false; p += 1 + n; }
            if (p < s.size() && s[p] == '.') { ++p; while (p < s.size() && std::isdigit((unsigned char)s[p])) ++p; }
            if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
                int zh = 0, zm = 0;
    if (std::sscanf(s.c_str() + p + 1, "%2d:%2d", &zh, &zm) < 1 &&
                    std::sscanf(s.c_str() + p + 1, "%2d%2d", &zh, &zm) < 1) return false;
                off = (zh * 3600 + zm * 60) * (s[p] == '-' ? -1 : 1);
            } else if (p < s.size() && s[p] != 'Z' && s[p] != 'z') return false;
        } else if (p != s.size()) return false;
        if (M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || sec > 60) return false;
        out = iso_from_epoch(days_from_civil(Y, M, D) * 86400 + h * 3600 + mi * 60 + sec - off); return true;
    }
    std::istringstream is(s); std::string tok; std::vector<std::string> t; while (is >> tok) t.push_back(tok);
    if (!t.empty() && t[0].back() == ',') t.erase(t.begin());                              // RFC 822
    if (t.size() < 4) return false;
    static const char* mon[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    std::string mn = t[1].substr(0, 3); for (auto& c : mn) c = std::tolower((unsigned char)c);
    M = 0; for (int i = 0; i < 12; ++i) if (mn == mon[i]) M = i + 1;
    D = std::atoi(t[0].c_str()); Y = std::atoi(t[2].c_str());
    if (!M || !D || t[2].find_first_not_of("0123456789") != std::string::npos) return false;
    if (t[2].size() <= 2) Y += Y < 50 ? 2000 : 1900;
    if (std::sscanf(t[3].c_str(), "%d:%d:%d", &h, &mi, &sec) < 2) return false;
    long long off = 0;
    if (t.size() > 4) {
        std::string z = t[4]; for (auto& c : z) c = std::toupper((unsigned char)c);
        if (z[0] == '+' || z[0] == '-') { int v = std::atoi(z.c_str() + 1); off = ((v / 100) * 3600 + (v % 100) * 60) * (z[0] == '-' ? -1 : 1); }
        else { static const std::unordered_map<std::string,int> zs = {{"EST",-5},{"EDT",-4},{"CST",-6},{"CDT",-5},{"MST",-7},{"MDT",-6},{"PST",-8},{"PDT",-7}};
               auto it = zs.find(z);
    if (it != zs.end()) off = it->second * 3600; }
    }
    out = iso_from_epoch(days_from_civil(Y, M, D) * 86400 + h * 3600 + mi * 60 + sec - off); return true;
}

// ---- generic tree (JSON / YAML) ----------------------------------------------
struct Node {
    enum Type { Null, Bool, Int, Float, Str, Arr, Obj } type = Null;
    bool b = false; long long i = 0; double d = 0; std::string s;
    std::vector<Node> arr;                       // Arr items, or Obj values
    std::vector<std::string> keys;               // Obj keys
    static Node of(const Value& v) {
        Node n;
        if (std::holds_alternative<bool>(v)) { n.type = Bool; n.b = std::get<bool>(v); }
        else if (std::holds_alternative<long long>(v)) { n.type = Int; n.i = std::get<long long>(v); }
        else if (std::holds_alternative<double>(v)) { n.type = Float; n.d = std::get<double>(v); }
        else if (std::holds_alternative<std::string>(v)) { n.type = Str; n.s = std::get<std::string>(v); }
        return n;
    }
    const Node* get(const std::string& k) const {
        for (size_t x = keys.size(); x-- > 0;) if (keys[x] == k) return &arr[x];   // last duplicate wins
        return nullptr;
    }
};
inline void json_escape_into(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    o += '"';
}
inline void node_json(const Node& n, std::string& o) {
    switch (n.type) {
        case Node::Null: o += "null"; break;
        case Node::Bool: o += n.b ? "true" : "false"; break;
        case Node::Int: o += std::to_string(n.i); break;
        case Node::Float: o += std::isfinite(n.d) ? fmt_double(n.d) : "null"; break;
        case Node::Str: json_escape_into(o, n.s); break;
        case Node::Arr: o += '['; for (size_t x = 0; x < n.arr.size(); ++x) { if (x) o += ','; node_json(n.arr[x], o); } o += ']'; break;
        case Node::Obj: o += '{'; for (size_t x = 0; x < n.arr.size(); ++x) {
            if (x) o += ','; json_escape_into(o, n.keys[x]); o += ':'; node_json(n.arr[x], o); } o += '}'; break;
    }
}
inline Value node_value(const Node& n) {
    switch (n.type) {
        case Node::Bool: return n.b; case Node::Int: return n.i; case Node::Float: return n.d;
        case Node::Str: return n.s; default: return std::monostate{};
    }
}
inline void flatten_node(const Node& n, const std::string& key, Row& r, const std::string& sep) {
    if (n.type == Node::Obj) {
        for (size_t x = 0; x < n.arr.size(); ++x)
            flatten_node(n.arr[x], key.empty() ? n.keys[x] : key + sep + n.keys[x], r, sep);
    } else if (n.type == Node::Arr) { std::string j; node_json(n, j); r[key.empty() ? "value" : key] = j; }
    else r[key.empty() ? "value" : key] = node_value(n);
}
struct TreeOptions { std::string path; std::string sep = "_"; };
inline bool is_record_array(const Node& n) {
    if (n.type != Node::Arr) return false;
    for (auto& x : n.arr) if (x.type == Node::Obj) return true;
    return false;
}
// root array -> one row per element; root object -> rows of its only array-of-objects
// member, otherwise a single row. `path` (dotted, numeric = array index) selects the array.
inline void rows_from_tree(const Node& root, const TreeOptions& o, std::vector<Row>& out, const char* what = "json") {
    const Node* n = &root;
    if (!o.path.empty()) {
        std::stringstream ps(o.path); std::string seg;
        while (std::getline(ps, seg, '.')) {
            const Node* next = nullptr;
            if (n->type == Node::Obj) next = n->get(seg);
            else if (n->type == Node::Arr && !seg.empty() && seg.find_first_not_of("0123456789") == std::string::npos
                     && std::stoul(seg) < n->arr.size()) next = &n->arr[std::stoul(seg)];
            if (!next) throw ParseError(std::string(what) + ": path '" + o.path + "' not found at '" + seg + "'");
            n = next;
        }
    } else if (n->type == Node::Obj) {
        const Node* only = nullptr; int cnt = 0;
        for (auto& v : n->arr) if (is_record_array(v)) { only = &v; ++cnt; }
        if (cnt == 1) n = only;
    }
    auto one = [&](const Node& item) {
        Row r; flatten_node(item, "", r, o.sep);
    if (!r.empty()) out.push_back(std::move(r));
    };
    if (n->type == Node::Arr) for (auto& item : n->arr) one(item); else one(*n);
}

// ---- CSV / TSV (RFC 4180) -------------------------------------------------------
// detect_types: type unquoted fields with detect(). lossless: type unquoted fields only when the
// number/boolean renders back to exactly the same text ("1.50", "007", "1e5" stay text; an empty
// field is ""). Quoted fields are always text. lossless takes precedence over detect_types.
struct CsvOptions { char delim = ','; bool header = true; bool detect_types = true; char quote = '"'; bool trim = true; bool lossless = false; };

inline std::vector<std::vector<std::pair<std::string, bool>>> csv_records(const std::string& text, const CsvOptions& o) {
    std::vector<std::vector<std::pair<std::string, bool>>> recs, *dummy = nullptr; (void)dummy;
    std::vector<std::pair<std::string, bool>> rec; std::string f; bool quoted = false, in_q = false, any = false;
    size_t qstart = 0, i = 0, n = text.size();
    auto trim_f = [&](std::string s) {
        const char* ws = o.delim == '\t' ? " " : " \t";
        auto a = s.find_first_not_of(ws);
    if (a == std::string::npos) return std::string();
        return s.substr(a, s.find_last_not_of(ws) - a + 1);
    };
    auto end_field = [&] { rec.emplace_back(quoted || !o.trim ? f : trim_f(f), quoted); f.clear(); quoted = false; };
    auto end_record = [&] {
        end_field();
        if (!(rec.size() == 1 && !rec[0].second && rec[0].first.empty())) recs.push_back(std::move(rec));   // skip blank lines
        rec.clear(); any = false;
    };
    for (; i < n; ++i) {
        char c = text[i];
        if (in_q) {
            if (c == o.quote) { if (i + 1 < n && text[i + 1] == o.quote) { f += c; ++i; } else in_q = false; }
            else f += c;
        } else if (c == o.quote && trim(f).empty() && !quoted) { f.clear(); in_q = quoted = any = true; qstart = i; }
        else if (c == o.delim) { end_field(); any = true; }
        else if (c == '\r' || c == '\n') { if (c == '\r' && i + 1 < n && text[i + 1] == '\n') ++i; end_record(); }
        else { f += c; any = true; }
    }
    if (in_q) fail_at("csv", text, qstart, "unterminated quoted field");
    if (any || !f.empty() || !rec.empty()) end_record();
    return recs;
}
inline std::vector<Row> parse_csv(const std::string& in, const CsvOptions& opt = {}) {
    std::string text = in; strip_bom(text);
    auto recs = csv_records(text, opt);
    std::vector<std::string> header; size_t start = 0;
    if (opt.header && !recs.empty()) {
        std::set<std::string> seen;
        for (size_t c = 0; c < recs[0].size(); ++c) {
            std::string h = recs[0][c].first;
    if (h.empty()) h = "col" + std::to_string(c + 1);
            std::string u = h; for (int k = 2; seen.count(u); ++k) u = h + "_" + std::to_string(k);
            seen.insert(u); header.push_back(u);
        }
        start = 1;
    }
    std::vector<Row> rows;
    for (size_t r = start; r < recs.size(); ++r) {
        Row row;
        for (size_t c = 0; c < recs[r].size(); ++c) {
            std::string key = c < header.size() ? header[c] : "col" + std::to_string(c + 1);
            const auto& fld = recs[r][c];
            row[key] = fld.second ? Value{fld.first} : opt.lossless ? detect_lossless(fld.first) : opt.detect_types ? detect(fld.first) : Value{fld.first};
        }
        rows.push_back(std::move(row));
    }
    return rows;
}
// Column names of the first record, de-duplicated exactly as parse_csv names them.
inline std::vector<std::string> csv_header(const std::string& in, const CsvOptions& opt = {}) {
    std::string text = in; strip_bom(text); auto recs = csv_records(text, opt); std::vector<std::string> h; std::set<std::string> seen;
    if (recs.empty()) return h;
    for (size_t c = 0; c < recs[0].size(); ++c) { std::string n = recs[0][c].first; if (n.empty()) n = "col" + std::to_string(c + 1);
        std::string u = n; for (int k = 2; seen.count(u); ++k) u = n + "_" + std::to_string(k); seen.insert(u); h.push_back(u); }
    return h;
}
inline std::vector<Row> parse_tsv(const std::string& text) { CsvOptions o; o.delim = '\t'; return parse_csv(text, o); }
inline std::string csv_field(const std::string& v, const CsvOptions& o) {
    bool need = v.find_first_of(std::string(1, o.delim) + o.quote + "\r\n") != std::string::npos ||
                (!v.empty() && (v.front() == ' ' || v.back() == ' ' || v.front() == '\t'));
    if (!need) return v;
    std::string q(1, o.quote); for (char c : v) { if (c == o.quote) q += c; q += c; } return q + o.quote;
}
// Column order: `order` first (those present), then any other columns sorted.
inline std::vector<std::string> ordered_columns(const std::vector<Row>& rows, const std::vector<std::string>* order) {
    auto all = columns_of(rows); std::vector<std::string> cols;
    if (order) for (auto& c : *order) if (std::find(all.begin(), all.end(), c) != all.end() && std::find(cols.begin(), cols.end(), c) == cols.end()) cols.push_back(c);
    for (auto& c : all) if (std::find(cols.begin(), cols.end(), c) == cols.end()) cols.push_back(c);
    return cols;
}
inline std::string write_csv(const std::vector<Row>& rows, const CsvOptions& opt = {}, const std::vector<std::string>* order = nullptr) {
    auto cols = ordered_columns(rows, order); std::string os;
    if (opt.header) for (size_t i = 0; i < cols.size(); ++i) os += csv_field(cols[i], opt) + (i + 1 < cols.size() ? std::string(1, opt.delim) : "\n");
    for (auto& r : rows)
        for (size_t i = 0; i < cols.size(); ++i) {
            auto it = r.find(cols[i]);
            os += (it == r.end() ? "" : csv_field(value_to_string(it->second), opt)) + (i + 1 < cols.size() ? std::string(1, opt.delim) : "\n");
        }
    return os;
}

// ---- JSON (RFC 8259) ---------------------------------------------------------------
class JsonParser {
    const std::string& t; size_t p = 0; const char* what;
    [[noreturn]] void err(const std::string& m) { fail_at(what, t, p, m); }
    void ws() { while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r')) ++p; }
    unsigned hex4() {
        if (p + 4 > t.size()) err("truncated \\u escape");
        unsigned v = 0; for (int k = 0; k < 4; ++k) { char c = t[p++]; v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else { --p; err("bad \\u escape"); } }
        return v;
    }
    std::string str() {
        std::string o; ++p;
        for (;;) {
            if (p >= t.size()) err("unterminated string");
            unsigned char c = t[p++];
            if (c == '"') return o;
            if (c < 0x20) { --p; err("control character in string"); }
            if (c != '\\') { o += char(c); continue; }
            if (p >= t.size()) err("unterminated string");
            char e = t[p++];
            switch (e) {
                case '"': o += '"'; break; case '\\': o += '\\'; break; case '/': o += '/'; break;
                case 'b': o += '\b'; break; case 'f': o += '\f'; break; case 'n': o += '\n'; break;
                case 'r': o += '\r'; break; case 't': o += '\t'; break;
                case 'u': { unsigned cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00) {
                        if (p + 1 < t.size() && t[p] == '\\' && t[p + 1] == 'u') { p += 2; unsigned lo = hex4();
                            if (lo < 0xDC00 || lo > 0xDFFF) err("bad surrogate pair"); cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); }
                        else err("lone surrogate");
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) err("lone surrogate");
                    append_utf8(o, cp); break; }
                default: --p; err(std::string("bad escape \\") + e);
            }
        }
    }
    Node value(int depth) {
        if (depth > 256) err("nesting too deep");
        ws();
    if (p >= t.size()) err("unexpected end of input");
        Node n; char c = t[p];
        if (c == '{') {
            n.type = Node::Obj; ++p; ws();
            if (p < t.size() && t[p] == '}') { ++p; return n; }
            for (;;) {
                ws();
    if (p >= t.size() || t[p] != '"') err("expected a string key");
                n.keys.push_back(str()); ws();
                if (p >= t.size() || t[p] != ':') err("expected ':'");
                ++p; n.arr.push_back(value(depth + 1)); ws();
                if (p < t.size() && t[p] == ',') { ++p; continue; }
                if (p < t.size() && t[p] == '}') { ++p; return n; }
                err("expected ',' or '}'");
            }
        }
        if (c == '[') {
            n.type = Node::Arr; ++p; ws();
            if (p < t.size() && t[p] == ']') { ++p; return n; }
            for (;;) {
                n.arr.push_back(value(depth + 1)); ws();
                if (p < t.size() && t[p] == ',') { ++p; continue; }
                if (p < t.size() && t[p] == ']') { ++p; return n; }
                err("expected ',' or ']'");
            }
        }
        if (c == '"') { n.type = Node::Str; n.s = str(); return n; }
        if (t.compare(p, 4, "true") == 0)  { p += 4; n.type = Node::Bool; n.b = true; return n; }
        if (t.compare(p, 5, "false") == 0) { p += 5; n.type = Node::Bool; return n; }
        if (t.compare(p, 4, "null") == 0)  { p += 4; return n; }
        size_t a = p; while (p < t.size() && std::string("+-.eE0123456789").find(t[p]) != std::string::npos) ++p;
        bool is_int; std::string tok = t.substr(a, p - a);
        if (!number_token(tok, is_int)) { p = a; err("invalid value"); }
        Value v = number_value(tok, is_int);
        if (std::holds_alternative<std::string>(v)) { p = a; err("number out of range"); }
        return Node::of(v);
    }
public:
    JsonParser(const std::string& text, const char* w = "json") : t(text), what(w) {}
    Node document() {
        ws(); Node n = value(0); ws();
        if (p < t.size()) err("unexpected content after the JSON value");
        return n;
    }
    Node next_line_value() { return value(0); }
};
inline std::vector<Row> parse_json(const std::string& in, const TreeOptions& opt = {}) {
    std::string text = in; strip_bom(text);
    if (trim(text).empty()) return {};
    std::vector<Row> rows; rows_from_tree(JsonParser(text).document(), opt, rows); return rows;
}
inline std::vector<Row> parse_jsonl(const std::string& in, const TreeOptions& opt = {}) {
    std::string text = in; strip_bom(text);
    std::vector<Row> rows; std::istringstream is(text); std::string line; size_t no = 0;
    while (std::getline(is, line)) {
        ++no;
    if (trim(line).empty()) continue;
        try { rows_from_tree(JsonParser(line, "jsonl").document(), opt, rows, "jsonl"); }
        catch (const ParseError& e) { std::string m = e.what(); auto k = m.find("line 1:");
            throw ParseError("jsonl: line " + std::to_string(no) + (k == std::string::npos ? ": " + m : m.substr(k + 6))); }
    }
    return rows;
}
inline void json_value_into(std::string& o, const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) o += "null";
    else if (std::holds_alternative<bool>(v)) o += std::get<bool>(v) ? "true" : "false";
    else if (std::holds_alternative<double>(v)) o += std::isfinite(std::get<double>(v)) ? fmt_double(std::get<double>(v)) : "null";
    else if (std::holds_alternative<std::string>(v)) json_escape_into(o, std::get<std::string>(v));
    else o += value_to_string(v);
}
inline std::string json_row(const Row& r) {
    std::map<std::string, Value> sorted(r.begin(), r.end()); std::string o = "{"; bool first = true;
    for (auto& kv : sorted) { if (!first) o += ", "; first = false; json_escape_into(o, kv.first); o += ": "; json_value_into(o, kv.second); }
    return o + "}";
}
inline std::string write_json(const std::vector<Row>& rows) {
    std::string o = "[\n";
    for (size_t i = 0; i < rows.size(); ++i) o += "  " + json_row(rows[i]) + (i + 1 < rows.size() ? ",\n" : "\n");
    return o + "]\n";
}
inline std::string write_jsonl(const std::vector<Row>& rows) {
    std::string o; for (auto& r : rows) o += json_row(r) + "\n"; return o;
}

// ---- XML ---------------------------------------------------------------------------
struct XmlNode {
    std::string name; std::vector<std::pair<std::string, std::string>> attrs;
    std::vector<XmlNode> kids; std::string text;
    const std::string* attr(const std::string& n) const { for (auto& a : attrs) if (a.first == n) return &a.second; return nullptr; }
};
inline std::string xml_local(const std::string& n) { auto c = n.rfind(':'); return c == std::string::npos ? n : n.substr(c + 1); }
inline std::string xml_decode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { o += s[i]; continue; }
        auto e = s.find(';', i);
    if (e == std::string::npos || e - i > 12) { o += s[i]; continue; }
        std::string n = s.substr(i + 1, e - i - 1);
        if (n == "amp") o += '&'; else if (n == "lt") o += '<'; else if (n == "gt") o += '>';
        else if (n == "quot") o += '"'; else if (n == "apos") o += '\'';
        else if (n.size() > 1 && n[0] == '#') {
            bool hex = n[1] == 'x' || n[1] == 'X'; std::string d = n.substr(hex ? 2 : 1);
            if (d.empty() || d.find_first_not_of(hex ? "0123456789abcdefABCDEF" : "0123456789") != std::string::npos) { o += s[i]; continue; }
            unsigned long cp = std::strtoul(d.c_str(), nullptr, hex ? 16 : 10);
            if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) { o += s[i]; continue; }
            append_utf8(o, (unsigned)cp);
        } else { o += s[i]; continue; }
        i = e;
    }
    return o;
}
class XmlParser {
    const std::string& t; size_t p = 0;
    [[noreturn]] void err(const std::string& m) { fail_at("xml", t, p, m); }
    void ws() { while (p < t.size() && std::isspace((unsigned char)t[p])) ++p; }
    bool at(const char* s) const { return t.compare(p, std::strlen(s), s) == 0; }
    void skip_to(const char* end, const char* what) {
        auto e = t.find(end, p);
    if (e == std::string::npos) err(std::string("unterminated ") + what); p = e + std::strlen(end);
    }
    std::string name() {
        size_t a = p; while (p < t.size() && (std::isalnum((unsigned char)t[p]) || t[p] == '_' || t[p] == '-' || t[p] == '.' || t[p] == ':' || (unsigned char)t[p] >= 0x80)) ++p;
        if (p == a) err("expected a name"); return t.substr(a, p - a);
    }
    void misc() {      // whitespace, comments, processing instructions, doctype
        for (;;) { ws();
            if (at("<?")) skip_to("?>", "processing instruction");
            else if (at("<!--")) skip_to("-->", "comment");
            else if (at("<!DOCTYPE")) { int d = 0; while (p < t.size()) { char c = t[p++];
    if (c == '[') ++d; else if (c == ']') --d; else if (c == '>' && d <= 0) break; } }
            else return; }
    }
    XmlNode element(int depth) {
        if (depth > 200) err("nesting too deep");
        if (p >= t.size() || t[p] != '<') err("expected '<'");
        ++p; XmlNode n; n.name = name();
        for (;;) {
            ws();
    if (p >= t.size()) err("unterminated start tag <" + n.name + ">");
            if (at("/>")) { p += 2; return n; }
            if (t[p] == '>') { ++p; break; }
            std::string an = name(); ws();
    if (p >= t.size() || t[p] != '=') err("attribute '" + an + "' has no value");
            ++p; ws();
    if (p >= t.size() || (t[p] != '"' && t[p] != '\'')) err("attribute value must be quoted");
            char q = t[p++]; auto e = t.find(q, p);
    if (e == std::string::npos) err("unterminated attribute value");
            n.attrs.emplace_back(an, xml_decode(t.substr(p, e - p))); p = e + 1;
        }
        for (;;) {
            if (p >= t.size()) err("missing closing tag for <" + n.name + ">");
            if (at("</")) { p += 2; std::string c = name(); ws();
                if (c != n.name) err("closing tag </" + c + "> does not match <" + n.name + ">");
                if (p >= t.size() || t[p] != '>') err("expected '>'"); ++p; return n; }
            if (at("<!--")) skip_to("-->", "comment");
            else if (at("<![CDATA[")) { p += 9; auto e = t.find("]]>", p);
    if (e == std::string::npos) err("unterminated CDATA");
                n.text += t.substr(p, e - p); p = e + 3; }
            else if (at("<?")) skip_to("?>", "processing instruction");
            else if (t[p] == '<') n.kids.push_back(element(depth + 1));
            else { auto e = t.find('<', p);
    if (e == std::string::npos) e = t.size(); n.text += xml_decode(t.substr(p, e - p)); p = e; }
        }
    }
public:
    explicit XmlParser(const std::string& s) : t(s) {}
    XmlNode document() {
        misc(); XmlNode r = element(0); misc();
        if (p < t.size()) err("unexpected content after the root element"); return r;
    }
};
inline XmlNode xml_parse(const std::string& in) {
    std::string text = in; strip_bom(text);
    if (trim(text).empty()) throw ParseError("xml: empty document");
    return XmlParser(text).document();
}
inline std::string xml_inner_text(const XmlNode& n) {
    std::string o = n.text; for (auto& k : n.kids) o += xml_inner_text(k); return o;
}
inline void xml_find(const XmlNode& n, const std::string& local, std::vector<const XmlNode*>& out) {
    for (auto& k : n.kids) { if (xml_local(k.name) == local) out.push_back(&k); else xml_find(k, local, out); }
}
// One element -> row columns. Attributes and child elements become columns;
// nested elements are joined with sep. `typed` = false keeps all text as strings.
inline void xml_fields(const XmlNode& e, const std::string& key, Row& r, const std::string& sep, bool typed) {
    auto val = [&](const std::string& s) { return typed ? detect(s) : (trim(s).empty() ? Value{std::monostate{}} : Value{trim(s)}); };
    std::string tx = trim(e.text), pre = key.empty() ? "" : key + sep;
    if (e.kids.empty()) {
        if (!tx.empty() || e.attrs.empty()) add_unique(r, key.empty() ? "value" : key, val(tx));
        for (auto& a : e.attrs) add_unique(r, pre + sanitize_key(a.first), val(a.second));
        return;
    }
    for (auto& a : e.attrs) add_unique(r, pre + sanitize_key(a.first), val(a.second));
    if (!tx.empty()) add_unique(r, pre + "text", val(tx));
    for (auto& k : e.kids) xml_fields(k, pre + sanitize_key(k.name), r, sep, typed);
}
inline void merge_numbered(Row& r, const std::string& base) {   // category, category_2 ... -> "a, b"
    std::string joined; bool any = false;
    for (int n = 1;; ++n) {
        std::string k = n == 1 ? base : base + "_" + std::to_string(n); auto it = r.find(k);
    if (it == r.end()) break;
        std::string v = value_to_string(it->second);
    if (n > 1) r.erase(it);
        if (!v.empty()) { joined += (any ? ", " : "") + v; any = true; }
    }
    if (any) r[base] = joined;
}
inline void set_iso(Row& r, const char* to, const std::string& from_key) {
    auto it = r.find(from_key); std::string iso;
    if (it != r.end() && date_to_iso(value_to_string(it->second), iso)) r[to] = iso;
}
// RSS 2.0 / RSS 1.0 (RDF): one row per <item>. Adds `published` (ISO 8601 UTC) and
// joins repeated <category> values.
inline std::vector<Row> feed_rss_rows(const XmlNode& root) {
    std::vector<const XmlNode*> items; xml_find(root, "item", items);
    std::vector<Row> rows;
    for (auto* it : items) {
        Row r; for (auto& k : it->kids) xml_fields(k, sanitize_key(k.name), r, "_", false);
        merge_numbered(r, "category"); merge_numbered(r, "dc_subject");
        if (r.count("enclosure_length")) r["enclosure_length"] = detect(value_to_string(r["enclosure_length"]));
        set_iso(r, "published", r.count("pubDate") ? "pubDate" : "dc_date");
        rows.push_back(std::move(r));
    }
    return rows;
}
// Atom 1.0: one row per <entry>.
inline std::vector<Row> feed_atom_rows(const XmlNode& root) {
    std::vector<const XmlNode*> entries; xml_find(root, "entry", entries);
    std::vector<Row> rows;
    for (auto* e : entries) {
        Row r; std::string cats;
        for (auto& k : e->kids) {
            std::string ln = xml_local(k.name), tx = trim(xml_inner_text(k));
            if (ln == "title" || ln == "id" || ln == "updated" || ln == "published" || ln == "summary" || ln == "rights" || ln == "content") {
                if (!r.count(ln)) r[ln] = tx;
                if (ln == "content" && k.attr("src")) r["content_src"] = *k.attr("src");
            } else if (ln == "author" && !r.count("author_name")) {
                for (auto& a : k.kids) { auto an = xml_local(a.name);
                    if (an == "name" || an == "email" || an == "uri") r["author_" + an] = trim(xml_inner_text(a)); }
            } else if (ln == "link" && k.attr("href")) {
                std::string rel = k.attr("rel") ? *k.attr("rel") : "alternate";
                if (rel == "alternate" && !r.count("link")) r["link"] = *k.attr("href");
                else if (rel == "enclosure" && !r.count("enclosure_url")) {
                    r["enclosure_url"] = *k.attr("href");
                    if (k.attr("type")) r["enclosure_type"] = *k.attr("type");
                    if (k.attr("length")) r["enclosure_length"] = detect(*k.attr("length")); }
            } else if (ln == "category") {
                std::string c = k.attr("term") ? *k.attr("term") : tx;
    if (!c.empty()) cats += (cats.empty() ? "" : ", ") + c;
            }
        }
        if (!cats.empty()) r["category"] = cats;
        std::string iso;
        for (const char* f : {"updated", "published"}) { auto it = r.find(f);
    if (it != r.end() && date_to_iso(value_to_string(it->second), iso)) it->second = iso; }
        rows.push_back(std::move(r));
    }
    return rows;
}
inline bool is_feed_root(const XmlNode& n) { auto l = xml_local(n.name); return l == "rss" || l == "feed" || l == "RDF"; }
inline std::vector<Row> feed_rows(const XmlNode& root) {
    auto l = xml_local(root.name);
    if (l == "rss" || l == "RDF") return feed_rss_rows(root);
    if (l == "feed") return feed_atom_rows(root);
    throw ParseError("feed: root element <" + root.name + "> is not rss, feed (Atom) or rdf:RDF");
}
inline std::vector<Row> parse_feed(const std::string& text) { return feed_rows(xml_parse(text)); }
inline std::vector<Row> parse_rss(const std::string& text) {
    auto root = xml_parse(text); auto l = xml_local(root.name);
    if (l != "rss" && l != "RDF") throw ParseError("rss: root element <" + root.name + "> is not <rss> or <rdf:RDF>");
    return feed_rss_rows(root);
}
inline std::vector<Row> parse_atom(const std::string& text) {
    auto root = xml_parse(text);
    if (xml_local(root.name) != "feed") throw ParseError("atom: root element <" + root.name + "> is not <feed>");
    return feed_atom_rows(root);
}
struct XmlOptions { std::string record; std::string sep = "_"; };
// Records: elements named `record` option, else <record> elements, else the root's
// children. RSS/Atom/RDF documents are recognised and read as feeds.
inline std::vector<Row> parse_xml(const std::string& text, const XmlOptions& opt = {}) {
    XmlNode root = xml_parse(text);
    if (opt.record.empty() && is_feed_root(root)) return feed_rows(root);
    std::vector<const XmlNode*> recs;
    std::string want = opt.record.empty() ? "record" : opt.record;
    xml_find(root, want, recs);
    if (recs.empty() && opt.record.empty()) for (auto& k : root.kids) recs.push_back(&k);
    if (recs.empty() && !opt.record.empty()) throw ParseError("xml: no <" + opt.record + "> elements found");
    if (recs.empty() && root.kids.empty()) recs.push_back(&root);
    std::vector<Row> rows;
    for (auto* e : recs) { Row r; xml_fields(*e, "", r, opt.sep, true); rows.push_back(std::move(r)); }
    return rows;
}
inline std::string xml_escape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') continue;   // not legal in XML 1.0
        switch (c) { case '&': out += "&amp;"; break; case '<': out += "&lt;"; break; case '>': out += "&gt;"; break;
                     case '"': out += "&quot;"; break; case '\'': out += "&apos;"; break; default: out += char(c); }
    }
    return out;
}
inline std::string write_xml(const std::vector<Row>& rows) {
    std::string os = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<root>\n"; auto cols = columns_of(rows);
    for (auto& r : rows) { os += "  <record>";
        for (auto& c : cols) { auto it = r.find(c);
    if (it == r.end()) continue;
            std::string tag = sanitize_key(c); os += "<" + tag + ">" + xml_escape(value_to_string(it->second)) + "</" + tag + ">"; }
        os += "</record>\n"; }
    return os + "</root>\n";
}
inline std::string write_rss(const std::vector<Row>& rows) {
    auto g = [](const Row& r, const char* k) { auto it = r.find(k); return it == r.end() ? std::string() : xml_escape(value_to_string(it->second)); };
    std::string os = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\">\n<channel>\n<title>feed</title>\n";
    for (auto& r : rows) { os += "<item>";
        for (const char* k : {"title", "link", "description", "guid", "pubDate", "author", "category"}) {
            std::string v = g(r, k);
    if (!v.empty()) os += std::string("<") + k + ">" + v + "</" + k + ">"; }
        os += "</item>\n"; }
    return os + "</channel>\n</rss>\n";
}
inline std::string write_atom(const std::vector<Row>& rows) {
    auto g = [](const Row& r, const char* k) { auto it = r.find(k); return it == r.end() ? std::string() : xml_escape(value_to_string(it->second)); };
    std::string os = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<feed xmlns=\"http://www.w3.org/2005/Atom\">\n<title>feed</title>\n";
    for (auto& r : rows) { os += "<entry>";
        for (const char* k : {"title", "id", "updated", "published", "summary", "content"}) {
            std::string v = g(r, k);
    if (!v.empty()) os += std::string("<") + k + ">" + v + "</" + k + ">"; }
        std::string l = g(r, "link");
    if (!l.empty()) os += "<link href=\"" + l + "\"/>";
        std::string a = g(r, "author_name");
    if (!a.empty()) os += "<author><name>" + a + "</name></author>";
        os += "</entry>\n"; }
    return os + "</feed>\n";
}

// ---- YAML (block + flow collections, scalars, block scalars) ---------------------
inline Value yaml_plain(const std::string& s) {
    if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") return std::monostate{};
    if (s == "true" || s == "True" || s == "TRUE") return true;
    if (s == "false" || s == "False" || s == "FALSE") return false;
    if (s == ".inf" || s == ".Inf" || s == "+.inf") return std::numeric_limits<double>::infinity();
    if (s == "-.inf" || s == "-.Inf") return -std::numeric_limits<double>::infinity();
    if (s == ".nan" || s == ".NaN" || s == ".NAN") return std::numeric_limits<double>::quiet_NaN();
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'o')) {
        int base = s[1] == 'x' ? 16 : 8; char* e; errno = 0; long long v = std::strtoll(s.c_str() + 2, &e, base);
        if (!*e && errno != ERANGE) return v;
    }
    bool is_int; std::string u = s[0] == '+' ? s.substr(1) : s;
    if (number_token(u, is_int)) return number_value(u, is_int);
    return s;
}
class YamlParser {
    std::vector<std::string> L; size_t i = 0; int depth_ = 0;
    struct Depth { YamlParser& p; explicit Depth(YamlParser& q) : p(q) { if (++p.depth_ > 200) p.err("nesting too deep"); } ~Depth() { --p.depth_; } };
    [[noreturn]] void err(const std::string& m) { throw ParseError("yaml: line " + std::to_string(i + 1) + ": " + m); }
    static int indent_of(const std::string& l, size_t no) {
        size_t k = 0; while (k < l.size() && l[k] == ' ') ++k;
        if (k < l.size() && l[k] == '\t') throw ParseError("yaml: line " + std::to_string(no + 1) + ": tab used for indentation");
        return int(k);
    }
    static std::string strip_comment(const std::string& s) {
        char q = 0;
        for (size_t k = 0; k < s.size(); ++k) {
            char c = s[k];
            if (q) { if (c == '\\' && q == '"') ++k; else if (c == q) { if (q == '\'' && k + 1 < s.size() && s[k + 1] == '\'') ++k; else q = 0; } }
            else if ((c == '"' || c == '\'') && (k == 0 || std::strchr(" \t[{,:-", s[k - 1]))) q = c;
            else if (c == '#' && (k == 0 || s[k - 1] == ' ' || s[k - 1] == '\t')) return s.substr(0, k);
        }
        return s;
    }
    static std::string rtrim(std::string s) { while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back(); return s; }
    bool skip_blank() {
        while (i < L.size()) { std::string t = trim(L[i]);
    if (!t.empty() && t[0] != '#') return true; ++i; }
        return false;
    }
    std::string content(size_t line) { return rtrim(strip_comment(L[line].substr(indent_of(L[line], line)))); }
    // position of the ':' ending a mapping key, or npos
    size_t key_colon(const std::string& c) {
        size_t k = 0; char q = c.empty() ? 0 : c[0];
        if (q == '"' || q == '\'') {
            for (k = 1; k < c.size(); ++k) { if (q == '"' && c[k] == '\\') ++k; else if (c[k] == q) { if (q == '\'' && k + 1 < c.size() && c[k + 1] == '\'') ++k; else break; } }
            if (k >= c.size()) return std::string::npos;
            ++k; while (k < c.size() && c[k] == ' ') ++k;
            return (k < c.size() && c[k] == ':' && (k + 1 == c.size() || c[k + 1] == ' ')) ? k : std::string::npos;
        }
        if (!c.empty() && (c[0] == '[' || c[0] == '{')) return std::string::npos;
        for (k = 0; k < c.size(); ++k) if (c[k] == ':' && (k + 1 == c.size() || c[k + 1] == ' ')) return k;
        return std::string::npos;
    }
    std::string quoted(const std::string& s, size_t& k) {      // s[k] is the opening quote
        char q = s[k++]; std::string o;
        for (;; ++k) {
            if (k >= s.size()) err("unterminated quoted string (multi-line quoted scalars are not supported)");
            char c = s[k];
            if (q == '\'') { if (c == '\'') { if (k + 1 < s.size() && s[k + 1] == '\'') { o += '\''; ++k; } else { ++k; return o; } } else o += c; continue; }
            if (c == '"') { ++k; return o; }
            if (c != '\\') { o += c; continue; }
            if (++k >= s.size()) err("bad escape");
            switch (s[k]) {
                case 'n': o += '\n'; break; case 't': o += '\t'; break; case 'r': o += '\r'; break; case '0': o += '\0'; break;
                case 'a': o += '\a'; break; case 'b': o += '\b'; break; case 'e': o += '\x1b'; break; case 'f': o += '\f'; break;
                case 'v': o += '\v'; break; case ' ': o += ' '; break; case '/': o += '/'; break; case '"': o += '"'; break; case '\\': o += '\\'; break;
                case 'x': case 'u': case 'U': { int n = s[k] == 'x' ? 2 : s[k] == 'u' ? 4 : 8;
                    std::string h = s.substr(k + 1, n);
    if (h.size() != size_t(n) || h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) err("bad escape");
                    append_utf8(o, (unsigned)std::strtoul(h.c_str(), nullptr, 16)); k += n; break; }
                default: err(std::string("unknown escape \\") + s[k]);
            }
        }
    }
    Node scalar(const std::string& s) {
        Node n;
        if (!s.empty() && (s[0] == '"' || s[0] == '\'')) {
            size_t k = 0; n.type = Node::Str; n.s = quoted(s, k);
            if (!trim(s.substr(k)).empty()) err("unexpected text after quoted scalar");
            return n;
        }
        if (!s.empty() && (s[0] == '&' || s[0] == '*' || s[0] == '!')) err("anchors, aliases and tags are not supported");
        return Node::of(yaml_plain(s));
    }
    Node flow(const std::string& s, size_t& k, int depth) {
        if (depth > 100) err("nesting too deep");
        auto sp = [&] { while (k < s.size() && s[k] == ' ') ++k; };
        sp();
    if (k >= s.size()) err("unexpected end of flow collection");
        Node n;
        if (s[k] == '[' || s[k] == '{') {
            char close = s[k] == '[' ? ']' : '}'; n.type = close == ']' ? Node::Arr : Node::Obj; ++k; sp();
            if (k < s.size() && s[k] == close) { ++k; return n; }
            for (;;) {
                if (n.type == Node::Obj) {
                    sp(); std::string key;
                    if (k < s.size() && (s[k] == '"' || s[k] == '\'')) key = quoted(s, k);
                    else { size_t a = k; while (k < s.size() && s[k] != ',' && s[k] != close && !(s[k] == ':' && (k + 1 >= s.size() || s[k + 1] == ' '))) ++k; key = trim(s.substr(a, k - a)); }
                    sp();
    if (k < s.size() && s[k] == ':') { ++k; n.keys.push_back(key); n.arr.push_back(flow(s, k, depth + 1)); }
                    else { n.keys.push_back(key); n.arr.emplace_back(); }
                } else n.arr.push_back(flow(s, k, depth + 1));
                sp();
    if (k < s.size() && s[k] == ',') { ++k; sp();
    if (k < s.size() && s[k] == close) { ++k; return n; } continue; }
                if (k < s.size() && s[k] == close) { ++k; return n; }
                err("expected ',' or '" + std::string(1, close) + "' in flow collection (multi-line flow collections are not supported)");
            }
        }
        if (s[k] == '"' || s[k] == '\'') { n.type = Node::Str; n.s = quoted(s, k); return n; }
        size_t a = k; while (k < s.size() && s[k] != ',' && s[k] != ']' && s[k] != '}' && !(s[k] == ':' && k + 1 < s.size() && s[k + 1] == ' ')) ++k;
        return scalar(trim(s.substr(a, k - a)));
    }
    Node inline_value(const std::string& s) {
        if (!s.empty() && (s[0] == '[' || s[0] == '{')) { size_t k = 0; Node n = flow(s, k, 0);
    if (!trim(s.substr(k)).empty()) err("unexpected text after flow collection"); return n; }
        return scalar(s);
    }
    Node block_scalar(const std::string& hdr, int parent) {
        char style = hdr[0], chomp = 'c'; int explicit_ind = 0;
        for (size_t k = 1; k < hdr.size(); ++k) { if (hdr[k] == '-' || hdr[k] == '+') chomp = hdr[k]; else if (std::isdigit((unsigned char)hdr[k])) explicit_ind = hdr[k] - '0'; else err("bad block scalar header"); }
        ++i; std::vector<std::string> lines; int bi = explicit_ind ? parent + explicit_ind : -1;
        for (; i < L.size(); ++i) {
            const std::string& l = L[i];
            if (trim(l).empty()) { lines.push_back(""); continue; }
            int ind = int(l.find_first_not_of(' '));
    if (bi < 0) bi = ind;
            if (ind <= parent || ind < bi) break;
            lines.push_back(l.substr(bi));
        }
        size_t last = lines.size(); while (last > 0 && lines[last - 1].empty()) --last;
        size_t trailing = lines.size() - last; lines.resize(last);
        std::string o;
        if (style == '|') { for (size_t k = 0; k < lines.size(); ++k) o += (k ? "\n" : "") + lines[k]; }
        else for (size_t k = 0; k < lines.size(); ++k) {
            if (k) { if (lines[k].empty()) o += "\n"; else if (lines[k - 1].empty() || lines[k][0] == ' ' || lines[k - 1][0] == ' ') { if (!lines[k - 1].empty()) o += "\n"; } else o += " "; }
            o += lines[k];
        }
        if (!lines.empty()) { if (chomp == 'c') o += "\n"; else if (chomp == '+') o += std::string(trailing + 1, '\n'); }
        Node n; n.type = Node::Str; n.s = o; return n;
    }
    Node value_after(const std::string& rest, int parent) {   // rest = text after "key:" or "- "
        if (rest[0] == '|' || rest[0] == '>') return block_scalar(rest, parent);
        Node n = inline_value(rest); ++i; return n;
    }
    Node block(int min_indent) {
        Depth guard(*this);
        if (!skip_blank()) return {};
        int ind = indent_of(L[i], i);
    if (ind < min_indent) return {};
        std::string c = content(i);
        if (c == "-" || c.compare(0, 2, "- ") == 0) return seq(ind);
        if (key_colon(c) != std::string::npos) return map(ind);
        if (c == "---" || c == "...") { ++i; return block(min_indent); }
        Node n = value_after(c, ind - 1); return n;
    }
    Node seq(int ind) {
        Depth guard(*this);
        Node n; n.type = Node::Arr;
        while (skip_blank()) {
            int cur = indent_of(L[i], i);
    if (cur < ind) break;
            std::string c = content(i);
            if (cur > ind) err("unexpected indentation");
            if (!(c == "-" || c.compare(0, 2, "- ") == 0)) break;
            size_t off = 1; while (off < c.size() && c[off] == ' ') ++off;
            if (off >= c.size()) { ++i; n.arr.push_back(child(ind + 1)); }
            else { L[i] = std::string(ind + off, ' ') + c.substr(off); n.arr.push_back(block(ind + int(off))); }
        }
        return n;
    }
    Node child(int min_indent) {      // value on the following lines (or null)
        if (!skip_blank()) return {};
        int ind = indent_of(L[i], i); std::string c = content(i);
        if (ind >= min_indent) return block(min_indent);
        return {};
    }
    Node map(int ind) {
        Depth guard(*this);
        Node n; n.type = Node::Obj;
        while (skip_blank()) {
            int cur = indent_of(L[i], i);
    if (cur < ind) break;
            std::string c = content(i);
            if (c == "---" || c == "...") break;
            if (cur > ind) err("unexpected indentation");
            size_t kc = key_colon(c);
            if (kc == std::string::npos) { if (c == "-" || c.compare(0, 2, "- ") == 0) break; err("expected 'key: value'"); }
            std::string kt = rtrim(c.substr(0, kc)), key;
            if (!kt.empty() && (kt[0] == '"' || kt[0] == '\'')) { size_t k = 0; key = quoted(kt, k); } else {
                if (!kt.empty() && (kt[0] == '?' || kt[0] == '&' || kt[0] == '*' || kt[0] == '!')) err("complex keys, anchors and tags are not supported");
                key = kt; }
            std::string rest = trim(c.substr(kc + 1)); Node v;
            if (rest.empty()) {
                ++i;
    if (!skip_blank()) { v = Node(); }
                else { int ni = indent_of(L[i], i); std::string nc = content(i);
                    if (ni > ind) v = block(ni);
                    else if (ni == ind && (nc == "-" || nc.compare(0, 2, "- ") == 0)) v = seq(ind);
                    else v = Node(); }
            } else v = value_after(rest, ind);
            bool dup = false; for (size_t x = 0; x < n.keys.size(); ++x) if (n.keys[x] == key) { n.arr[x] = v; dup = true; }
            if (!dup) { n.keys.push_back(key); n.arr.push_back(std::move(v)); }
        }
        return n;
    }
public:
    std::vector<Node> documents(const std::string& in) {
        std::string text = in; strip_bom(text);
        std::string line; std::istringstream is(text);
        while (std::getline(is, line)) { if (!line.empty() && line.back() == '\r') line.pop_back(); L.push_back(line); }
        std::vector<Node> docs;
        while (i < L.size()) {
            if (!skip_blank()) break;
            std::string t = trim(L[i]);
            if (t[0] == '%') { ++i; continue; }
            if (t == "---") { ++i;
    if (!skip_blank()) break; }
            else if (t.compare(0, 4, "--- ") == 0) { L[i] = std::string(4, ' ') + t.substr(4); }
            else if (t == "...") { ++i; continue; }
            Node d = block(0);
            if (skip_blank()) { std::string t2 = trim(L[i]);
    if (t2 != "---" && t2 != "..." && t2.compare(0, 4, "--- ") != 0) err("unexpected content (check indentation)"); }
            docs.push_back(std::move(d));
        }
        return docs;
    }
};
inline std::vector<Row> parse_yaml(const std::string& text, const TreeOptions& opt = {}) {
    std::vector<Row> rows;
    for (auto& d : YamlParser().documents(text)) rows_from_tree(d, opt, rows, "yaml");
    return rows;
}
inline bool yaml_needs_quotes(const std::string& s) {
    if (s.empty() || s.front() == ' ' || s.back() == ' ') return true;
    if (!std::holds_alternative<std::string>(yaml_plain(s))) return true;      // would read back as null/bool/number
    if (std::string("-?:,[]{}#&*!|>'\"%@`").find(s[0]) != std::string::npos) return true;
    if (s.find(": ") != std::string::npos || s.find(" #") != std::string::npos || s.back() == ':') return true;
    for (unsigned char c : s) if (c < 0x20 || c == 0x7F) return true;
    return false;
}
inline std::string yaml_scalar(const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "null";
    if (std::holds_alternative<std::string>(v)) {
        const std::string& s = std::get<std::string>(v);
        if (!yaml_needs_quotes(s)) return s;
        std::string o; json_escape_into(o, s); return o;
    }
    if (std::holds_alternative<double>(v) && !std::isfinite(std::get<double>(v))) {
        double d = std::get<double>(v); return std::isnan(d) ? ".nan" : d < 0 ? "-.inf" : ".inf"; }
    return value_to_string(v);
}
inline std::string write_yaml(const std::vector<Row>& rows) {
    std::string os;
    for (auto& r : rows) { bool first = true; std::map<std::string, Value> sorted(r.begin(), r.end());
        if (sorted.empty()) { os += "- {}\n"; continue; }
        for (auto& kv : sorted) { os += (first ? "- " : "  ") + yaml_scalar(Value{kv.first}) + ": " + yaml_scalar(kv.second) + "\n"; first = false; } }
    return os.empty() ? "[]\n" : os;
}

// ---- INI -----------------------------------------------------------------------------
// [section] starts a row with column "section"; keys before any section form one
// row without it. Values: "quoted" (escapes allowed), 'literal', or bare text
// (inline ` ;comment` / ` #comment` removed). Both `key=value` and `key: value`.
inline std::vector<Row> parse_ini(const std::string& in) {
    std::string text = in; strip_bom(text);
    std::vector<Row> rows; std::istringstream is(text); std::string line; Row cur; bool have = false; size_t no = 0;
    auto fail = [&](const std::string& m) { throw ParseError("ini: line " + std::to_string(no) + ": " + m); };
    while (std::getline(is, line)) {
        ++no; std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;
        if (t[0] == '[') {
            auto e = t.find(']');
    if (e == std::string::npos) fail("section header is missing ']'");
            std::string after = trim(t.substr(e + 1));
    if (!after.empty() && after[0] != ';' && after[0] != '#') fail("unexpected text after section header");
            if (have) rows.push_back(std::move(cur));
            cur = Row(); have = true; cur["section"] = trim(t.substr(1, e - 1)); continue;
        }
        size_t sep = t.find_first_of("=:");
        std::string key = trim(sep == std::string::npos ? t : t.substr(0, sep)), val;
        if (key.empty()) fail("missing key name");
        Value v{std::string()};
        if (sep != std::string::npos) {
            val = trim(t.substr(sep + 1));
            if (!val.empty() && val[0] == '"') {
                std::string o; size_t k = 1; bool closed = false;
                for (; k < val.size(); ++k) {
                    if (val[k] == '\\' && k + 1 < val.size()) { char e = val[++k]; o += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e; }
                    else if (val[k] == '"') { closed = true; ++k; break; } else o += val[k];
                }
                if (!closed) fail("unterminated quoted value");
                std::string after = trim(val.substr(k));
    if (!after.empty() && after[0] != ';' && after[0] != '#') fail("unexpected text after quoted value");
                v = o;
            } else if (!val.empty() && val[0] == '\'') {
                auto e = val.find('\'', 1);
    if (e == std::string::npos) fail("unterminated quoted value");
                v = val.substr(1, e - 1);
            } else {
                for (size_t k = 1; k < val.size(); ++k) if ((val[k] == ';' || val[k] == '#') && (val[k - 1] == ' ' || val[k - 1] == '\t')) { val = trim(val.substr(0, k)); break; }
                v = val.empty() ? Value{std::string()} : detect(val);
            }
        }
        have = true; cur[key] = v;
    }
    if (have) rows.push_back(std::move(cur));
    return rows;
}
inline std::string ini_value(const Value& v) {
    if (!std::holds_alternative<std::string>(v)) return value_to_string(v);
    const std::string& s = std::get<std::string>(v);
    bool q = s.empty() ? false : (s.front() == ' ' || s.back() == ' ' || s.front() == '"' || s.front() == '\'' ||
             s.find_first_of(";#\n\r\t\\") != std::string::npos || !std::holds_alternative<std::string>(detect(s)));
    if (!q) return s;
    std::string o = "\""; for (char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += c; } else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t"; else o += c; }
    return o + "\"";
}
inline std::string write_ini(const std::vector<Row>& rows) {
    std::string os; size_t n = 0;
    for (auto& r : rows) { ++n; std::map<std::string, Value> sorted(r.begin(), r.end());
        auto it = sorted.find("section");
        if (it != sorted.end()) os += "[" + value_to_string(it->second) + "]\n";
        else if (n > 1) os += "[row" + std::to_string(n) + "]\n";
        for (auto& kv : sorted) if (kv.first != "section" || it == sorted.end()) {
            std::string k; for (char c : kv.first) k += (c == '=' || c == ':' || c == '\n' || c == '\r') ? '_' : c;
            os += k + "=" + ini_value(kv.second) + "\n"; }
        os += "\n"; }
    return os;
}

// ---- dispatch ------------------------------------------------------------------------------
inline std::string format_of(const std::string& name_or_ext) {
    std::string f = name_or_ext;
    if (!f.empty() && f[0] == '.') f.erase(0, 1);
    for (auto& c : f) c = std::tolower((unsigned char)c);
    if (f == "yml") return "yaml";
    if (f == "ndjson") return "jsonl";
    if (f == "rdf") return "rss";
    return f;
}
inline std::vector<Row> parse_as(const std::string& format, const std::string& text) {
    std::string f = format_of(format);
    if (f == "csv") return parse_csv(text);   if (f == "tsv") return parse_tsv(text);
    if (f == "json") return parse_json(text);
    if (f == "jsonl") return parse_jsonl(text);
    if (f == "xml") return parse_xml(text);   if (f == "yaml") return parse_yaml(text);
    if (f == "ini") return parse_ini(text);   if (f == "rss") return parse_rss(text);
    if (f == "atom") return parse_atom(text);
    if (f == "feed") return parse_feed(text);
    throw ParseError("unknown format '" + format + "'");
}
inline std::string read_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw ParseError("cannot open " + path);
    std::stringstream ss; ss << f.rdbuf(); return ss.str();
}
// Throws ParseError if the file cannot be read, has an unknown extension, or is malformed.
inline std::vector<Row> load_file(const std::string& path) { return parse_as(ext_of(path), read_text(path)); }
// Serialize rows in `format`; throws ParseError for formats that cannot be written.
inline std::string write_as(const std::string& format, const std::vector<Row>& rows, const std::vector<std::string>* order = nullptr) {
    std::string f = format_of(format);
    if (f == "csv") return write_csv(rows, {}, order);
    if (f == "tsv") { CsvOptions o; o.delim = '\t'; return write_csv(rows, o, order); }
    if (f == "json") return write_json(rows);   if (f == "jsonl") return write_jsonl(rows);
    if (f == "xml") return write_xml(rows);     if (f == "yaml") return write_yaml(rows);
    if (f == "ini") return write_ini(rows);     if (f == "rss") return write_rss(rows);
    if (f == "atom") return write_atom(rows);
    throw ParseError("cannot write format '" + format + "'");
}
inline bool write_file_atomic(const std::string& path, const std::string& body) {
    std::string tmp = path + ".tmp";
    { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); if (!o) return false; o << body; o.close(); if (!o) { std::error_code e; fs::remove(tmp, e); return false; } }
    std::error_code ec; fs::rename(tmp, path, ec);
    if (ec) { fs::remove(tmp, ec); return false; }
    return true;
}
inline bool save_file(const std::string& path, const std::vector<Row>& rows) {
    std::string out;
    try { out = write_as(ext_of(path), rows); } catch (const ParseError&) { return false; }
    return write_file_atomic(path, out);
}

} // namespace entityeditor
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
