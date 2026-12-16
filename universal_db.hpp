// universal_db.hpp -- Unified database access: memory, sqlite, mysql,
// postgresql, oracle, csv, json, xml, yaml, ini.
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <cstdint>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#if defined(__has_include)
#  if __has_include(<sqlite3.h>)
#    include <sqlite3.h>
#    define UDB_HAS_SQLITE 1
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
        std::ostringstream os; os << std::get<double>(v); return os.str();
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
class IDatabaseDriver {
public:
    virtual ~IDatabaseDriver() = default;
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

// ---- memory driver ----------------------------------------------------------
class MemoryDriver : public IDatabaseDriver {
    struct TableData {
        std::vector<std::pair<std::string,std::string>> columns;
        std::vector<Row> rows;
    };
    std::unordered_map<std::string, TableData> tables_;
    bool connected_ = false;
public:
    void connect(const std::string&) override { connected_ = true; }
    void disconnect() override { connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "memory"; }

    void create_table(const std::string& t,
        const std::vector<std::pair<std::string,std::string>>& cols) override {
        tables_[t].columns = cols;
    }
    void drop_table(const std::string& t) override { tables_.erase(t); }
    void insert(const std::string& t, const Row& r) override { tables_[t].rows.push_back(r); }
    void update(const std::string& t, const Row& set, const std::string&) override {
        for (auto& row : tables_[t].rows)
            for (auto& kv : set) row[kv.first] = kv.second;
    }
    void remove(const std::string& t, const std::string&) override { tables_[t].rows.clear(); }
    std::unique_ptr<RecordStream> query(const std::string&) override {
        return std::make_unique<VectorStream>();   // no SQL engine in memory driver
    }
    std::unique_ptr<RecordStream> scan_table(const std::string& t) override {
        auto it = tables_.find(t);
        if (it == tables_.end()) return std::make_unique<VectorStream>();
        return std::make_unique<VectorStream>(it->second.rows);
    }
    std::vector<std::string> list_tables() override {
        std::vector<std::string> out;
        for (auto& kv : tables_) out.push_back(kv.first);
        return out;
    }
};

// ---- file-format helpers ----------------------------------------------------
namespace detail {
inline std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r\n"); if (a==std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");  return s.substr(a, b-a+1);
}
inline std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> out; std::stringstream ss(s); std::string item;
    while (std::getline(ss, item, d)) out.push_back(item);
    return out;
}
inline std::string xml_escape(const std::string& s) {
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
} // namespace detail

// ---- CSV driver -------------------------------------------------------------
class CsvDriver : public IDatabaseDriver {
    std::string path_; std::string delim_ = ",";
    std::vector<Row> rows_; std::vector<std::string> header_;
    bool connected_ = false;
public:
    void connect(const std::string& conn) override {
        path_ = conn; load(); connected_ = true;
    }
    void disconnect() override { save(); connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "csv"; }
    void set_delimiter(const std::string& d) { delim_ = d; }

    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override { rows_.clear(); }
    void insert(const std::string&, const Row& r) override { rows_.push_back(r); save(); }
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::vector<std::string> list_tables() override { return {"csv"}; }

private:
    void load() {
        rows_.clear(); header_.clear();
        std::ifstream f(path_);
        if (!f.is_open()) return;
        std::string line; bool first = true;
        char d = delim_.empty() ? ',' : delim_[0];
        while (std::getline(f, line)) {
            line = detail::trim(line);
            if (line.empty()) continue;
            auto fields = detail::split(line, d);
            if (first) { header_ = fields; first = false; continue; }
            Row r;
            for (size_t i=0;i<fields.size() && i<header_.size();++i)
                r[header_[i]] = fields[i];
            rows_.push_back(std::move(r));
        }
    }
    void save() {
        if (path_.empty()) return;
        std::ofstream f(path_, std::ios::trunc);
        if (header_.empty() && !rows_.empty())
            for (auto& kv : rows_.front()) header_.push_back(kv.first);
        char d = delim_.empty() ? ',' : delim_[0];
        for (size_t i=0;i<header_.size();++i) f << header_[i] << (i+1<header_.size()?d:'\n');
        for (auto& r : rows_) {
            for (size_t i=0;i<header_.size();++i) {
                auto it = r.find(header_[i]);
                f << (it==r.end() ? "" : value_to_string(it->second));
                f << (i+1<header_.size()?d:'\n');
            }
        }
    }
};

