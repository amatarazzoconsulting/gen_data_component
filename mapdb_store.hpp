// mapdb_store.hpp -- MapDB native storage backend for GenContainer.
// Schemas and tables are kept as SEPARATE files:
//     <store>/<table>.schema   human-readable column definition
//     <store>/<table>.table    record data (append-only, latest-wins)
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace mapdb {
namespace fs = std::filesystem;

struct mapdb_error : std::runtime_error { using std::runtime_error::runtime_error; };

// ---- value / row ------------------------------------------------------------
using blob  = std::vector<std::uint8_t>;
using value = std::variant<std::monostate, bool, std::int64_t, double, std::string, blob>;

inline std::string to_text(const value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "";
    if (std::holds_alternative<bool>(v))           return std::get<bool>(v) ? "true" : "false";
    if (std::holds_alternative<std::int64_t>(v))   return std::to_string(std::get<std::int64_t>(v));
    if (std::holds_alternative<double>(v)) {
        std::ostringstream os; os << std::get<double>(v); return os.str();
    }
    if (std::holds_alternative<std::string>(v))   return std::get<std::string>(v);
    return "[BLOB]";
}
inline std::int64_t to_int(const value& v) {
    if (std::holds_alternative<std::int64_t>(v)) return std::get<std::int64_t>(v);
    if (std::holds_alternative<double>(v))       return (std::int64_t)std::get<double>(v);
    if (std::holds_alternative<bool>(v))         return std::get<bool>(v) ? 1 : 0;
    if (std::holds_alternative<std::string>(v))  return std::strtoll(std::get<std::string>(v).c_str(), nullptr, 10);
    return 0;
}

using row = std::vector<std::pair<std::string, value>>;
inline const value* get_field(const row& r, const std::string& k) {
    for (auto& kv : r) if (kv.first == k) return &kv.second;
    return nullptr;
}
inline std::string field_text(const row& r, const std::string& k) {
    auto* p = get_field(r, k); return p ? to_text(*p) : std::string();
}

// ---- schema -----------------------------------------------------------------
enum class col_type { text, integer, decimal, boolean, date, time, picture, blob };
inline std::string type_name(col_type t) {
    switch (t) {
        case col_type::integer: return "Integer";
        case col_type::decimal: return "Decimal";
        case col_type::boolean: return "Bool";
        case col_type::date:    return "Date";
        case col_type::time:    return "Time";
        case col_type::picture: return "Picture";
        case col_type::blob:    return "Blob";
        default:                return "Text";
    }
}
inline col_type type_from_name(const std::string& n) {
    std::string s = n;
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    if (s == "integer" || s == "int")  return col_type::integer;
    if (s == "decimal" || s == "real") return col_type::decimal;
    if (s == "bool" || s == "boolean") return col_type::boolean;
    if (s == "date")                   return col_type::date;
    if (s == "time")                   return col_type::time;
    if (s == "picture")                return col_type::picture;
    if (s == "blob" || s == "binary")  return col_type::blob;
    return col_type::text;
}

struct column {
    std::string name;
    col_type    type = col_type::text;
    bool        key  = false;
    int         width = 0;
    int         precision = -1;
};
struct schema {
    std::string name;
    std::vector<column> columns;
    const column* find(const std::string& n) const {
        for (auto& c : columns) if (c.name == n) return &c;
        return nullptr;
    }
    const column* key_column() const {
        for (auto& c : columns) if (c.key) return &c;
        return nullptr;
    }
};

inline std::string write_schema(const schema& s) {
    std::ostringstream os;
    os << "Table " << s.name << "\nColumns\n";
    for (auto& c : s.columns) {
        os << c.name << " " << type_name(c.type);
        if (c.key)       os << " Key";
        if (c.width)     os << " Width=" << c.width;
        if (c.precision >= 0) os << " Precision=" << c.precision;
        os << "\n";
    }
    os << "***\n";
    return os.str();
}
inline schema parse_schema(const std::string& text) {
    schema s;
    std::istringstream is(text);
    std::string line; bool in_cols = false;
    while (std::getline(is, line)) {
        // trim
        while (!line.empty() && (line.back()=='\r'||line.back()==' '||line.back()=='\t')) line.pop_back();
        if (line.empty() || line[0]=='#') continue;
        if (line.rfind("Table ",0)==0) { s.name = line.substr(6); continue; }
        if (line=="Columns") { in_cols = true; continue; }
        if (line=="***")     { in_cols = false; continue; }
        if (in_cols) {
            std::istringstream ls(line);
            column c; std::string tname, tok;
            ls >> c.name >> tname;
            c.type = type_from_name(tname);
            while (ls >> tok) {
                if (tok=="Key") c.key = true;
                else if (tok.rfind("Width=",0)==0)     c.width = std::atoi(tok.c_str()+6);
                else if (tok.rfind("Precision=",0)==0) c.precision = std::atoi(tok.c_str()+10);
            }
            s.columns.push_back(c);
        }
    }
    return s;
}

// ---- serialization (record <-> line) ---------------------------------------
// Fields are escaped so the separator/newlines round-trip safely.
inline std::string escape_field(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c=='\\') out += "\\\\";
        else if (c=='|') out += "\\p";
        else if (c=='\n') out += "\\n";
        else if (c=='\r') out += "\\r";
        else out += c;
    }
    return out;
}
inline std::string unescape_field(const std::string& s) {
    std::string out;
    for (size_t i=0;i<s.size();++i) {
        if (s[i]=='\\' && i+1<s.size()) {
            char e = s[++i];
            if (e=='\\') out += '\\';
            else if (e=='p') out += '|';
            else if (e=='n') out += '\n';
            else if (e=='r') out += '\r';
            else out += e;
        } else out += s[i];
    }
    return out;
}

