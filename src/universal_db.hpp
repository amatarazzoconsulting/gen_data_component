// universal_db.hpp -- Unified database access: memory, sqlite, mysql,
// postgresql, oracle, csv, json, xml, yaml, ini.
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <map>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#if defined(__has_include)
#  if __has_include("entity_editor.hpp")
#    include "entity_editor.hpp"
#  else
#    include "entity.editor.hpp"
#  endif
#else
#  include "entity_editor.hpp"
#endif

// Optional client libraries are detected by header. Define UDB_NO_SQLITE, UDB_NO_POSTGRES,
// UDB_NO_MYSQL or UDB_NO_ODBC to compile a driver out (generated CMake does this for drivers a
// component does not use, so a component links only the libraries it needs).
#if defined(__has_include)
#  if !defined(UDB_NO_SQLITE) && __has_include(<sqlite3.h>)
#    include <sqlite3.h>
#    define UDB_HAS_SQLITE 1
#  endif
#  if !defined(UDB_NO_POSTGRES)
#    if __has_include(<libpq-fe.h>)
#      include <libpq-fe.h>
#      define UDB_HAS_POSTGRES 1
#    elif __has_include(<postgresql/libpq-fe.h>)
#      include <postgresql/libpq-fe.h>
#      define UDB_HAS_POSTGRES 1
#    endif
#  endif
#  if !defined(UDB_NO_MYSQL)
#    if __has_include(<mysql/mysql.h>)
#      include <mysql/mysql.h>
#      define UDB_HAS_MYSQL 1
#    elif __has_include(<mariadb/mysql.h>)
#      include <mariadb/mysql.h>
#      define UDB_HAS_MYSQL 1
#    elif __has_include(<mysql.h>)
#      include <mysql.h>
#      define UDB_HAS_MYSQL 1
#    endif
#  endif
#  if !defined(UDB_NO_ODBC) && __has_include(<sql.h>) && __has_include(<sqlext.h>)
#    if defined(_WIN32)
#      include <windows.h>
#    endif
#    include <sql.h>
#    include <sqlext.h>
#    define UDB_HAS_ODBC 1
#  endif
#endif

