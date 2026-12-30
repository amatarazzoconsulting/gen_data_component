// value_format.hpp -- Format spec engine: numbers, finance, scientific, SI measurements,
// computer sizes, dates/times, durations and text.
//
//   vf::format("cur:USD:group", vf::Value{1234567.891})   -> "$1,234,567.89"
//
// Spec grammar (tokens after the head are separated by ':'; case-insensitive)
//
//   plain | int[:nogroup] | dec[:P][:ROUND][:group][:LOCALE]
//   sci[:P][:upper] | eng[:P] | sig[:N]
//   hex[:W][:pad0][:0x][:upper] | oct[:W][:0o] | bin[:W][:0b]
//   pct[:P][:ROUND][:group][:LOCALE]
//   cur:CODE[:P][:ROUND][:group][:acct][:code][:suffix][:sign][:LOCALE]
//   bytes[:P][:si|iec|jedec][:UNIT]       size[...] is an alias
//   bits[:P][:si|iec]       bitrate[:P][:si|iec]
//   measure:UNIT[:P][:ascii]              si:UNIT[...] is an alias
//   dur[:days|short|long|clock|iso]
//   date:PATTERN | time:PATTERN | datetime:PATTERN      (UTC; strftime-style PATTERN)
//   localdate:PATTERN | localtime:PATTERN | localdatetime:PATTERN   (system time zone)
//   text:W[:left|right|center][:ellipsis]
//   img:TEMPLATE            (%s is replaced by the value)
//   geo:lat|lon[:dd|dm|dms][:P][:ROUND]    GPS coordinate: 48.85837° N | 48°51.502′ N | 48°51′30.1″ N
//   url[:path]              percent-encode for a URL (RFC 3986); :path keeps '/'
//
//   ROUND  = nearest (half away from zero, default) | even (banker's) | up (toward +inf)
//            | down (toward -inf) | trunc
//   LOCALE = us (1,234.5, default) | eu (1.234,5) | fr (1 234,5) | ch (1'234.5) | in (12,34,567.5)
//
// Decimal rounding is done on the decimal digits of the value (shortest round-trip text for
// doubles, exact for integers and numeric strings), so 1.005 -> "1.01", not "1.00".
//
// A null value formats as "". A value that cannot be formatted by the spec (text given to a
// numeric spec, a fraction given to hex, ...) throws vf::format_error; nothing is guessed.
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
#include <ctime>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif
namespace vf {

using Value = std::variant<std::monostate, bool, long long, double, std::string>;
struct format_error : std::runtime_error { using std::runtime_error::runtime_error; };

enum class Kind { Plain, Int, Dec, Sci, Eng, Sig, Hex, Oct, Bin, Pct, Cur, Bytes, Bits, Measure, Dur, Text, Date, Img, Geo, Url };
enum class Round { Nearest, Even, Up, Down, Trunc };
enum class DateKind { Date, Time, DateTime };
enum class Align { Left, Right, Center };
enum class BytesMode { Si, Iec, Jedec };

struct Locale { std::string dec = "."; std::string grp = ","; bool indian = false; };

struct Spec {
    Kind kind = Kind::Plain;
    int precision = -1;
    Round rounding = Round::Nearest;
    bool group = false, nogroup = false, upper = false, prefix = false, pad0 = false;
    bool acct = false, show_code = false, suffix = false, sign = false, ascii = false;
    Locale loc;
    int width = 0;
    Align align = Align::Left;
    bool ellipsis = false;
    std::string unit;                 // currency code, SI unit, or forced byte unit
    BytesMode bmode = BytesMode::Si;
    bool bmode_set = false;
    std::string style;                // dur style
    std::string pattern;              // date pattern / img template
    DateKind dkind = DateKind::Date;
    bool local = false;
    std::string text;                 // the spec as written (for error messages)
};

// ---- small helpers ------------------------------------------------------------------------
inline std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
inline std::string upper_s(std::string s) { for (auto& c : s) c = (char)std::toupper((unsigned char)c); return s; }
inline std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"); if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
inline bool all_digits(const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos; }
inline size_t utf8_len(const std::string& s) { size_t n = 0; for (unsigned char c : s) if ((c & 0xC0) != 0x80) ++n; return n; }
inline std::string utf8_prefix(const std::string& s, size_t chars) {
    size_t n = 0, i = 0; for (; i < s.size(); ++i) { if (((unsigned char)s[i] & 0xC0) != 0x80) { if (n == chars) break; ++n; } }
    return s.substr(0, i);
}

// ---- decimals -------------------------------------------------------------------------------
struct Decimal { bool neg = false; std::string ip = "0"; std::string fp; };   // value = (neg?-1:1) * ip.fp

inline void normalize(Decimal& d) {
    size_t a = d.ip.find_first_not_of('0'); d.ip = a == std::string::npos ? "0" : d.ip.substr(a);
    if (d.ip == "0" && d.fp.find_first_not_of('0') == std::string::npos) d.neg = false;
}
inline bool is_zero(const Decimal& d) { return d.ip == "0" && d.fp.find_first_not_of('0') == std::string::npos; }

inline Decimal from_ll(long long v) {
    Decimal d; d.neg = v < 0;
    unsigned long long u = v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v;
    d.ip = std::to_string(u); return d;
}
// shortest decimal text that reads back as the same double
inline Decimal from_double(double x) {
    if (!std::isfinite(x)) throw format_error("cannot format a non-finite number");
    Decimal d; d.neg = std::signbit(x); x = std::fabs(x);
    if (x == 0) return d;
    char b[48];
    for (int p = 0; p < 17; ++p) { std::snprintf(b, sizeof b, "%.*e", p, x); if (std::strtod(b, nullptr) == x) break; }
    std::string t = b; size_t e = t.find('e');
    int ex = std::atoi(t.c_str() + e + 1);
    std::string digits; for (size_t i = 0; i < e; ++i) if (t[i] != '.') digits += t[i];
    if (ex >= 0) {
        if ((int)digits.size() < ex + 1) digits += std::string(ex + 1 - digits.size(), '0');
        d.ip = digits.substr(0, ex + 1); d.fp = digits.substr(ex + 1);
    } else { d.ip = "0"; d.fp = std::string(-ex - 1, '0') + digits; }
    normalize(d); return d;
}
// "  -00012.50e2 " -> exact decimal; false if the text is not a plain number
inline bool parse_decimal(const std::string& in, Decimal& d) {
    std::string s = trim(in); if (s.empty()) return false;
    size_t i = 0; d = Decimal(); if (s[i] == '-' || s[i] == '+') { d.neg = s[i] == '-'; ++i; }
    size_t a = i; while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
    std::string ip = s.substr(a, i - a), fp;
    if (i < s.size() && s[i] == '.') { size_t b = ++i; while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i; fp = s.substr(b, i - b); }
    if (ip.empty() && fp.empty()) return false;
    int ex = 0;
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i; size_t b = i; if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        size_t c = i; while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i;
        if (c == i) return false; ex = std::atoi(s.c_str() + b);
        if (std::abs(ex) > 400) return false;
    }
    if (i != s.size()) return false;
    if (ip.empty()) ip = "0";
    if (ex > 0) { if ((int)fp.size() < ex) fp += std::string(ex - fp.size(), '0'); ip += fp.substr(0, ex); fp = fp.substr(ex); }
    else if (ex < 0) { int k = -ex; if ((int)ip.size() < k) ip = std::string(k - ip.size(), '0') + ip; fp = ip.substr(ip.size() - k) + fp; ip = ip.substr(0, ip.size() - k); if (ip.empty()) ip = "0"; }
    d.ip = ip; d.fp = fp; normalize(d); return true;
}
inline Decimal to_decimal(const Value& v, const std::string& spec) {
    if (std::holds_alternative<long long>(v)) return from_ll(std::get<long long>(v));
    if (std::holds_alternative<double>(v)) return from_double(std::get<double>(v));
    if (std::holds_alternative<std::string>(v)) {
        Decimal d; if (parse_decimal(std::get<std::string>(v), d)) return d;
        throw format_error("format '" + spec + "': '" + std::get<std::string>(v) + "' is not a number");
    }
    throw format_error("format '" + spec + "': a " + std::string(std::holds_alternative<bool>(v) ? "boolean" : "null") + " is not a number");
}
inline long double to_ld(const Decimal& d) {
    std::string t = d.ip + (d.fp.empty() ? "" : "." + d.fp);
    long double x = std::strtold(t.c_str(), nullptr); return d.neg ? -x : x;
}
// move the decimal point: k > 0 multiplies by 10^k, k < 0 divides
inline void shift_point(Decimal& d, int k) {
    std::string digits = d.ip + d.fp; long point = (long)d.ip.size() + k;
    if (point <= 0) { d.ip = "0"; d.fp = std::string((size_t)-point, '0') + digits; }
    else if ((size_t)point >= digits.size()) { d.ip = digits + std::string((size_t)point - digits.size(), '0'); d.fp.clear(); }
    else { d.ip = digits.substr(0, (size_t)point); d.fp = digits.substr((size_t)point); }
    normalize(d);
}
inline void shift10(Decimal& d, int k) { shift_point(d, k); }
// decimal exponent of the leading digit: 1234.5 -> 3, 0.0123 -> -2
inline int leading_exp(const Decimal& d) {
    std::string all = d.ip + d.fp; size_t first = all.find_first_not_of('0');
    return first == std::string::npos ? 0 : (int)d.ip.size() - 1 - (int)first;
}
inline int floor_div(int a, int b) { int q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }
inline std::string increment_digits(std::string s) {
    for (size_t i = s.size(); i-- > 0;) { if (s[i] == '9') s[i] = '0'; else { ++s[i]; return s; } }
    return "1" + s;
}
// round to exactly `places` fraction digits
inline void round_to(Decimal& d, int places, Round mode) {
    if (places < 0) places = 0;
    if ((int)d.fp.size() <= places) { d.fp += std::string(places - d.fp.size(), '0'); return; }
    std::string kept = d.fp.substr(0, places), disc = d.fp.substr(places);
    bool nonzero = disc.find_first_not_of('0') != std::string::npos;
    bool half_up = disc[0] >= '5';
    bool exact_half = disc[0] == '5' && disc.find_first_not_of('0', 1) == std::string::npos;
    char last = places > 0 ? kept.back() : d.ip.back();
    bool inc = false;
    switch (mode) {
        case Round::Nearest: inc = half_up; break;
        case Round::Even:    inc = half_up && !(exact_half && ((last - '0') % 2 == 0)); break;
        case Round::Trunc:   inc = false; break;
        case Round::Up:      inc = nonzero && !d.neg; break;
        case Round::Down:    inc = nonzero && d.neg; break;
    }
    std::string digits = d.ip + kept;
    if (inc) digits = increment_digits(digits);
    d.ip = digits.substr(0, digits.size() - places); d.fp = digits.substr(digits.size() - places);
    if (d.ip.empty()) d.ip = "0"; normalize(d);
}
inline std::string group_digits(const std::string& ip, const Locale& l, bool group) {
    if (!group || ip.size() <= 3) return ip;
    std::string out; size_t n = ip.size(), first = 3; size_t i = n;
    std::vector<std::string> parts;
    parts.push_back(ip.substr(n - 3)); i = n - 3;
    size_t step = l.indian ? 2 : 3; (void)first;
    while (i > 0) { size_t take = std::min(step, i); parts.push_back(ip.substr(i - take, take)); i -= take; }
    for (size_t k = parts.size(); k-- > 0;) { out += parts[k]; if (k) out += l.grp; }
    return out;
}
inline std::string render_decimal(const Decimal& d, bool group, const Locale& l) {
    std::string s = group_digits(d.ip, l, group);
    if (!d.fp.empty()) s += l.dec + d.fp;
    return s;
}