inline value coerce(const std::string& text, col_type t) {
    switch (t) {
        case col_type::integer: return value{(std::int64_t)std::strtoll(text.c_str(),nullptr,10)};
        case col_type::decimal: return value{std::strtod(text.c_str(),nullptr)};
        case col_type::boolean: return value{text=="true"||text=="1"};
        default:                return value{text};
    }
}

// ---- a single table (one .schema file + one .table file) --------------------
class table {
public:
    table(std::string store_dir, std::string name)
        : dir_(std::move(store_dir)), name_(std::move(name)) {}

    const std::string& name() const { return name_; }
    const schema& get_schema() const { return schema_; }
    std::size_t count() const { return latest_.size(); }

    void create(const schema& s) {
        schema_ = s; schema_.name = name_;
        fs::create_directories(dir_);
        write_schema_file();
        // open table file (append log)
        std::ofstream f(table_path(), std::ios::app);
        rebuild();
    }
    void open() {
        std::ifstream in(schema_path());
        if (!in.is_open()) throw mapdb_error("missing schema file: " + schema_path());
        std::stringstream ss; ss << in.rdbuf();
        schema_ = parse_schema(ss.str());
        rebuild();
    }
    bool exists() const { return fs::exists(schema_path()); }

    std::uint64_t insert(const row& r) {
        std::uint64_t id = ++next_id_;
        append_record(id, 1, r);
        latest_[id] = r;
        index_add(id, r);
        return id;
    }
    bool update(std::uint64_t id, const row& r) {
        auto it = latest_.find(id);
        if (it == latest_.end()) return false;
        row merged = it->second;
        for (auto& kv : r) set_field(merged, kv.first, kv.second);
        index_remove(id);
        append_record(id, 1, merged);
        it->second = merged;
        index_add(id, merged);
        return true;
    }
    bool remove(std::uint64_t id) {
        auto it = latest_.find(id);
        if (it == latest_.end()) return false;
        index_remove(id);
        append_record(id, 0, {});          // tombstone
        latest_.erase(it);
        return true;
    }
    std::optional<row> get(std::uint64_t id) const {
        auto it = latest_.find(id);
        if (it == latest_.end()) return std::nullopt;
        return it->second;
    }
    void scan(const std::function<bool(std::uint64_t, const row&)>& cb) const {
        std::vector<std::uint64_t> ids;
        ids.reserve(latest_.size());
        for (auto& kv : latest_) ids.push_back(kv.first);
        std::sort(ids.begin(), ids.end());
        for (auto id : ids) if (!cb(id, latest_.at(id))) break;
    }
    std::vector<std::uint64_t> find(const std::string& col, const std::string& v) const {
        auto ci = index_.find(col);
        if (ci != index_.end()) {
            auto k = ci->second.find(v);
            if (k != ci->second.end()) return k->second;
        }
        std::vector<std::uint64_t> out;      // fall back to scan
        scan([&](std::uint64_t id, const row& r){
            if (field_text(r, col) == v) out.push_back(id);
            return true;
        });
        return out;
    }
    void flush() { compact(); }

private:
    std::string schema_path() const { return dir_ + "/" + name_ + ".schema"; }
    std::string table_path()  const { return dir_ + "/" + name_ + ".table"; }