namespace udb {

// ---- exceptions -------------------------------------------------------------
class database_exception : public std::runtime_error {
public: using std::runtime_error::runtime_error; };
class driver_not_available : public database_exception {
public: explicit driver_not_available(const std::string& d)
    : database_exception("driver not available: " + d) {} };

// ---- value system -----------------------------------------------------------
using Value = std::variant<std::monostate, int, long long, double,
                           std::string, bool, std::vector<std::uint8_t>>;
using Row = std::unordered_map<std::string, Value>;

inline std::string value_to_string(const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "NULL";
    if (std::holds_alternative<int>(v))        return std::to_string(std::get<int>(v));
    if (std::holds_alternative<long long>(v))  return std::to_string(std::get<long long>(v));
    if (std::holds_alternative<double>(v)) {
        return entityeditor::fmt_double(std::get<double>(v));
    }
    if (std::holds_alternative<std::string>(v)) return std::get<std::string>(v);
    if (std::holds_alternative<bool>(v))        return std::get<bool>(v) ? "true" : "false";
    return "[BLOB]";
}
inline double value_to_double(const Value& v) {
    if (std::holds_alternative<int>(v))       return std::get<int>(v);
    if (std::holds_alternative<long long>(v)) return (double)std::get<long long>(v);
    if (std::holds_alternative<double>(v))    return std::get<double>(v);
    if (std::holds_alternative<bool>(v))      return std::get<bool>(v) ? 1.0 : 0.0;
    if (std::holds_alternative<std::string>(v)) {
        try { return std::stod(std::get<std::string>(v)); } catch (...) { return 0.0; }
    }
    return 0.0;
}
inline long long value_to_int(const Value& v) {
    if (std::holds_alternative<int>(v))       return std::get<int>(v);
    if (std::holds_alternative<long long>(v)) return std::get<long long>(v);
    if (std::holds_alternative<double>(v))    return (long long)std::get<double>(v);
    if (std::holds_alternative<bool>(v))      return std::get<bool>(v) ? 1 : 0;
    if (std::holds_alternative<std::string>(v)) {
        try { return std::stoll(std::get<std::string>(v)); } catch (...) { return 0; }
    }
    return 0;
}

// ---- streaming --------------------------------------------------------------
class RecordStream {
public:
    virtual ~RecordStream() = default;
    virtual bool next(Row& out) = 0;
    virtual void reset() {}
    virtual std::size_t size_hint() const { return 0; }
};
class VectorStream : public RecordStream {
    std::vector<Row> data_; std::size_t pos_ = 0;
public:
    VectorStream() = default;
    explicit VectorStream(std::vector<Row> rows) : data_(std::move(rows)) {}
    bool next(Row& out) override {
        if (pos_ >= data_.size()) return false;
        out = data_[pos_++]; return true;
    }
    void reset() override { pos_ = 0; }
    std::size_t size_hint() const override { return data_.size(); }
    void add(Row r) { data_.push_back(std::move(r)); }
    const std::vector<Row>& rows() const { return data_; }
};

// ---- driver interface -------------------------------------------------------
// ---- stored procedures and bound parameters -----------------------------------------
struct ProcArg {
    enum Dir { In, Out, InOut };
    std::string name;                 // the database parameter name; OUT values are returned under it
    Value value;                      // IN / INOUT input
    Dir dir = In;
    std::string type = "string";      // string | integer | number | boolean: how OUT/INOUT values are returned
    int size = 4096;                  // buffer size for string OUT/INOUT (ODBC)
};
struct ProcOptions {
    std::string kind;                 // "function" | "procedure" | "" (the driver's default)
    bool want_return = false;         // capture the procedure's return value as outputs["return_value"] (ODBC)
};
struct ProcResult {
    std::vector<std::vector<Row>> sets;   // every result set, in order
    Row outputs;                          // OUT / INOUT values (and "return_value")
};
// SQL literal text for a value (used by drivers without server-side binding)
inline std::string sql_quote(const Value& v, bool backslash) {
    if (std::holds_alternative<std::monostate>(v)) return "NULL";
    if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "1" : "0";
    if (std::holds_alternative<int>(v) || std::holds_alternative<long long>(v)) return std::to_string(value_to_int(v));
    if (std::holds_alternative<double>(v)) { double d = std::get<double>(v); if (!std::isfinite(d)) throw database_exception("non-finite SQL number"); return entityeditor::fmt_double(d); }
    if (std::holds_alternative<std::vector<std::uint8_t>>(v)) throw database_exception("binary values cannot be written as SQL text");
    const std::string& s = std::get<std::string>(v);
    if (s.find('\0') != std::string::npos) throw database_exception("NUL byte in SQL value");
    std::string out = "'"; for (char c : s) { if (c == '\'' || (backslash && c == '\\')) out += c; out += c; } return out + "'";
}

class IDatabaseDriver {
public:
    virtual ~IDatabaseDriver() = default;
    // Run SQL given as text parts with a value between each pair: parts[0] v[0] parts[1] v[1] ... parts[n].
    // Server drivers bind the values with the server API; the default quotes them as literals.
    virtual std::unique_ptr<RecordStream> query_bound(const std::vector<std::string>& parts, const std::vector<Value>& values) {
        if (parts.size() != values.size() + 1) throw database_exception("query_bound: parts/values mismatch");
        std::string sql = parts[0]; for (size_t i = 0; i < values.size(); ++i) sql += sql_quote(values[i], backslash_escapes()) + parts[i + 1];
        return query(sql);
    }
    virtual bool backslash_escapes() const { return false; }
    // Call a stored procedure or function. Only enterprise drivers implement this.
    virtual ProcResult call_procedure(const std::string&, std::vector<ProcArg>&, const ProcOptions&) {
        throw database_exception(kind() + ": stored procedures are not supported by this driver");
    }
    virtual void connect(const std::string& conn) = 0;
    virtual void disconnect() = 0;
    virtual bool is_connected() const = 0;
    virtual std::string kind() const = 0;