// ---- number parsing of the spec -------------------------------------------------------------
struct CurrencyInfo { const char* code; const char* symbol; int digits; };
inline const CurrencyInfo* currency(const std::string& code) {
    static const CurrencyInfo t[] = {
        {"USD", "$", 2}, {"EUR", "\xE2\x82\xAC", 2}, {"GBP", "\xC2\xA3", 2}, {"JPY", "\xC2\xA5", 0}, {"CNY", "\xC2\xA5", 2},
        {"CAD", "C$", 2}, {"AUD", "A$", 2}, {"NZD", "NZ$", 2}, {"HKD", "HK$", 2}, {"SGD", "S$", 2}, {"MXN", "MX$", 2},
        {"BRL", "R$", 2}, {"INR", "\xE2\x82\xB9", 2}, {"KRW", "\xE2\x82\xA9", 0}, {"CHF", "CHF ", 2}, {"SEK", "kr ", 2},
        {"NOK", "kr ", 2}, {"DKK", "kr ", 2}, {"PLN", "z\xC5\x82 ", 2}, {"CZK", "K\xC4\x8D ", 2}, {"HUF", "Ft ", 2},
        {"RUB", "\xE2\x82\xBD", 2}, {"TRY", "\xE2\x82\xBA", 2}, {"ILS", "\xE2\x82\xAA", 2}, {"ZAR", "R ", 2},
        {"AED", "AED ", 2}, {"SAR", "SAR ", 2}, {"THB", "\xE0\xB8\xBF", 2}, {"VND", "\xE2\x82\xAB", 0}, {"PHP", "\xE2\x82\xB1", 2},
        {"UAH", "\xE2\x82\xB4", 2}, {"CLP", "CLP ", 0}, {"ISK", "kr ", 0}, {"KWD", "KWD ", 3}, {"BHD", "BHD ", 3},
        {"OMR", "OMR ", 3}, {"JOD", "JOD ", 3}, {"TND", "TND ", 3}, {"IDR", "Rp ", 2}, {"MYR", "RM ", 2}, {"EGP", "EGP ", 2},
        {"ARS", "AR$ ", 2}, {"COP", "COL$ ", 2}, {"PEN", "S/ ", 2}, {"NGN", "\xE2\x82\xA6", 2}, {"BTC", "\xE2\x82\xBF", 8},
    };
    for (auto& c : t) if (code == c.code) return &c;
    return nullptr;
}
inline int currency_digits(const std::string& code) {
    if (auto* c = currency(code)) return c->digits;
    return 2;
}
inline const char* kRoundNames[] = {"nearest", "even", "up", "down", "trunc"};
inline bool locale_token(const std::string& t, Locale& l) {
    if (t == "us" || t == "en") { l = Locale{}; return true; }
    if (t == "eu" || t == "de") { l.dec = ","; l.grp = "."; l.indian = false; return true; }
    if (t == "fr") { l.dec = ","; l.grp = "\xC2\xA0"; l.indian = false; return true; }
    if (t == "ch") { l.dec = "."; l.grp = "\xE2\x80\x99"; l.indian = false; return true; }
    if (t == "in") { l.dec = "."; l.grp = ","; l.indian = true; return true; }
    return false;
}
inline bool round_token(const std::string& t, Round& r) {
    if (t == "nearest" || t == "half-up") r = Round::Nearest; else if (t == "even" || t == "bankers") r = Round::Even;
    else if (t == "up" || t == "ceil") r = Round::Up; else if (t == "down" || t == "floor") r = Round::Down;
    else if (t == "trunc") r = Round::Trunc; else return false;
    return true;
}
// forced byte unit: returns divisor exponent (0=B, 1=K, ...) and whether the name is binary (…iB)
inline bool byte_unit(const std::string& u, int& exp, bool& iec_name) {
    static const char* letters = "bkmgtpe";
    std::string t = lower(u);
    if (t.empty()) return false;
    size_t pos = std::string(letters).find(t[0]);
    if (pos == std::string::npos) return false;
    std::string rest = t.substr(1);
    if (pos == 0) { if (!rest.empty()) return false; exp = 0; iec_name = false; return true; }
    if (rest.empty() || rest == "b") { iec_name = false; }
    else if (rest == "ib") { iec_name = true; }
    else return false;
    exp = (int)pos; return true;
}