    void write_schema_file() const {
        std::ofstream out(schema_path());
        out << write_schema(schema_);
    }
    void set_field(row& r, const std::string& k, value v) {
        for (auto& kv : r) if (kv.first==k) { kv.second = std::move(v); return; }
        r.emplace_back(k, std::move(v));
    }
    void append_record(std::uint64_t id, int live, const row& r) {
        std::ofstream f(table_path(), std::ios::app);
        f << id << "|" << live;
        for (auto& c : schema_.columns)
            f << "|" << escape_field(field_text(r, c.name));
        f << "\n";
    }
    // Replay the append-only log; last write wins, tombstones delete.
    void rebuild() {
        latest_.clear(); index_.clear(); next_id_ = 0;
        std::ifstream in(table_path());
        if (!in.is_open()) return;
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty()) continue;
            std::vector<std::string> parts;
            std::string cur;
            for (size_t i=0;i<line.size();++i) {
                if (line[i]=='\\' && i+1<line.size()) { cur += line[i]; cur += line[i+1]; ++i; }
                else if (line[i]=='|') { parts.push_back(cur); cur.clear(); }
                else cur += line[i];
            }
            parts.push_back(cur);
            if (parts.size() < 2) continue;
            std::uint64_t id = std::strtoull(parts[0].c_str(),nullptr,10);
            int live = std::atoi(parts[1].c_str());
            next_id_ = std::max(next_id_, id);
            if (!live) { index_remove(id); latest_.erase(id); continue; }
            row r;
            for (size_t i=0;i<schema_.columns.size() && (i+2)<parts.size();++i)
                r.emplace_back(schema_.columns[i].name,
                               coerce(unescape_field(parts[i+2]), schema_.columns[i].type));
            index_remove(id);
            latest_[id] = r;
            index_add(id, r);
        }
    }
    void index_add(std::uint64_t id, const row& r) {
        for (auto& c : schema_.columns)
            index_[c.name][field_text(r, c.name)].push_back(id);
    }
    void index_remove(std::uint64_t id) {
        for (auto& ci : index_)
            for (auto& kv : ci.second) {
                auto& v = kv.second;
                v.erase(std::remove(v.begin(), v.end(), id), v.end());
            }
    }
    // Rewrite the log keeping only live records (compaction).
    void compact() {
        std::string tmp = table_path() + ".tmp";
        {
            std::ofstream f(tmp);
            for (auto& kv : latest_) {
                f << kv.first << "|1";
                for (auto& c : schema_.columns)
                    f << "|" << escape_field(field_text(kv.second, c.name));
                f << "\n";
            }
        }
        fs::rename(tmp, table_path());
    }

    std::string dir_, name_;
    schema schema_;
    std::unordered_map<std::uint64_t, row> latest_;
    std::unordered_map<std::string,
        std::unordered_map<std::string, std::vector<std::uint64_t>>> index_;
    std::uint64_t next_id_ = 0;
};

// ---- store: a directory of tables ------------------------------------------
class store {
public:
    explicit store(std::string dir) : dir_(std::move(dir)) {
        fs::create_directories(dir_);
        for (auto& e : fs::directory_iterator(dir_))
            if (e.path().extension() == ".schema")
                open_table(e.path().stem().string());
    }
    bool has_table(const std::string& n) const { return tables_.count(n) != 0; }
    std::vector<std::string> tables() const {
        std::vector<std::string> out;
        for (auto& kv : tables_) out.push_back(kv.first);
        std::sort(out.begin(), out.end());
        return out;
    }
    table& create_table(const schema& s) {
        auto t = std::make_unique<table>(dir_, s.name);
        t->create(s);
        auto* p = t.get();
        tables_[s.name] = std::move(t);
        return *p;
    }
    table& get_table(const std::string& n) {
        auto it = tables_.find(n);
        if (it == tables_.end()) throw mapdb_error("no such table: " + n);
        return *it->second;
    }
    void flush() { for (auto& kv : tables_) kv.second->flush(); }

private:
    void open_table(const std::string& n) {
        auto t = std::make_unique<table>(dir_, n);
        t->open();
        tables_[n] = std::move(t);
    }
    std::string dir_;
    std::unordered_map<std::string, std::unique_ptr<table>> tables_;
};

} // namespace mapdb