    virtual void create_table(const std::string& table,
        const std::vector<std::pair<std::string,std::string>>& columns) = 0;
    virtual void drop_table(const std::string& table) = 0;
    virtual void insert(const std::string& table, const Row& row) = 0;
    virtual void insert_batch(const std::string& table, const std::vector<Row>& rows) {
        for (auto& r : rows) insert(table, r);
    }
    virtual void update(const std::string& table, const Row& set, const std::string& where) = 0;
    virtual void remove(const std::string& table, const std::string& where) = 0;
    virtual std::unique_ptr<RecordStream> query(const std::string& sql) = 0;
    virtual std::unique_ptr<RecordStream> scan_table(const std::string& table) = 0;
    virtual std::vector<std::string> list_tables() = 0;
};

// ---- minimal SQL for the memory and file drivers --------------------------------
// SELECT */cols FROM t [WHERE c op v [AND ...]]   INSERT INTO t (cols) VALUES (...)
// UPDATE t SET c=v[, ...] [WHERE ...]             DELETE FROM t [WHERE ...]
// op: = != <> < <= > >= IS [NOT] NULL. Anything else throws (never a silent no-op).
namespace simple {
inline bool trim_ws_empty(const std::string& s) { return s.find_first_not_of(" \t\r\n") == std::string::npos; }
struct Cond { std::string col, op; Value val; };
struct Stmt {
    enum Kind { Select, Insert, Update, Delete } kind = Select;
    std::string table; std::vector<std::string> cols; std::vector<Value> values; Row set; std::vector<Cond> where;
};
struct Tok { enum T { Id, Str, Num, Sym, End } t; std::string s; };
inline std::vector<Tok> lex(const std::string& q) {
    std::vector<Tok> out; size_t i = 0, n = q.size();
    auto bad = [&](const std::string& m) { throw database_exception("sql: " + m); };
    while (i < n) {
        char c = q[i];
        if (std::isspace((unsigned char)c)) { ++i; continue; }
        if (c == '-' && i + 1 < n && q[i + 1] == '-') { while (i < n && q[i] != '\n') ++i; continue; }
        if (c == '\'') { std::string s; for (++i;; ++i) { if (i >= n) bad("unterminated string");
            if (q[i] == '\'') { if (i + 1 < n && q[i + 1] == '\'') { s += '\''; ++i; } else { ++i; break; } } else s += q[i]; }
            out.push_back({Tok::Str, s}); continue; }
        if (c == '"' || c == '`') { size_t e = q.find(c, i + 1); if (e == std::string::npos) bad("unterminated identifier");
            out.push_back({Tok::Id, q.substr(i + 1, e - i - 1)}); i = e + 1; continue; }
        if (std::isalpha((unsigned char)c) || c == '_') { size_t a = i; while (i < n && (std::isalnum((unsigned char)q[i]) || q[i] == '_' || q[i] == '.')) ++i;
            out.push_back({Tok::Id, q.substr(a, i - a)}); continue; }
        if (std::isdigit((unsigned char)c) || ((c == '-' || c == '+') && i + 1 < n && (std::isdigit((unsigned char)q[i + 1]) || q[i + 1] == '.')) || (c == '.' && i + 1 < n && std::isdigit((unsigned char)q[i + 1]))) {
            size_t a = i++; while (i < n && (std::isdigit((unsigned char)q[i]) || q[i] == '.' || q[i] == 'e' || q[i] == 'E' ||
                ((q[i] == '-' || q[i] == '+') && (q[i - 1] == 'e' || q[i - 1] == 'E')))) ++i;
            out.push_back({Tok::Num, q.substr(a, i - a)}); continue; }
        if (c == '<' || c == '>' || c == '!') { std::string s(1, c); if (i + 1 < n && (q[i + 1] == '=' || (c == '<' && q[i + 1] == '>'))) s += q[++i]; ++i;
            if (s == "!") bad("unexpected '!'");
            out.push_back({Tok::Sym, s}); continue; }
        if (std::string("=(),*;").find(c) != std::string::npos) { out.push_back({Tok::Sym, std::string(1, c)}); ++i; continue; }
        bad(std::string("unexpected character '") + c + "'");
    }
    out.push_back({Tok::End, ""}); return out;
}
inline std::string up(std::string s) { for (auto& c : s) c = std::toupper((unsigned char)c); return s; }
class Parser {
    std::vector<Tok> t; size_t p = 0;
    [[noreturn]] void bad(const std::string& m) { throw database_exception("sql: " + m + " (the memory/file drivers support only SELECT, INSERT, UPDATE and DELETE with simple WHERE)"); }
    bool kw(const char* w) { if (t[p].t == Tok::Id && up(t[p].s) == w) { ++p; return true; } return false; }
    void need_kw(const char* w) { if (!kw(w)) bad(std::string("expected ") + w); }
    bool sym(const char* s) { if (t[p].t == Tok::Sym && t[p].s == s) { ++p; return true; } return false; }
    void need_sym(const char* s) { if (!sym(s)) bad(std::string("expected '") + s + "'"); }
    std::string ident() { if (t[p].t != Tok::Id) bad("expected a name"); return t[p++].s; }
    Value literal() {
        Tok k = t[p++];
        if (k.t == Tok::Str) return k.s;
        if (k.t == Tok::Num) { try { size_t e; if (k.s.find_first_of(".eE") == std::string::npos) { long long v = std::stoll(k.s, &e); if (e == k.s.size()) return v; }
            size_t e2; double d = std::stod(k.s, &e2); if (e2 == k.s.size()) return d; } catch (...) {} bad("bad number '" + k.s + "'"); }
        if (k.t == Tok::Id) { std::string u = up(k.s); if (u == "NULL") return std::monostate{}; if (u == "TRUE") return true; if (u == "FALSE") return false; }
        bad("expected a value"); 
    }
    std::vector<Cond> where() {
        std::vector<Cond> cs;
        if (!kw("WHERE")) return cs;
        do {
            Cond c; c.col = ident();
            if (kw("IS")) { bool neg = kw("NOT"); need_kw("NULL"); c.op = neg ? "IS NOT NULL" : "IS NULL"; }
            else { if (t[p].t != Tok::Sym) bad("expected a comparison operator"); c.op = t[p++].s;
                if (c.op != "=" && c.op != "!=" && c.op != "<>" && c.op != "<" && c.op != "<=" && c.op != ">" && c.op != ">=") bad("unsupported operator " + c.op);
                c.val = literal(); }
            cs.push_back(std::move(c));
        } while (kw("AND"));
        if (t[p].t == Tok::Id && up(t[p].s) == "OR") bad("OR is not supported");
        return cs;
    }
public:
    explicit Parser(const std::string& q) : t(lex(q)) {}
    Stmt parse() {
        Stmt s;
        if (kw("SELECT")) { s.kind = Stmt::Select;
            if (!sym("*")) { do s.cols.push_back(ident()); while (sym(",")); }
            need_kw("FROM"); s.table = ident(); s.where = where(); }
        else if (kw("INSERT")) { s.kind = Stmt::Insert; need_kw("INTO"); s.table = ident(); need_sym("(");
            do s.cols.push_back(ident()); while (sym(",")); need_sym(")"); need_kw("VALUES"); need_sym("(");
            do s.values.push_back(literal()); while (sym(",")); need_sym(")");
            if (s.cols.size() != s.values.size()) bad("column and value counts differ"); }
        else if (kw("UPDATE")) { s.kind = Stmt::Update; s.table = ident(); need_kw("SET");
            do { std::string c = ident(); need_sym("="); s.set[c] = literal(); } while (sym(","));
            s.where = where(); }
        else if (kw("DELETE")) { s.kind = Stmt::Delete; need_kw("FROM"); s.table = ident(); s.where = where(); }
        else bad("unsupported statement");
        sym(";");
        if (t[p].t != Tok::End) bad("unexpected text after the statement (only one statement is allowed)");
        return s;
    }
    std::vector<Cond> parse_where_clause() { std::vector<Cond> c = where(); if (t[p].t != Tok::End) bad("unexpected text in WHERE"); return c; }
};
inline bool numeric(const Value& v, double& d, bool& is_int, long long& i) {
    if (auto* x = std::get_if<int>(&v)) { d = *x; i = *x; is_int = true; return true; }
    if (auto* x = std::get_if<long long>(&v)) { d = (double)*x; i = *x; is_int = true; return true; }
    if (auto* x = std::get_if<double>(&v)) { d = *x; is_int = false; return true; }
    if (auto* x = std::get_if<bool>(&v)) { d = i = *x; is_int = true; return true; }
    return false;
}
inline bool matches(const Row& row, const std::vector<Cond>& cs) {
    for (auto& c : cs) {
        auto it = row.find(c.col); bool null = it == row.end() || std::holds_alternative<std::monostate>(it->second);
        if (c.op == "IS NULL") { if (!null) return false; continue; }
        if (c.op == "IS NOT NULL") { if (null) return false; continue; }
        if (null || std::holds_alternative<std::monostate>(c.val)) return false;   // SQL: comparison with NULL is never true
        int cmp; double a, b; bool ai, bi; long long x, y;
        if (numeric(it->second, a, ai, x) && numeric(c.val, b, bi, y)) cmp = (ai && bi) ? (x < y ? -1 : x > y) : (a < b ? -1 : a > b);
        else { int r = value_to_string(it->second).compare(value_to_string(c.val)); cmp = r < 0 ? -1 : r > 0; }
        bool ok = c.op == "=" ? cmp == 0 : (c.op == "!=" || c.op == "<>") ? cmp != 0 : c.op == "<" ? cmp < 0 : c.op == "<=" ? cmp <= 0 : c.op == ">" ? cmp > 0 : cmp >= 0;
        if (!ok) return false;
    }
    return true;
}
inline std::vector<Cond> parse_where(const std::string& w) { return trim_ws_empty(w) ? std::vector<Cond>{} : Parser("WHERE " + w).parse_where_clause(); }
} // namespace simple

// Shared by the memory and file drivers: executes one statement against a row set.
// Returns the selected rows (empty for writes); `changed` is set when rows were modified.
inline std::vector<Row> run_simple(std::vector<Row>& rows, const simple::Stmt& s, bool& changed) {
    std::vector<Row> out; changed = false;
    switch (s.kind) {
        case simple::Stmt::Select:
            for (auto& r : rows) if (simple::matches(r, s.where)) {
                if (s.cols.empty()) { out.push_back(r); continue; }
                Row p; for (auto& c : s.cols) { auto it = r.find(c); p[c] = it == r.end() ? Value{std::monostate{}} : it->second; } out.push_back(std::move(p)); }
            break;
        case simple::Stmt::Insert: { Row r; for (size_t i = 0; i < s.cols.size(); ++i) r[s.cols[i]] = s.values[i]; rows.push_back(std::move(r)); changed = true; break; }
        case simple::Stmt::Update:
            for (auto& r : rows) if (simple::matches(r, s.where)) { for (auto& kv : s.set) r[kv.first] = kv.second; changed = true; }
            break;
        case simple::Stmt::Delete: {
            auto keep = std::remove_if(rows.begin(), rows.end(), [&](const Row& r) { return simple::matches(r, s.where); });
            changed = keep != rows.end(); rows.erase(keep, rows.end()); break; }
    }
    return out;
}

// ---- memory driver ----------------------------------------------------------
class MemoryDriver : public IDatabaseDriver {
    struct TableData { std::vector<std::pair<std::string,std::string>> columns; std::vector<Row> rows; };
    std::unordered_map<std::string, TableData> tables_;
    bool connected_ = false;
public:
    void connect(const std::string&) override { connected_ = true; }
    void disconnect() override { connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "memory"; }
    void create_table(const std::string& t, const std::vector<std::pair<std::string,std::string>>& cols) override { tables_[t].columns = cols; }
    void drop_table(const std::string& t) override { tables_.erase(t); }
    void insert(const std::string& t, const Row& r) override { tables_[t].rows.push_back(r); }
    void update(const std::string& t, const Row& set, const std::string& where) override {
        auto cs = simple::parse_where(where);
        for (auto& row : tables_[t].rows) if (simple::matches(row, cs)) for (auto& kv : set) row[kv.first] = kv.second;
    }
    void remove(const std::string& t, const std::string& where) override {
        auto cs = simple::parse_where(where); auto& rows = tables_[t].rows;
        rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Row& r) { return simple::matches(r, cs); }), rows.end());
    }
    std::unique_ptr<RecordStream> query(const std::string& sql) override {
        simple::Stmt s = simple::Parser(sql).parse(); bool changed;
        return std::make_unique<VectorStream>(run_simple(tables_[s.table].rows, s, changed));
    }
    std::unique_ptr<RecordStream> scan_table(const std::string& t) override {
        auto it = tables_.find(t);
        return std::make_unique<VectorStream>(it == tables_.end() ? std::vector<Row>{} : it->second.rows);
    }
    std::vector<std::string> list_tables() override { std::vector<std::string> out; for (auto& kv : tables_) out.push_back(kv.first); return out; }
};