inline Spec parse(const std::string& spec_in) {
    Spec f; f.text = spec_in;
    std::string s = trim(spec_in);
    auto bad = [&](const std::string& m) { return format_error("format '" + spec_in + "': " + m); };
    if (s.empty()) return f;
    size_t colon = s.find(':');
    std::string head = lower(s.substr(0, colon)), rest = colon == std::string::npos ? "" : s.substr(colon + 1);

    // heads whose remainder is a literal pattern, not tokens
    static const char* date_heads[] = {"date", "time", "datetime", "localdate", "localtime", "localdatetime"};
    for (const char* h : date_heads) if (head == h) {
        f.kind = Kind::Date; f.local = head.rfind("local", 0) == 0;
        std::string base = f.local ? head.substr(5) : head;
        f.dkind = base == "date" ? DateKind::Date : base == "time" ? DateKind::Time : DateKind::DateTime;
        f.pattern = rest; return f;
    }
    if (head == "img" || head == "picture") { f.kind = Kind::Img; f.pattern = rest; return f; }

    if (head == "plain") f.kind = Kind::Plain;
    else if (head == "int" || head == "integer") f.kind = Kind::Int;
    else if (head == "dec" || head == "decimal" || head == "number") f.kind = Kind::Dec;
    else if (head == "sci" || head == "scientific") f.kind = Kind::Sci;
    else if (head == "eng" || head == "engineering") f.kind = Kind::Eng;
    else if (head == "sig") f.kind = Kind::Sig;
    else if (head == "hex") f.kind = Kind::Hex;
    else if (head == "oct") f.kind = Kind::Oct;
    else if (head == "bin" || head == "binary") f.kind = Kind::Bin;
    else if (head == "pct" || head == "percent") f.kind = Kind::Pct;
    else if (head == "cur" || head == "currency") f.kind = Kind::Cur;
    else if (head == "bytes" || head == "size") f.kind = Kind::Bytes;
    else if (head == "bits" || head == "bitrate") { f.kind = Kind::Bits; f.style = head; }
    else if (head == "measure" || head == "si") f.kind = Kind::Measure;
    else if (head == "dur" || head == "duration") f.kind = Kind::Dur;
    else if (head == "text") f.kind = Kind::Text;
    else if (head == "geo") f.kind = Kind::Geo;
    else if (head == "url" || head == "urlencode") f.kind = Kind::Url;
    else throw bad("unknown format '" + head + "'");

    std::stringstream ss(rest); std::string tok;
    bool unit_seen = false;
    while (std::getline(ss, tok, ':')) {
        if (tok.empty()) continue;
        std::string lt = lower(tok); Round r;
        const Kind k = f.kind;
        const bool numeric_kind = k == Kind::Int || k == Kind::Dec || k == Kind::Pct || k == Kind::Cur || k == Kind::Plain;
        if (lt == "group" && (numeric_kind || k == Kind::Measure || k == Kind::Bytes || k == Kind::Bits)) f.group = true;
        else if (lt == "nogroup" && numeric_kind) f.nogroup = true;
        else if (round_token(lt, r) && (numeric_kind || k == Kind::Bytes || k == Kind::Bits || k == Kind::Measure || k == Kind::Sci || k == Kind::Geo)) f.rounding = r;
        else if (locale_token(lt, f.loc) && (numeric_kind || k == Kind::Bytes || k == Kind::Measure)) {}
        else if (all_digits(lt)) {
            int n = std::atoi(lt.c_str());
            if (n > 60) throw bad("number " + lt + " is too large");
            if (k == Kind::Text) f.width = n;
            else if (k == Kind::Hex || k == Kind::Oct || k == Kind::Bin) f.width = n;
            else if (k == Kind::Plain || k == Kind::Dur || k == Kind::Url) throw bad("'" + lt + "' is not allowed here");
            else f.precision = n;
        }
        else if (lt == "upper" && (k == Kind::Hex || k == Kind::Sci)) f.upper = true;
        else if (lt == "pad0" && (k == Kind::Hex || k == Kind::Oct || k == Kind::Bin)) f.pad0 = true;
        else if ((lt == "0x" && k == Kind::Hex) || (lt == "0o" && k == Kind::Oct) || (lt == "0b" && k == Kind::Bin)) f.prefix = true;
        else if (k == Kind::Cur && lt == "acct") f.acct = true;
        else if (k == Kind::Cur && lt == "code") f.show_code = true;
        else if (k == Kind::Cur && lt == "suffix") f.suffix = true;
        else if (k == Kind::Cur && lt == "sign") f.sign = true;
        else if (k == Kind::Cur && !unit_seen && lt.size() == 3 && std::all_of(lt.begin(), lt.end(), [](unsigned char c) { return std::isalpha(c); })) { f.unit = upper_s(lt); unit_seen = true; }
        else if ((k == Kind::Bytes || k == Kind::Bits) && (lt == "si" || lt == "iec" || lt == "jedec")) { f.bmode = lt == "si" ? BytesMode::Si : lt == "iec" ? BytesMode::Iec : BytesMode::Jedec; f.bmode_set = true; }
        else if (k == Kind::Bytes && !unit_seen) { int e; bool ib; if (!byte_unit(tok, e, ib)) throw bad("unknown option '" + tok + "'"); f.unit = tok; unit_seen = true; }
        else if (k == Kind::Measure && lt == "ascii") f.ascii = true;
        else if (k == Kind::Measure && !unit_seen) { f.unit = tok; unit_seen = true; }
        else if (k == Kind::Dur && (lt == "days" || lt == "short" || lt == "long" || lt == "clock" || lt == "iso")) f.style = lt;
        else if (k == Kind::Text && (lt == "left" || lt == "right" || lt == "center")) f.align = lt == "left" ? Align::Left : lt == "right" ? Align::Right : Align::Center;
        else if (k == Kind::Text && lt == "ellipsis") f.ellipsis = true;
        else if (k == Kind::Geo && (lt == "lat" || lt == "lon")) f.unit = lt;
        else if (k == Kind::Geo && (lt == "dd" || lt == "dm" || lt == "dms")) f.style = lt;
        else if (k == Kind::Url && lt == "path") f.style = "path";
        else throw bad("unknown option '" + tok + "'");
    }
    if (f.kind == Kind::Cur && f.unit.empty()) f.unit = "USD";
    if (f.kind == Kind::Measure && f.unit.empty()) throw bad("measure needs a unit, e.g. measure:Hz");
    if (f.kind == Kind::Sig && f.precision < 0) f.precision = 3;
    if (f.kind == Kind::Geo && f.unit.empty()) throw bad("geo needs an axis, e.g. geo:lat or geo:lon");
    return f;
}