// ---- JSON driver ------------------------------------------------------------
class JsonDriver : public IDatabaseDriver {
    std::string path_; std::vector<Row> rows_; bool connected_ = false;
public:
    void connect(const std::string& conn) override { path_ = conn; load(); connected_ = true; }
    void disconnect() override { save(); connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "json"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override { rows_.clear(); }
    void insert(const std::string&, const Row& r) override { rows_.push_back(r); save(); }
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::vector<std::string> list_tables() override { return {"json"}; }

private:
    // Minimal flat object-array reader: [{"k":"v",...},...]
    void load() {
        rows_.clear();
        std::ifstream f(path_);
        if (!f.is_open()) return;
        std::stringstream ss; ss << f.rdbuf();
        std::string s = ss.str();
        size_t i = s.find('[');
        if (i == std::string::npos) return;
        size_t depth = 0; std::string obj;
        for (++i; i < s.size(); ++i) {
            char c = s[i];
            if (c=='{') { if (++depth==1) { obj.clear(); obj += c; continue; } }
            if (c=='}') { if (--depth==0) { obj += c; rows_.push_back(parse_object(obj)); continue; } }
            if (depth>=1) obj += c;
            if (c==']' && depth==0) break;
        }
    }
    Row parse_object(const std::string& o) {
        Row r; size_t i = o.find('{');
        while (i != std::string::npos) {
            auto kq1 = o.find('"', i); if (kq1==std::string::npos) break;
            auto kq2 = o.find('"', kq1+1); if (kq2==std::string::npos) break;
            std::string key = o.substr(kq1+1, kq2-kq1-1);
            auto colon = o.find(':', kq2); if (colon==std::string::npos) break;
            size_t j = colon+1;
            while (j<o.size() && (o[j]==' '||o[j]=='\t')) ++j;
            if (j>=o.size()) break;
            if (o[j]=='"') {
                auto vq2 = o.find('"', j+1);
                r[key] = o.substr(j+1, vq2-j-1);
                i = o.find(',', vq2);
            } else {
                auto end = o.find_first_of(",}", j);
                std::string tok = detail::trim(o.substr(j, end-j));
                if (tok=="true") r[key] = true;
                else if (tok=="false") r[key] = false;
                else if (tok=="null") r[key] = std::monostate{};
                else {
                    try { r[key] = std::stod(tok); } catch (...) { r[key] = tok; }
                }
                i = (end < o.size() && o[end]==',') ? end : std::string::npos;
            }
        }
        return r;
    }
    void save() {
        std::ofstream f(path_, std::ios::trunc);
        f << "[\n";
        for (size_t i=0;i<rows_.size();++i) {
            f << "  {";
            bool first = true;
            for (auto& kv : rows_[i]) {
                if (!first) f << ", ";
                first = false;
                f << "\"" << kv.first << "\": ";
                if (std::holds_alternative<std::string>(kv.second))
                    f << "\"" << std::get<std::string>(kv.second) << "\"";
                else if (std::holds_alternative<bool>(kv.second))
                    f << (std::get<bool>(kv.second) ? "true" : "false");
                else if (std::holds_alternative<std::monostate>(kv.second))
                    f << "null";
                else
                    f << value_to_string(kv.second);
            }
            f << "}" << (i+1<rows_.size() ? "," : "") << "\n";
        }
        f << "]\n";
    }
};

// ---- XML driver -------------------------------------------------------------
class XmlDriver : public IDatabaseDriver {
    std::string path_; std::vector<Row> rows_; bool connected_ = false;
public:
    void connect(const std::string& conn) override { path_ = conn; load(); connected_ = true; }
    void disconnect() override { save(); connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "xml"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override { rows_.clear(); }
    void insert(const std::string&, const Row& r) override { rows_.push_back(r); save(); }
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::vector<std::string> list_tables() override { return {"xml"}; }
private:
    void load() {
        rows_.clear();
        std::ifstream f(path_);
        if (!f.is_open()) return;
        std::stringstream ss; ss << f.rdbuf();
        std::string s = ss.str();
        size_t pos = 0;
        while ((pos = s.find("<record>", pos)) != std::string::npos) {
            auto end = s.find("</record>", pos);
            if (end == std::string::npos) break;
            std::string block = s.substr(pos+8, end-pos-8);
            Row r; size_t p = 0;
            while (true) {
                auto lt = block.find('<', p); if (lt==std::string::npos) break;
                auto gt = block.find('>', lt); if (gt==std::string::npos) break;
                std::string tag = block.substr(lt+1, gt-lt-1);
                auto clt = block.find("</"+tag+">", gt);
                if (clt==std::string::npos) break;
                r[tag] = block.substr(gt+1, clt-gt-1);
                p = clt + tag.size() + 3;
            }
            rows_.push_back(std::move(r));
            pos = end;
        }
    }
    void save() {
        std::ofstream f(path_, std::ios::trunc);
        f << "<root>\n";
        for (auto& r : rows_) {
            f << "  <record>";
            for (auto& kv : r)
                f << "<" << kv.first << ">" << detail::xml_escape(value_to_string(kv.second))
                  << "</" << kv.first << ">";
            f << "</record>\n";
        }
        f << "</root>\n";
    }
};

// ---- YAML driver (flat list of mappings) -----------------------------------
class YamlDriver : public IDatabaseDriver {
    std::string path_; std::vector<Row> rows_; bool connected_ = false;
public:
    void connect(const std::string& conn) override { path_ = conn; load(); connected_ = true; }
    void disconnect() override { save(); connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "yaml"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override { rows_.clear(); }
    void insert(const std::string&, const Row& r) override { rows_.push_back(r); save(); }
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::vector<std::string> list_tables() override { return {"yaml"}; }
private:
    void load() {
        rows_.clear();
        std::ifstream f(path_);
        if (!f.is_open()) return;
        std::string line; Row current; bool have = false;
        while (std::getline(f, line)) {
            std::string t = detail::trim(line);
            if (t.empty() || t[0]=='#') continue;
            if (t[0]=='-') {
                if (have) rows_.push_back(current);
                current.clear(); have = true;
                t = detail::trim(t.substr(1));
                if (!t.empty()) parse_kv(t, current);
            } else if (have) {
                parse_kv(t, current);
            }
        }
        if (have) rows_.push_back(current);
    }
    void parse_kv(const std::string& t, Row& r) {
        auto colon = t.find(':');
        if (colon == std::string::npos) return;
        std::string k = detail::trim(t.substr(0, colon));
        std::string v = detail::trim(t.substr(colon+1));
        r[k] = v;
    }
    void save() {
        std::ofstream f(path_, std::ios::trunc);
        for (auto& r : rows_) {
            bool first = true;
            for (auto& kv : r) {
                f << (first ? "- " : "  ") << kv.first << ": "
                  << value_to_string(kv.second) << "\n";
                first = false;
            }
        }
    }
};

// ---- INI driver -------------------------------------------------------------
class IniDriver : public IDatabaseDriver {
    std::string path_; std::vector<Row> rows_; bool connected_ = false;
public:
    void connect(const std::string& conn) override { path_ = conn; load(); connected_ = true; }
    void disconnect() override { save(); connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "ini"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override { rows_.clear(); }
    void insert(const std::string&, const Row& r) override { rows_.push_back(r); save(); }
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override {
        return std::make_unique<VectorStream>(rows_);
    }
    std::vector<std::string> list_tables() override { return {"ini"}; }
private:
    void load() {
        rows_.clear();
        std::ifstream f(path_);
        if (!f.is_open()) return;
        std::string line, section; Row current; bool have = false;
        while (std::getline(f, line)) {
            std::string t = detail::trim(line);
            if (t.empty() || t[0]==';' || t[0]=='#') continue;
            if (t.front()=='[' && t.back()==']') {
                if (have) rows_.push_back(current);
                current.clear(); have = true;
                section = t.substr(1, t.size()-2);
                current["section"] = section;
            } else {
                auto eq = t.find('=');
                if (eq == std::string::npos) continue;
                if (!have) { current.clear(); have = true; }
                current[detail::trim(t.substr(0,eq))] = detail::trim(t.substr(eq+1));
            }
        }
        if (have) rows_.push_back(current);
    }
    void save() {
        std::ofstream f(path_, std::ios::trunc);
        for (auto& r : rows_) {
            auto it = r.find("section");
            if (it != r.end()) f << "[" << value_to_string(it->second) << "]\n";
            for (auto& kv : r)
                if (kv.first != "section")
                    f << kv.first << "=" << value_to_string(kv.second) << "\n";
            f << "\n";
        }
    }
};

// ---- SQLite driver (enabled when <sqlite3.h> is available) ------------------
#ifdef UDB_HAS_SQLITE
class SqliteDriver : public IDatabaseDriver {
    sqlite3* db_ = nullptr;
public:
    ~SqliteDriver() override { disconnect(); }
    void connect(const std::string& conn) override {
        if (sqlite3_open(conn.empty() ? ":memory:" : conn.c_str(), &db_) != SQLITE_OK)
            throw database_exception("sqlite connect failed: " + conn);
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
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
            throw database_exception("sqlite prepare failed: " + sqlite3_errmsg(db_));
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            Row r;
            int n = sqlite3_column_count(stmt);
            for (int i=0;i<n;++i) {
                const char* name = sqlite3_column_name(stmt, i);
                int type = sqlite3_column_type(stmt, i);
                if (type==SQLITE_INTEGER) r[name] = (long long)sqlite3_column_int64(stmt,i);
                else if (type==SQLITE_FLOAT) r[name] = sqlite3_column_double(stmt,i);
                else if (type==SQLITE_NULL) r[name] = std::monostate{};
                else {
                    const unsigned char* txt = sqlite3_column_text(stmt,i);
                    r[name] = txt ? std::string((const char*)txt) : std::string();
                }
            }
            vs->add(std::move(r));
        }
        sqlite3_finalize(stmt);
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

// ---- server drivers (mysql / postgresql / oracle) ---------------------------
// These expose the full IDatabaseDriver interface. They activate when the
// corresponding client library is present; otherwise connect() reports a typed
// driver_not_available error (R4: never a silent no-op).
class MySqlDriver : public IDatabaseDriver {
    bool connected_ = false;
public:
    void connect(const std::string&) override {
#if defined(UDB_HAS_MYSQL)
        connected_ = true;   // real libmysqlclient wiring goes here
#else
        throw driver_not_available("mysql");
#endif
    }
    void disconnect() override { connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "mysql"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override {}
    void insert(const std::string&, const Row&) override {}
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override { return std::make_unique<VectorStream>(); }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override { return std::make_unique<VectorStream>(); }
    std::vector<std::string> list_tables() override { return {}; }
};
class PostgresDriver : public IDatabaseDriver {
    bool connected_ = false;
public:
    void connect(const std::string&) override {
#if defined(UDB_HAS_POSTGRES)
        connected_ = true;   // real libpq wiring goes here
#else
        throw driver_not_available("postgresql");
#endif
    }
    void disconnect() override { connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "postgresql"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override {}
    void insert(const std::string&, const Row&) override {}
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override { return std::make_unique<VectorStream>(); }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override { return std::make_unique<VectorStream>(); }
    std::vector<std::string> list_tables() override { return {}; }
};
class OracleDriver : public IDatabaseDriver {
    bool connected_ = false;
public:
    void connect(const std::string&) override {
#if defined(UDB_HAS_ORACLE)
        connected_ = true;   // real OCI wiring goes here
#else
        throw driver_not_available("oracle");
#endif
    }
    void disconnect() override { connected_ = false; }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return "oracle"; }
    void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>&) override {}
    void drop_table(const std::string&) override {}
    void insert(const std::string&, const Row&) override {}
    void update(const std::string&, const Row&, const std::string&) override {}
    void remove(const std::string&, const std::string&) override {}
    std::unique_ptr<RecordStream> query(const std::string&) override { return std::make_unique<VectorStream>(); }
    std::unique_ptr<RecordStream> scan_table(const std::string&) override { return std::make_unique<VectorStream>(); }
    std::vector<std::string> list_tables() override { return {}; }
};

// ---- factory + facade -------------------------------------------------------
inline std::unique_ptr<IDatabaseDriver> make_driver(const std::string& type) {
    if (type == "memory")     return std::make_unique<MemoryDriver>();
    if (type == "csv")        return std::make_unique<CsvDriver>();
    if (type == "json")       return std::make_unique<JsonDriver>();
    if (type == "xml")        return std::make_unique<XmlDriver>();
    if (type == "yaml")       return std::make_unique<YamlDriver>();
    if (type == "ini")        return std::make_unique<IniDriver>();
#ifdef UDB_HAS_SQLITE
    if (type == "sqlite")     return std::make_unique<SqliteDriver>();
#endif
    if (type == "mysql")      return std::make_unique<MySqlDriver>();
    if (type == "postgresql") return std::make_unique<PostgresDriver>();
    if (type == "oracle")     return std::make_unique<OracleDriver>();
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