// ---- file drivers: csv tsv json jsonl xml yaml ini rss atom ------------------
// One driver over entity_editor.hpp. The file is parsed on connect (a missing file
// is an empty table; a malformed one throws). It is rewritten, atomically, only
// after an insert/update/remove -- never merely for being read. CSV keeps its
// column order. The table name in SQL is ignored: the file is the table.
class FileDriver : public IDatabaseDriver {
    std::string format_, path_; std::vector<Row> rows_; std::vector<std::string> columns_;
    bool connected_ = false; char delim_ = ',';
    static entityeditor::Value to_ee(const Value& v) {
        if (std::holds_alternative<int>(v)) return (long long)std::get<int>(v);
        if (std::holds_alternative<std::vector<std::uint8_t>>(v)) throw database_exception("binary values cannot be stored in a text file");
        return std::visit([](const auto& x) -> entityeditor::Value {
            using X = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<X, int> || std::is_same_v<X, std::vector<std::uint8_t>>) return std::monostate{};
            else return x; }, v);
    }
    static Value from_ee(const entityeditor::Value& v) { return std::visit([](const auto& x) -> Value { return x; }, v); }
    void load() {
        rows_.clear(); columns_.clear();
        std::ifstream probe(path_, std::ios::binary);
        if (!probe) return;
        probe.close();
        try {
            std::string text = entityeditor::read_text(path_);
            for (auto& r : entityeditor::parse_as(format_ == "csv" && delim_ != ',' ? "tsv" : format_, text)) {
                Row row; for (auto& kv : r) row[kv.first] = from_ee(kv.second); rows_.push_back(std::move(row)); }
            if (format_ == "csv" || format_ == "tsv") { entityeditor::CsvOptions o; o.delim = delim_ != ',' ? delim_ : (format_ == "tsv" ? '\t' : ','); columns_ = entityeditor::csv_header(text, o); }
        } catch (const entityeditor::ParseError& e) { throw database_exception(std::string(e.what())); }
    }
    void save() {
        std::vector<entityeditor::Row> out;
        for (auto& r : rows_) { entityeditor::Row row; for (auto& kv : r) row[kv.first] = to_ee(kv.second); out.push_back(std::move(row)); }
        std::string text;
        try { text = entityeditor::write_as(format_, out, &columns_); }
        catch (const entityeditor::ParseError& e) { throw database_exception(e.what()); }
        if (!entityeditor::write_file_atomic(path_, text)) throw database_exception("cannot write " + path_);
    }
    template <class F> void write_op(F f) { auto backup = rows_; try { if (f()) save(); } catch (...) { rows_ = backup; throw; } }