// ---- dates ---------------------------------------------------------------------------------------
inline long long days_from_civil(long long y, unsigned m, unsigned d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; unsigned yoe = unsigned(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}
struct Civil { long long y; int mo, d, h, mi, s, wday, yday; };
inline Civil civil_from_epoch(long long t) {
    long long days = t / 86400, secs = t % 86400; if (secs < 0) { secs += 86400; --days; }
    long long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097; unsigned doe = unsigned(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; long long y = yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9; y += m <= 2;
    Civil c; c.y = y; c.mo = (int)m; c.d = (int)d; c.h = (int)(secs / 3600); c.mi = (int)(secs % 3600 / 60); c.s = (int)(secs % 60);
    c.wday = (int)(((days % 7) + 11) % 7);                                 // 1970-01-01 was a Thursday (4)
    c.yday = (int)(days - days_from_civil(y, 1, 1));
    return c;
}
inline bool parse_instant_text(const std::string& in, long long& epoch) {
    std::string s = trim(in); int Y, M, D, h = 0, mi = 0, sec = 0, n = 0;
    if (std::sscanf(s.c_str(), "%4d-%2d-%2d%n", &Y, &M, &D, &n) == 3 && n == 10) {
        size_t p = n; long long off = 0;
        if (p < s.size() && (s[p] == 'T' || s[p] == ' ')) {
            if (std::sscanf(s.c_str() + p + 1, "%2d:%2d%n", &h, &mi, &n) != 2) return false; p += 1 + n;
            if (p < s.size() && s[p] == ':') { if (std::sscanf(s.c_str() + p + 1, "%2d%n", &sec, &n) != 1) return false; p += 1 + n; }
            if (p < s.size() && s[p] == '.') { ++p; while (p < s.size() && std::isdigit((unsigned char)s[p])) ++p; }
            if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
                int zh = 0, zm = 0; if (std::sscanf(s.c_str() + p + 1, "%2d:%2d", &zh, &zm) < 1 && std::sscanf(s.c_str() + p + 1, "%2d%2d", &zh, &zm) < 1) return false;
                off = (zh * 3600 + zm * 60) * (s[p] == '-' ? -1 : 1);
            } else if (p < s.size() && s[p] != 'Z' && s[p] != 'z') return false;
        } else if (p != s.size()) return false;
        if (M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || sec > 60) return false;
        epoch = days_from_civil(Y, M, D) * 86400 + h * 3600 + mi * 60 + sec - off; return true;
    }
    std::istringstream is(s); std::string tok; std::vector<std::string> t; while (is >> tok) t.push_back(tok);   // RFC 822
    if (!t.empty() && t[0].back() == ',') t.erase(t.begin());
    if (t.size() < 4) return false;
    static const char* mon[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    std::string mn = lower(t[1].substr(0, 3)); M = 0; for (int i = 0; i < 12; ++i) if (mn == mon[i]) M = i + 1;
    D = std::atoi(t[0].c_str()); Y = std::atoi(t[2].c_str());
    if (!M || !D || !all_digits(t[2])) return false;
    if (t[2].size() <= 2) Y += Y < 50 ? 2000 : 1900;
    if (std::sscanf(t[3].c_str(), "%d:%d:%d", &h, &mi, &sec) < 2) return false;
    long long off = 0;
    if (t.size() > 4) { std::string z = upper_s(t[4]);
        if (z[0] == '+' || z[0] == '-') { int v = std::atoi(z.c_str() + 1); off = ((v / 100) * 3600 + (v % 100) * 60) * (z[0] == '-' ? -1 : 1); }
        else if (z == "EST") off = -5 * 3600; else if (z == "EDT") off = -4 * 3600; else if (z == "CST") off = -6 * 3600; else if (z == "CDT") off = -5 * 3600;
        else if (z == "MST") off = -7 * 3600; else if (z == "MDT") off = -6 * 3600; else if (z == "PST") off = -8 * 3600; else if (z == "PDT") off = -7 * 3600; }
    epoch = days_from_civil(Y, M, D) * 86400 + h * 3600 + mi * 60 + sec - off; return true;
}
inline long long instant_of(const Value& v, const std::string& spec) {
    long long t = 0;
    if (std::holds_alternative<long long>(v)) return std::get<long long>(v);
    if (std::holds_alternative<double>(v)) { double d = std::get<double>(v); if (!std::isfinite(d)) throw format_error("format '" + spec + "': not a date"); return (long long)std::floor(d); }
    if (std::holds_alternative<std::string>(v)) {
        const std::string& s = std::get<std::string>(v);
        if (parse_instant_text(s, t)) return t;
        Decimal d; if (parse_decimal(s, d) && d.fp.empty() && d.ip.size() < 18) return d.neg ? -std::stoll(d.ip) : std::stoll(d.ip);
        throw format_error("format '" + spec + "': '" + s + "' is not a date or time");
    }
    throw format_error("format '" + spec + "': a boolean is not a date");
}
inline void local_offset(long long t, long long& off, std::string& zone) {
    std::time_t tt = (std::time_t)t; std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    long long as_utc = days_from_civil(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday) * 86400 + tmv.tm_hour * 3600 + tmv.tm_min * 60 + tmv.tm_sec;
    off = as_utc - t;
    char b[64]; std::strftime(b, sizeof b, "%Z", &tmv); zone = b;
}
inline std::string strftime_utc(const std::string& pat, long long t, long long off, const std::string& zone) {
    static const char* mons[] = {"January","February","March","April","May","June","July","August","September","October","November","December"};
    static const char* days[] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    Civil c = civil_from_epoch(t + off); std::string o; char b[48];
    auto num = [&](const char* f, long long v) { std::snprintf(b, sizeof b, f, v); o += b; };
    for (size_t i = 0; i < pat.size(); ++i) {
        if (pat[i] != '%' || i + 1 >= pat.size()) { o += pat[i]; continue; }
        char k = pat[++i];
        switch (k) {
            case 'Y': num("%lld", c.y); break; case 'y': num("%02lld", ((c.y % 100) + 100) % 100); break;
            case 'C': num("%02lld", c.y / 100); break; case 'm': num("%02lld", c.mo); break;
            case 'd': num("%02lld", c.d); break; case 'e': num("%2lld", c.d); break;
            case 'H': num("%02lld", c.h); break; case 'I': num("%02lld", c.h % 12 == 0 ? 12 : c.h % 12); break;
            case 'M': num("%02lld", c.mi); break; case 'S': num("%02lld", c.s); break;
            case 'p': o += c.h < 12 ? "AM" : "PM"; break;
            case 'b': case 'h': o += std::string(mons[c.mo - 1]).substr(0, 3); break; case 'B': o += mons[c.mo - 1]; break;
            case 'a': o += std::string(days[c.wday]).substr(0, 3); break; case 'A': o += days[c.wday]; break;
            case 'j': num("%03lld", c.yday + 1); break; case 'u': num("%lld", c.wday == 0 ? 7 : c.wday); break; case 'w': num("%lld", c.wday); break;
            case 'F': o += strftime_utc("%Y-%m-%d", t, off, zone); break; case 'T': o += strftime_utc("%H:%M:%S", t, off, zone); break;
            case 'R': o += strftime_utc("%H:%M", t, off, zone); break; case 'D': o += strftime_utc("%m/%d/%y", t, off, zone); break;
            case 'z': { long long a = off < 0 ? -off : off; std::snprintf(b, sizeof b, "%c%02lld%02lld", off < 0 ? '-' : '+', a / 3600, a % 3600 / 60); o += b; break; }
            case 'Z': o += zone; break; case 's': num("%lld", t); break;
            case 'n': o += '\n'; break; case 't': o += '\t'; break; case '%': o += '%'; break;
            default: o += '%'; o += k;
        }
    }
    return o;
}

// ---- formatting -----------------------------------------------------------------------------------
inline std::string plain_text(const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "";
    if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "true" : "false";
    if (std::holds_alternative<long long>(v)) return std::to_string(std::get<long long>(v));
    if (std::holds_alternative<double>(v)) {
        double d = std::get<double>(v); if (!std::isfinite(d)) return std::isnan(d) ? "nan" : d < 0 ? "-inf" : "inf";
        char b[48]; for (int p = 15; p <= 17; ++p) { std::snprintf(b, sizeof b, "%.*g", p, d); if (std::strtod(b, nullptr) == d) break; } return b;
    }
    return std::get<std::string>(v);
}
inline std::string with_sign(const Decimal& d, const std::string& body, bool plus) {
    return (d.neg ? "-" : plus ? "+" : "") + body;
}
inline std::string fixed_text(Decimal d, int places, Round mode, bool group, const Locale& l, bool plus = false) {
    round_to(d, places, mode); return with_sign(d, render_decimal(d, group, l), plus);
}
// mantissa/exponent of an exact decimal: scientific (1 <= m < 10) or engineering (1 <= m < 1000)
inline void sci_parts(Decimal d, int places, bool eng, std::string& mant, int& exp10, const Locale& l, Round mode) {
    if (is_zero(d)) { Decimal z; round_to(z, places, mode); mant = render_decimal(z, false, l); exp10 = 0; return; }
    int e = leading_exp(d), step = eng ? 3 : 1, ee = eng ? floor_div(e, 3) * 3 : e;
    shift_point(d, -ee); round_to(d, places, mode);
    if (d.ip.size() > (eng ? 3u : 1u)) { shift_point(d, -step); ee += step; round_to(d, places, mode); }
    mant = with_sign(d, render_decimal(d, false, l), false); exp10 = ee;
}
inline std::string exp_text(int e, bool upper) {
    char b[16]; std::snprintf(b, sizeof b, "%c%c%02d", upper ? 'E' : 'e', e < 0 ? '-' : '+', std::abs(e)); return b;
}
inline std::string format_duration(const Spec& f, const Value& v) {
    Decimal d = to_decimal(v, f.text); round_to(d, 0, Round::Nearest);
    long long sec = std::stoll(d.ip); bool neg = d.neg && sec != 0;
    long long dd = sec / 86400, th = sec / 3600, hh = sec % 86400 / 3600, m = sec % 3600 / 60, s = sec % 60;
    char b[96]; std::string o;
    if (f.style == "clock") { std::snprintf(b, sizeof b, "%02lld:%02lld:%02lld", th, m, s); o = b; }
    else if (f.style == "iso") { std::snprintf(b, sizeof b, "PT%lldH%lldM%lldS", th, m, s); o = b; }
    else if (f.style == "long") {
        auto part = [&](long long n, const char* name) { if (n) o += std::string(o.empty() ? "" : " ") + std::to_string(n) + " " + name + (n == 1 ? "" : "s"); };
        part(dd, "day"); part(hh, "hour"); part(m, "minute"); part(s, "second"); if (o.empty()) o = "0 seconds";
    } else if (f.style == "short") {
        auto part = [&](long long n, const char* u) { if (n) o += std::string(o.empty() ? "" : " ") + std::to_string(n) + u; };
        part(dd, "d"); part(hh, "h"); part(m, "m"); part(s, "s"); if (o.empty()) o = "0s";
    } else if (f.style == "days") {
        bool lead = true; auto part = [&](long long n, const char* u, bool force) { if (n || !lead || force) { lead = false; o += std::string(o.empty() ? "" : " ") + std::to_string(n) + u; } };
        part(dd, "d", false); part(hh, "h", false); part(m, "m", false); part(s, "s", true);
    } else { std::snprintf(b, sizeof b, "%lldh %lldm %llds", th, m, s); o = b; }
    return (neg ? "-" : "") + o;
}
inline std::string format_currency(const Spec& f, const Value& v) {
    Decimal d = to_decimal(v, f.text);
    round_to(d, f.precision < 0 ? currency_digits(f.unit) : f.precision, f.rounding);
    std::string num = render_decimal(d, f.group, f.loc), body;
    const CurrencyInfo* ci = currency(f.unit);
    if (f.show_code) body = f.suffix ? num + " " + f.unit : f.unit + " " + num;
    else {
        std::string sym = ci ? ci->symbol : f.unit + " ";
        if (f.suffix) { while (!sym.empty() && sym.back() == ' ') sym.pop_back(); body = num + " " + sym; }
        else body = sym + num;
    }
    if (is_zero(d)) return body;
    if (d.neg) return f.acct ? "(" + body + ")" : "-" + body;
    return f.sign ? "+" + body : body;
}
inline std::string format_measure(const Spec& f, const Value& v) {
    static const char* pre[] = {"y","z","a","f","p","n","\xC2\xB5","m","","k","M","G","T","P","E","Z","Y"};     // 10^-24 .. 10^24
    Decimal d = to_decimal(v, f.text); bool trim0 = f.precision < 0; int places = trim0 ? 2 : f.precision, idx = 8;
    if (!is_zero(d)) idx = std::max(0, std::min(16, 8 + floor_div(leading_exp(d), 3)));
    auto scaled = [&](int i) { Decimal r = d; shift_point(r, -3 * (i - 8)); round_to(r, places, f.rounding); return r; };
    Decimal r = scaled(idx);
    if (idx < 16 && r.ip.size() > 3) { ++idx; r = scaled(idx); }
    if (trim0) { while (!r.fp.empty() && r.fp.back() == '0') r.fp.pop_back(); normalize(r); }
    std::string p = pre[idx]; if (f.ascii && idx == 6) p = "u";
    return with_sign(r, render_decimal(r, f.group, f.loc), false) + " " + p + f.unit;
}
inline std::string format_size(const Spec& f, const Value& v) {
    static const char* si[] = {"B","kB","MB","GB","TB","PB","EB"}, *iec[] = {"B","KiB","MiB","GiB","TiB","PiB","EiB"}, *jd[] = {"B","KB","MB","GB","TB","PB","EB"};
    static const char* bsi[] = {"bit","kbit","Mbit","Gbit","Tbit","Pbit","Ebit"}, *biec[] = {"bit","Kibit","Mibit","Gibit","Tibit","Pibit","Eibit"};
    const bool bits = f.kind == Kind::Bits;
    Decimal d = to_decimal(v, f.text); BytesMode mode = f.bmode; int idx = 0; bool forced = !f.unit.empty();
    if (forced) { bool ib; byte_unit(f.unit, idx, ib); if (ib && !f.bmode_set) mode = BytesMode::Iec; }
    auto label = [&](int i) -> std::string {
        if (bits) return std::string(mode == BytesMode::Iec ? biec[i] : bsi[i]) + (f.style == "bitrate" ? "/s" : "");
        return mode == BytesMode::Si ? si[i] : mode == BytesMode::Iec ? iec[i] : jd[i];
    };
    // scale by 1000^i exactly (decimal point shift) or by 1024^i (long double)
    auto scale = [&](int i) {
        Decimal r = d;
        if (i == 0) return r;
        if (mode == BytesMode::Si) { shift_point(r, -3 * i); return r; }
        long double x = to_ld(d) / std::pow(1024.0L, (long double)i); char b[96]; std::snprintf(b, sizeof b, "%.20Lf", std::fabs(x));
        parse_decimal(b, r); r.neg = d.neg; return r;
    };
    auto limit = [&] { return mode == BytesMode::Si ? 1000.0L : 1024.0L; };
    if (!forced) { long double ax = std::fabs(to_ld(d)); while (idx < 6 && ax >= limit()) { ax /= limit(); ++idx; } }
    auto places_for = [&](int i) { return i == 0 && !forced ? 0 : f.precision < 0 ? (i == 0 ? 0 : 1) : f.precision; };
    Decimal r = scale(idx); round_to(r, places_for(idx), f.rounding);
    if (!forced && idx < 6 && to_ld(r) >= limit()) { ++idx; r = scale(idx); round_to(r, places_for(idx), f.rounding); }
    return with_sign(r, render_decimal(r, f.group, f.loc), false) + " " + label(idx);
}

// decimal * small integer, exactly
inline Decimal mul_small(const Decimal& d, unsigned k) {
    std::string digits = d.ip + d.fp; unsigned carry = 0;
    for (size_t i = digits.size(); i-- > 0;) { unsigned x = (unsigned)(digits[i] - '0') * k + carry; digits[i] = (char)('0' + x % 10); carry = x / 10; }
    std::string head; while (carry) { head.insert(head.begin(), (char)('0' + carry % 10)); carry /= 10; }
    digits = head + digits;
    Decimal r; r.neg = d.neg; size_t fl = d.fp.size();
    if (digits.size() <= fl) digits = std::string(fl - digits.size() + 1, '0') + digits;
    r.ip = digits.substr(0, digits.size() - fl); r.fp = digits.substr(digits.size() - fl); normalize(r); return r;
}
// GPS coordinate: hemisphere letter instead of a sign; decimal degrees, degrees + minutes, or degrees + minutes + seconds.
inline std::string format_geo(const Spec& f, const Value& v) {
    Decimal d = to_decimal(v, f.text); bool neg = d.neg && !is_zero(d); d.neg = false;
    const bool lat = f.unit == "lat";
    if (to_ld(d) > (lat ? 90.0L : 180.0L)) throw format_error("format '" + f.text + "': " + (lat ? "latitude must be between -90 and 90" : "longitude must be between -180 and 180"));
    const std::string hemi = lat ? (neg ? "S" : "N") : (neg ? "W" : "E"), style = f.style.empty() ? "dd" : f.style;
    const char* deg = "\xC2\xB0", *min = "\xE2\x80\xB2", *sec = "\xE2\x80\xB3";
    int p = f.precision >= 0 ? f.precision : style == "dd" ? 5 : style == "dm" ? 3 : 1;
    if (style == "dd") { round_to(d, p, f.rounding); return render_decimal(d, false, f.loc) + deg + " " + hemi; }
    long long dg = std::stoll(d.ip); Decimal frac; frac.fp = d.fp;
    Decimal m = mul_small(frac, 60);
    if (style == "dm") {
        round_to(m, p, f.rounding);
        if (std::stoll(m.ip) >= 60) { m = Decimal(); round_to(m, p, f.rounding); ++dg; }
        return std::to_string(dg) + deg + render_decimal(m, false, f.loc) + min + " " + hemi;
    }
    long long mi = std::stoll(m.ip); Decimal mf; mf.fp = m.fp;
    Decimal sc = mul_small(mf, 60); round_to(sc, p, f.rounding);
    if (std::stoll(sc.ip) >= 60) { sc = Decimal(); round_to(sc, p, f.rounding); ++mi; }
    if (mi >= 60) { mi -= 60; ++dg; }
    return std::to_string(dg) + deg + std::to_string(mi) + min + render_decimal(sc, false, f.loc) + sec + " " + hemi;
}
inline std::string url_encode(const std::string& s, bool keep_slash) {
    static const char* hex = "0123456789ABCDEF"; std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || (keep_slash && c == '/')) out += (char)c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

inline std::string apply(const Spec& f, const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "";
    const std::string& st = f.text;
    switch (f.kind) {
    case Kind::Plain:
        if (f.group && !std::holds_alternative<bool>(v)) { Decimal d = to_decimal(v, st); return with_sign(d, render_decimal(d, true, f.loc), false); }
        return plain_text(v);
    case Kind::Text: {
        std::string out = plain_text(v); size_t n = utf8_len(out);
        if (f.width > 0) {
            if ((int)n > f.width) { out = f.ellipsis && f.width >= 4 ? utf8_prefix(out, f.width - 3) + "..." : utf8_prefix(out, f.width); n = utf8_len(out); }
            int pad = f.width - (int)n;
            if (pad > 0) out = f.align == Align::Right ? std::string(pad, ' ') + out : f.align == Align::Center ? std::string(pad / 2, ' ') + out + std::string(pad - pad / 2, ' ') : out + std::string(pad, ' ');
        }
        return out;
    }
    case Kind::Img: {
        std::string tpl = f.pattern.empty() ? "<img src='%s'/>" : f.pattern, s = plain_text(v), r; size_t pos = 0;
        for (;;) { auto p = tpl.find("%s", pos); if (p == std::string::npos) { r += tpl.substr(pos); break; } r += tpl.substr(pos, p - pos) + s; pos = p + 2; }
        return r;
    }
    case Kind::Date: {
        long long t = instant_of(v, st), off = 0; std::string zone = "UTC";
        if (f.local) local_offset(t, off, zone);
        std::string pat = f.pattern.empty() ? (f.dkind == DateKind::Date ? "%Y-%m-%d" : f.dkind == DateKind::Time ? "%H:%M:%S" : "%Y-%m-%d %H:%M:%S") : f.pattern;
        return strftime_utc(pat, t, off, zone);
    }
    case Kind::Dur: return format_duration(f, v);
    case Kind::Hex: case Kind::Oct: case Kind::Bin: {
        Decimal d = to_decimal(v, st);
        if (d.fp.find_first_not_of('0') != std::string::npos) throw format_error("format '" + st + "': a whole number is required, got a fraction");
        if (d.ip.size() > 19) throw format_error("format '" + st + "': number is too large");
        unsigned long long u = std::stoull(d.ip); if (d.neg && u) u = 0ULL - u;
        int base = f.kind == Kind::Hex ? 16 : f.kind == Kind::Oct ? 8 : 2; const char* dig = f.upper ? "0123456789ABCDEF" : "0123456789abcdef";
        std::string s; if (u == 0) s = "0"; while (u) { s.push_back(dig[u % base]); u /= base; }
        std::reverse(s.begin(), s.end());
        if (f.width > (int)s.size()) s = std::string(f.width - s.size(), f.pad0 ? '0' : ' ') + s;
        if (f.prefix) s = (f.kind == Kind::Hex ? "0x" : f.kind == Kind::Oct ? "0o" : "0b") + s;
        return s;
    }
    case Kind::Int: return fixed_text(to_decimal(v, st), 0, f.rounding, !f.nogroup, f.loc);
    case Kind::Dec: return fixed_text(to_decimal(v, st), f.precision < 0 ? 2 : f.precision, f.rounding, f.group, f.loc);
    case Kind::Pct: { Decimal d = to_decimal(v, st); shift_point(d, 2); return fixed_text(d, f.precision < 0 ? 1 : f.precision, f.rounding, f.group, f.loc) + "%"; }
    case Kind::Cur: return format_currency(f, v);
    case Kind::Sci: { std::string m; int e; sci_parts(to_decimal(v, st), f.precision < 0 ? 6 : f.precision, false, m, e, f.loc, f.rounding); return m + exp_text(e, f.upper); }
    case Kind::Eng: { std::string m; int e; sci_parts(to_decimal(v, st), f.precision < 0 ? 3 : f.precision, true, m, e, f.loc, f.rounding); return m + exp_text(e, false); }
    case Kind::Sig: { double x = (double)to_ld(to_decimal(v, st)); char b[64]; std::snprintf(b, sizeof b, "%.*g", f.precision < 1 ? 1 : f.precision, x); return b; }
    case Kind::Measure: return format_measure(f, v);
    case Kind::Bytes: case Kind::Bits: return format_size(f, v);
    case Kind::Geo: return format_geo(f, v);
    case Kind::Url: return url_encode(plain_text(v), f.style == "path");
    }
    return plain_text(v);
}

inline std::string format(const std::string& spec, const Value& v) { return vf::apply(parse(spec), v); }

} // namespace vf
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