public:
    explicit FileDriver(std::string format) : format_(entityeditor::format_of(format)) {}
    void connect(const std::string& conn) override {
        if (conn.empty()) throw database_exception(format_ + " driver requires a file path");
        path_ = conn; load(); connected_ = true;
    }
    void disconnect() override { connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return format_; }
    void set_delimiter(const std::string& d) { if (format_ != "csv") throw database_exception("set_delimiter applies to csv only"); if (!d.empty()) delim_ = d[0]; }

    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>& cols) override {
        if (columns_.empty()) for (auto& c : cols) columns_.push_back(c.first);
    }
    void drop_table(const std::string&) override { write_op([&] { rows_.clear(); return true; }); }
    void insert(const std::string&, const Row& r) override { write_op([&] { rows_.push_back(r); return true; }); }
    void update(const std::string&, const Row& set, const std::string& where) override {
        auto cs = simple::parse_where(where);
        write_op([&] { bool ch = false; for (auto& row : rows_) if (simple::matches(row, cs)) { for (auto& kv : set) row[kv.first] = kv.second; ch = true; } return ch; });
    }
    void remove(const std::string&, const std::string& where) override {
        auto cs = simple::parse_where(where);
        write_op([&] { auto k = std::remove_if(rows_.begin(), rows_.end(), [&](const Row& r) { return simple::matches(r, cs); });
                       bool ch = k != rows_.end(); rows_.erase(k, rows_.end()); return ch; });
    }
    std::unique_ptr<RecordStream> query(const std::string& sql) override {
        simple::Stmt s = simple::Parser(sql).parse(); std::vector<Row> out;
        write_op([&] { bool ch; out = run_simple(rows_, s, ch); return ch; });
        return std::make_unique<VectorStream>(std::move(out));
    }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override { return std::make_unique<VectorStream>(rows_); }
    std::vector<std::string> list_tables() override { return {format_}; }
};

// ---- SQLite driver (enabled when <sqlite3.h> is available) ------------------
#ifdef UDB_HAS_SQLITE
class SqliteDriver : public IDatabaseDriver {
    sqlite3* db_ = nullptr;
public:
    ~SqliteDriver() override { disconnect(); }
    void connect(const std::string& conn) override {
        if (sqlite3_open(conn.empty() ? ":memory:" : conn.c_str(), &db_) != SQLITE_OK)
            { std::string m = db_ ? sqlite3_errmsg(db_) : "out of memory"; disconnect(); throw database_exception("sqlite connect failed: " + conn + ": " + m); }
    }
    void disconnect() override { if (db_) { sqlite3_close(db_); db_ = nullptr; } }
    bool is_connected() const override { return db_ != nullptr; }
    std::string kind() const override { return "sqlite"; }

    void create_table(const std::string& t,
        const std::vector<std::pair<std::string,std::string>>& cols) override {
        std::string sql = "CREATE TABLE IF NOT EXISTS " + t + " (";
        for (size_t i=0;i<cols.size();++i)
            sql += cols[i].first + " " + cols[i].second + (i+1<cols.size()?",":"");
        sql += ")";
        exec(sql);
    }
    void drop_table(const std::string& t) override { exec("DROP TABLE IF EXISTS " + t); }
    void insert(const std::string& t, const Row& r) override {
        std::string cols, vals;
        for (auto& kv : r) {
            if (!cols.empty()) { cols += ","; vals += ","; }
            cols += kv.first;
            vals += literal(kv.second);
        }
        exec("INSERT INTO " + t + " (" + cols + ") VALUES (" + vals + ")");
    }
    void update(const std::string& t, const Row& set, const std::string& where) override {
        std::string sql = "UPDATE " + t + " SET ";
        bool first = true;
        for (auto& kv : set) {
            if (!first) sql += ",";
            first = false;
            sql += kv.first + "=" + literal(kv.second);
        }
        if (!where.empty()) sql += " WHERE " + where;
        exec(sql);
    }
    void remove(const std::string& t, const std::string& where) override {
        std::string sql = "DELETE FROM " + t;
        if (!where.empty()) sql += " WHERE " + where;
        exec(sql);
    }
    std::unique_ptr<RecordStream> query(const std::string& sql) override {
        auto vs = std::make_unique<VectorStream>();
        sqlite3_stmt* stmt = nullptr;
        const char* tail = nullptr;
        if (!db_) throw database_exception("sqlite: not connected");
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, &tail) != SQLITE_OK)
            throw database_exception(std::string("sqlite prepare failed: ") + sqlite3_errmsg(db_));
        if (!stmt) return vs;                                    // empty statement
        if (!trim_ws_only(tail)) { sqlite3_finalize(stmt); throw database_exception("sqlite: only one SQL statement is allowed per query"); }
        int rc;
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            Row r;
            int n = sqlite3_column_count(stmt);
            for (int i=0;i<n;++i) {
                const char* cn = sqlite3_column_name(stmt, i); std::string name = cn ? cn : "";
                int type = sqlite3_column_type(stmt, i);
                if (type==SQLITE_INTEGER) r[name] = (long long)sqlite3_column_int64(stmt,i);
                else if (type==SQLITE_FLOAT) r[name] = sqlite3_column_double(stmt,i);
                else if (type==SQLITE_NULL) r[name] = std::monostate{};
                else if (type==SQLITE_BLOB) { const auto* b = static_cast<const std::uint8_t*>(sqlite3_column_blob(stmt,i));
                    r[name] = std::vector<std::uint8_t>(b, b + sqlite3_column_bytes(stmt,i)); }
                else {
                    const unsigned char* txt = sqlite3_column_text(stmt,i);
                    r[name] = txt ? std::string((const char*)txt) : std::string();
                }
            }
            vs->add(std::move(r));
        }
        std::string err = rc == SQLITE_DONE ? "" : sqlite3_errmsg(db_);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) throw database_exception("sqlite query failed: " + err);
        return vs;
    }
    std::unique_ptr<RecordStream> scan_table(const std::string& t) override {
        return query("SELECT * FROM " + t);
    }
    std::vector<std::string> list_tables() override {
        std::vector<std::string> out;
        auto stream = query("SELECT name FROM sqlite_master WHERE type='table'");
        Row r;
        while (stream->next(r)) {
            auto it = r.find("name");
            if (it != r.end()) out.push_back(value_to_string(it->second));
        }
        return out;
    }
private:
    static bool trim_ws_only(const char* s) { while (s && *s) { if (!std::isspace((unsigned char)*s) && *s != ';') return false; ++s; } return true; }
    void exec(const std::string& sql) {
        char* err = nullptr;
        if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
            std::string msg = err ? err : "unknown";
            sqlite3_free(err);
            throw database_exception("sqlite exec failed: " + msg);
        }
    }
    std::string literal(const Value& v) {
        if (std::holds_alternative<std::string>(v)) {
            std::string s = std::get<std::string>(v), out = "'";
            for (char c : s) { if (c=='\'') out += '\''; out += c; }
            return out + "'";
        }
        if (std::holds_alternative<std::monostate>(v)) return "NULL";
        if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "1" : "0";
        return value_to_string(v);
    }
};
#endif // UDB_HAS_SQLITE

#include "udb_enterprise.hpp"

// ---- factory + facade -------------------------------------------------------
inline std::unique_ptr<IDatabaseDriver> make_driver(const std::string& type) {
    if (type == "memory")     return std::make_unique<MemoryDriver>();
    {
        std::string f = entityeditor::format_of(type);
        for (const char* k : {"csv", "tsv", "json", "jsonl", "xml", "yaml", "ini", "rss", "atom"})
            if (f == k) return std::make_unique<FileDriver>(f);
    }
#ifdef UDB_HAS_SQLITE
    if (type == "sqlite")     return std::make_unique<SqliteDriver>();
#endif
    {
        std::string t = type; for (auto& c : t) c = (char)std::tolower((unsigned char)c);
        if (t == "postgresql" || t == "postgres" || t == "pgsql") {
#ifdef UDB_HAS_POSTGRES
            return std::make_unique<PostgresDriver>("postgresql");
#else
            throw driver_not_available("postgresql (built without libpq)");
#endif
        }
        if (t == "mysql" || t == "mariadb") {
#ifdef UDB_HAS_MYSQL
            return std::make_unique<MySqlDriver>(t);
#else
            throw driver_not_available(t + " (built without the MySQL/MariaDB client library)");
#endif
        }
        if (t == "odbc" || t == "sqlserver" || t == "mssql" || t == "oracle" || t == "db2") {
#ifdef UDB_HAS_ODBC
            return std::make_unique<OdbcDriver>(t);
#else
            throw driver_not_available(t + " (built without ODBC)");
#endif
        }
    }
    throw database_exception("unknown driver: " + type);
}

class UniversalDatabase {
    std::unique_ptr<IDatabaseDriver> primary_;
    std::unordered_map<std::string, std::unique_ptr<IDatabaseDriver>> attached_;
public:
    UniversalDatabase(const std::string& driver, const std::string& conn) {
        primary_ = make_driver(driver);
        primary_->connect(conn);
    }
    void attach_database(const std::string& alias, const std::string& driver,
                         const std::string& conn) {
        auto d = make_driver(driver);
        d->connect(conn);
        attached_[alias] = std::move(d);
    }
    IDatabaseDriver& driver(const std::string& alias = "") {
        if (alias.empty()) return *primary_;
        auto it = attached_.find(alias);
        if (it == attached_.end()) throw database_exception("no attached db: " + alias);
        return *it->second;
    }
    void insert(const std::string& table, const Row& row) { primary_->insert(table, row); }
    void insert_batch(const std::string& table, const std::vector<Row>& rows) {
        primary_->insert_batch(table, rows);
    }
    std::unique_ptr<RecordStream> query(const std::string& sql) { return primary_->query(sql); }
    // Transfer every row of a source table into a target (possibly attached) db.
    void transfer_between_drivers(const std::string& src_alias, const std::string& src_table,
                                  const std::string& dst_alias, const std::string& dst_table) {
        IDatabaseDriver& src = driver(src_alias);
        IDatabaseDriver& dst = driver(dst_alias);
        auto stream = src.scan_table(src_table);
        std::vector<Row> batch; Row r;
        while (stream->next(r)) {
            batch.push_back(r);
            if (batch.size() >= 1000) { dst.insert_batch(dst_table, batch); batch.clear(); }
        }
        if (!batch.empty()) dst.insert_batch(dst_table, batch);
    }
};

} // namespace udb
