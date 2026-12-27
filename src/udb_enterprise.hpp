// udb_enterprise.hpp -- Enterprise database drivers for universal_db.hpp.
//
//   PostgresDriver   libpq            (postgresql, postgres)
//   MySqlDriver      libmysqlclient / MariaDB Connector/C   (mysql, mariadb)
//   OdbcDriver       any ODBC driver: SQL Server, Oracle, DB2, ...   (odbc, sqlserver, mssql, oracle, db2)
//
// Included by universal_db.hpp (it needs the driver interface defined there); do not include it alone.
//
// Each driver is compiled in only when its client headers are found (or forced off with
// UDB_NO_POSTGRES / UDB_NO_MYSQL / UDB_NO_ODBC). Without it, make_driver() throws
// driver_not_available("<name>") when that driver is asked for.
//
// What every driver provides
//   * query(sql)                         one statement, all result sets (the first is returned)
//   * query_bound(parts, values)         parameters bound by the server API (PostgreSQL $n, ODBC ?)
//                                        or escaped by the client library (MySQL); never concatenated raw
//   * call_procedure(name, args, opts)   stored procedures / functions: IN, OUT and INOUT arguments,
//                                        multiple result sets, return values (ODBC)
//
// Connection strings
//   postgresql   libpq: "host=db port=5432 dbname=erp user=app password=... sslmode=require"
//                or a URI "postgresql://user:pw@host/db"
//   mysql        "host=db;port=3306;dbname=erp;user=app;password=...;charset=utf8mb4;ssl_ca=/path/ca.pem"
//                or "mysql://user:pw@host:3306/db"
//   odbc family  an ODBC connection string, e.g.
//                "Driver={ODBC Driver 18 for SQL Server};Server=db;Database=erp;UID=app;PWD=...;Encrypt=yes"
//                "Driver={Oracle 19 ODBC driver};DBQ=//db:1521/ERP;UID=app;PWD=..."   or  "DSN=erp;UID=..;PWD=.."
//
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif

// (all names below live in namespace udb; this file is textually included inside it)

// ---- helpers shared by the enterprise drivers ----------------------------------------------
inline Value typed_output(const std::string& text, const std::string& type) {
    if (type == "integer") { char* e = nullptr; errno = 0; long long v = std::strtoll(text.c_str(), &e, 10);
        if (e != text.c_str() && !*e && errno != ERANGE) return v; return text; }
    if (type == "number")  { char* e = nullptr; double d = std::strtod(text.c_str(), &e); if (e != text.c_str() && !*e) return d; return text; }
    if (type == "boolean") { std::string t = text; for (auto& c : t) c = (char)std::tolower((unsigned char)c);
        if (t == "t" || t == "true" || t == "1" || t == "y" || t == "yes") return true;
        if (t == "f" || t == "false" || t == "0" || t == "n" || t == "no") return false; return text; }
    return text;
}
inline std::string ident_checked(const std::string& name) {    // schema.object, plain identifiers only
    static const char* ok = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$.";
    if (name.empty() || name.find_first_not_of(ok) != std::string::npos || name.front() == '.' || name.back() == '.' || name.find("..") != std::string::npos)
        throw database_exception("invalid procedure name: " + name);
    return name;
}
inline std::string quote_ident(const std::string& n, char open = '"', char close = '"') {
    std::string o(1, open); for (char c : n) { if (c == close) o += c; o += c; } return o + close;
}
inline std::string trim_nl(std::string s) { while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back(); return s; }
inline std::map<std::string, std::string> parse_kv(const std::string& conn) {   // "a=b;c=d" or "a=b c=d"
    std::map<std::string, std::string> kv; size_t i = 0, n = conn.size();
    while (i < n) {
        while (i < n && (std::isspace((unsigned char)conn[i]) || conn[i] == ';')) ++i;
        size_t k = i; while (i < n && conn[i] != '=' && conn[i] != ';') ++i;
        if (i >= n || conn[i] != '=') break;
        std::string key = conn.substr(k, i - k); while (!key.empty() && std::isspace((unsigned char)key.back())) key.pop_back();
        for (auto& c : key) c = (char)std::tolower((unsigned char)c);
        ++i; std::string val;
        if (i < n && (conn[i] == '\'' || conn[i] == '"')) { char q = conn[i++]; while (i < n && conn[i] != q) val += conn[i++]; if (i < n) ++i; }
        else { while (i < n && conn[i] != ';' && !(std::isspace((unsigned char)conn[i]) && conn.find('=', i) != std::string::npos && conn.find(';', i) == std::string::npos)) val += conn[i++]; }
        kv[key] = val;
    }
    return kv;
}

// =====================================================================================================
//  PostgreSQL (libpq)
// =====================================================================================================
#ifdef UDB_HAS_POSTGRES
class PostgresDriver : public IDatabaseDriver {
    PGconn* c_ = nullptr; std::string kind_;
    [[noreturn]] void fail(const std::string& what, PGresult* r = nullptr) {
        std::string m = r ? PQresultErrorMessage(r) : (c_ ? PQerrorMessage(c_) : "no connection");
        const char* st = r ? PQresultErrorField(r, PG_DIAG_SQLSTATE) : nullptr;
        std::string state = st ? std::string(" [SQLSTATE ") + st + "]" : "";
        if (r) PQclear(r);
        m = trim_nl(m); if (m.rfind("ERROR:  ", 0) == 0) m.erase(0, 8);
        throw database_exception(what + ": " + m + state);
    }
    static Value cell(PGresult* r, int row, int col) {
        if (PQgetisnull(r, row, col)) return std::monostate{};
        const char* s = PQgetvalue(r, row, col);
        switch (PQftype(r, col)) {
            case 21: case 23: case 20: return (long long)std::strtoll(s, nullptr, 10);     // int2 int4 int8
            case 700: case 701:        return std::strtod(s, nullptr);                      // float4 float8
            case 16:                   return s[0] == 't';                                  // bool
            default:                   return std::string(s, (size_t)PQgetlength(r, row, col));
        }
    }
    static std::vector<Row> rows_of(PGresult* r) {
        std::vector<Row> out; int n = PQntuples(r), m = PQnfields(r);
        for (int i = 0; i < n; ++i) { Row row; for (int j = 0; j < m; ++j) row[PQfname(r, j)] = cell(r, i, j); out.push_back(std::move(row)); }
        return out;
    }
    PGresult* exec(const std::string& sql, const std::vector<Value>& vals, const std::vector<bool>* is_null_literal = nullptr) {
        (void)is_null_literal;
        if (!c_) throw database_exception("postgresql: not connected");
        std::vector<std::string> text(vals.size()); std::vector<const char*> p(vals.size());
        for (size_t i = 0; i < vals.size(); ++i) {
            const Value& v = vals[i];
            if (std::holds_alternative<std::monostate>(v)) p[i] = nullptr;
            else {
                if (std::holds_alternative<bool>(v)) text[i] = std::get<bool>(v) ? "true" : "false";
                else if (std::holds_alternative<std::vector<std::uint8_t>>(v)) throw database_exception("postgresql: binary parameters are not supported");
                else text[i] = value_to_string(v);
                if (text[i].find('\0') != std::string::npos) throw database_exception("NUL byte in SQL value");
                p[i] = text[i].c_str();
            }
        }
        PGresult* r = PQexecParams(c_, sql.c_str(), (int)vals.size(), nullptr, p.data(), nullptr, nullptr, 0);
        ExecStatusType st = PQresultStatus(r);
        if (st != PGRES_TUPLES_OK && st != PGRES_COMMAND_OK) fail("postgresql query failed", r);
        return r;
    }
    std::unique_ptr<RecordStream> stream_of(PGresult* r) { auto rows = rows_of(r); PQclear(r); return std::make_unique<VectorStream>(std::move(rows)); }
public:
    explicit PostgresDriver(std::string kind = "postgresql") : kind_(std::move(kind)) {}
    ~PostgresDriver() override { disconnect(); }
    void connect(const std::string& conn) override {
        disconnect();
        c_ = PQconnectdb(conn.c_str());
        if (!c_ || PQstatus(c_) != CONNECTION_OK) { std::string m = c_ ? trim_nl(PQerrorMessage(c_)) : "out of memory"; disconnect(); throw database_exception("postgresql connect failed: " + m); }
        PQsetClientEncoding(c_, "UTF8");
        PQsetNoticeProcessor(c_, [](void*, const char*) {}, nullptr);
    }
    void disconnect() override { if (c_) { PQfinish(c_); c_ = nullptr; } }
    bool is_connected() const override { return c_ && PQstatus(c_) == CONNECTION_OK; }
    std::string kind() const override { return kind_; }

    void create_table(const std::string& t, const std::vector<std::pair<std::string, std::string>>& cols) override {
        std::string sql = "CREATE TABLE IF NOT EXISTS " + quote_ident(t) + " ("; bool first = true;
        for (auto& c : cols) { sql += (first ? "" : ", ") + quote_ident(c.first) + " " + c.second; first = false; }
        PQclear(exec(sql + ")", {}));
    }
    void drop_table(const std::string& t) override { PQclear(exec("DROP TABLE IF EXISTS " + quote_ident(t), {})); }
    void insert(const std::string& t, const Row& row) override {
        std::map<std::string, Value> o(row.begin(), row.end()); std::string cols, ph; std::vector<Value> vals; int i = 0;
        for (auto& kv : o) {
            std::string sep = i ? ", " : ""; ++i;
            cols += sep + quote_ident(kv.first); ph += sep + "$" + std::to_string(i); vals.push_back(kv.second);
        }
        PQclear(exec("INSERT INTO " + quote_ident(t) + " (" + cols + ") VALUES (" + ph + ")", vals));
    }
    void update(const std::string& t, const Row& set, const std::string& where) override {
        std::map<std::string, Value> o(set.begin(), set.end()); std::string sql = "UPDATE " + quote_ident(t) + " SET "; std::vector<Value> vals; int i = 0;
        for (auto& kv : o) {
            std::string sep = i ? ", " : ""; ++i;
            sql += sep + quote_ident(kv.first) + " = $" + std::to_string(i); vals.push_back(kv.second);
        }
        if (!where.empty()) sql += " WHERE " + where;
        PQclear(exec(sql, vals));
    }
    void remove(const std::string& t, const std::string& where) override { PQclear(exec("DELETE FROM " + quote_ident(t) + (where.empty() ? "" : " WHERE " + where), {})); }
    std::unique_ptr<RecordStream> query(const std::string& sql) override { return stream_of(exec(sql, {})); }
    std::unique_ptr<RecordStream> query_bound(const std::vector<std::string>& parts, const std::vector<Value>& values) override {
        std::string sql = parts.at(0);
        for (size_t i = 0; i < values.size(); ++i) sql += "$" + std::to_string(i + 1) + parts.at(i + 1);
        return stream_of(exec(sql, values));
    }
    std::unique_ptr<RecordStream> scan_table(const std::string& t) override { return stream_of(exec("SELECT * FROM " + quote_ident(t), {})); }
    std::vector<std::string> list_tables() override {
        std::vector<std::string> out; PGresult* r = exec("SELECT table_name FROM information_schema.tables WHERE table_schema = current_schema() ORDER BY 1", {});
        for (int i = 0; i < PQntuples(r); ++i) out.push_back(PQgetvalue(r, i, 0)); PQclear(r); return out;
    }
    // kind "function" (default): SELECT * FROM fn(...)     -- result rows; OUT columns come back as columns
    // kind "procedure":          CALL proc(...)           -- OUT/INOUT values come back as one row
    ProcResult call_procedure(const std::string& name, std::vector<ProcArg>& args, const ProcOptions& opt) override {
        if (opt.want_return) throw database_exception("postgresql: a return value is the function's result set; use kind: function");
        std::string call = ident_checked(name), list; std::vector<Value> vals; int n = 0; bool proc = opt.kind == "procedure";
        std::vector<std::string> out_names;
        for (auto& a : args) {
            if (!list.empty()) list += ", ";
            if (a.dir == ProcArg::Out) {
                if (proc) list += "NULL";                       // arguments for OUT parameters are not evaluated by CALL
                out_names.push_back(a.name); continue;          // functions do not take OUT parameters as arguments
            }
            list += "$" + std::to_string(++n); vals.push_back(a.value);
            if (a.dir == ProcArg::InOut) out_names.push_back(a.name);
        }
        if (!proc && list.size() >= 2 && list.compare(list.size() - 2, 2, ", ") == 0) list.resize(list.size() - 2);
        std::string sql = proc ? "CALL " + call + "(" + list + ")" : "SELECT * FROM " + call + "(" + list + ")";
        PGresult* r = exec(sql, vals); ProcResult res;
        std::vector<Row> rows = rows_of(r); PQclear(r);
        // OUT/INOUT values: the first row's columns named after the arguments
        if (!rows.empty()) for (auto& a : args) if (a.dir != ProcArg::In) {
            auto it = rows[0].find(a.name);
            if (it != rows[0].end()) res.outputs[a.name] = std::holds_alternative<std::string>(it->second) ? typed_output(std::get<std::string>(it->second), a.type) : it->second;
        }
        if (!proc) res.sets.push_back(std::move(rows));
        return res;
    }
};
#endif // UDB_HAS_POSTGRES

// =====================================================================================================
//  MySQL / MariaDB
// =====================================================================================================
#ifdef UDB_HAS_MYSQL
class MySqlDriver : public IDatabaseDriver {
    MYSQL* m_ = nullptr; std::string kind_;
    [[noreturn]] void fail(const std::string& what) {
        std::string state = m_ && mysql_sqlstate(m_) ? std::string(" [SQLSTATE ") + mysql_sqlstate(m_) + "]" : "";
        throw database_exception(what + ": " + (m_ ? mysql_error(m_) : "no connection") + state);
    }
    std::string esc(const std::string& s) {
        std::string out(s.size() * 2 + 1, '\0');
        unsigned long n = mysql_real_escape_string(m_, &out[0], s.data(), (unsigned long)s.size()); out.resize(n); return out;
    }
    std::string literal(const Value& v) {
        if (std::holds_alternative<std::monostate>(v)) return "NULL";
        if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "1" : "0";
        if (std::holds_alternative<int>(v) || std::holds_alternative<long long>(v)) return value_to_string(v);
        if (std::holds_alternative<double>(v)) { double d = std::get<double>(v); if (!std::isfinite(d)) throw database_exception("non-finite SQL number"); return entityeditor::fmt_double(d); }
        if (std::holds_alternative<std::vector<std::uint8_t>>(v)) throw database_exception("mysql: binary parameters are not supported");
        const std::string& s = std::get<std::string>(v);
        if (s.find('\0') != std::string::npos) throw database_exception("NUL byte in SQL value");
        return "'" + esc(s) + "'";
    }
    static Value cell(MYSQL_FIELD* f, const char* data, unsigned long len) {
        if (!data) return std::monostate{};
        switch (f->type) {
            case MYSQL_TYPE_TINY: case MYSQL_TYPE_SHORT: case MYSQL_TYPE_LONG: case MYSQL_TYPE_INT24: case MYSQL_TYPE_LONGLONG: case MYSQL_TYPE_YEAR:
                return (long long)std::strtoll(data, nullptr, 10);
            case MYSQL_TYPE_FLOAT: case MYSQL_TYPE_DOUBLE: return std::strtod(data, nullptr);
            case MYSQL_TYPE_TINY_BLOB: case MYSQL_TYPE_MEDIUM_BLOB: case MYSQL_TYPE_LONG_BLOB: case MYSQL_TYPE_BLOB:
                if (f->charsetnr == 63) return std::vector<std::uint8_t>(data, data + len);
                return std::string(data, len);
            default: return std::string(data, len);       // DECIMAL/NEWDECIMAL, dates, strings: kept as text
        }
    }
    std::vector<std::vector<Row>> run(const std::string& sql) {
        if (!m_) throw database_exception("mysql: not connected");
        if (mysql_real_query(m_, sql.data(), (unsigned long)sql.size())) fail("mysql query failed");
        std::vector<std::vector<Row>> sets;
        for (;;) {
            if (MYSQL_RES* res = mysql_store_result(m_)) {
                unsigned n = mysql_num_fields(res); MYSQL_FIELD* f = mysql_fetch_fields(res); std::vector<Row> rows; MYSQL_ROW r;
                while ((r = mysql_fetch_row(res))) { unsigned long* len = mysql_fetch_lengths(res); Row row; for (unsigned j = 0; j < n; ++j) row[f[j].name] = cell(&f[j], r[j], len[j]); rows.push_back(std::move(row)); }
                mysql_free_result(res); sets.push_back(std::move(rows));
            } else if (mysql_field_count(m_) != 0) fail("mysql fetching results failed");
            int rc = mysql_next_result(m_);
            if (rc == 0) continue; if (rc == -1) break; fail("mysql next result failed");
        }
        return sets;
    }
    std::unique_ptr<RecordStream> first_set(std::vector<std::vector<Row>> sets) {
        return std::make_unique<VectorStream>(sets.empty() ? std::vector<Row>{} : std::move(sets[0]));
    }
public:
    explicit MySqlDriver(std::string kind = "mysql") : kind_(std::move(kind)) {}
    ~MySqlDriver() override { disconnect(); }
    bool backslash_escapes() const override { return true; }
    void connect(const std::string& conn) override {
        disconnect();
        std::map<std::string, std::string> kv;
        if (conn.rfind("mysql://", 0) == 0 || conn.rfind("mariadb://", 0) == 0) {      // mysql://user:pw@host:port/db
            std::string r = conn.substr(conn.find("://") + 3); auto slash = r.find('/'); std::string auth = r.substr(0, slash), db = slash == std::string::npos ? "" : r.substr(slash + 1);
            auto at = auth.rfind('@'); std::string cred = at == std::string::npos ? "" : auth.substr(0, at), hp = at == std::string::npos ? auth : auth.substr(at + 1);
            auto colon = cred.find(':'); kv["user"] = cred.substr(0, colon); if (colon != std::string::npos) kv["password"] = cred.substr(colon + 1);
            auto pc = hp.find(':'); kv["host"] = hp.substr(0, pc); if (pc != std::string::npos) kv["port"] = hp.substr(pc + 1); kv["dbname"] = db;
        } else kv = parse_kv(conn);
        auto get = [&](std::initializer_list<const char*> names) -> std::string { for (auto n : names) { auto it = kv.find(n); if (it != kv.end()) return it->second; } return ""; };
        m_ = mysql_init(nullptr); if (!m_) throw database_exception("mysql: out of memory");
        std::string cs = get({"charset"}); if (cs.empty()) cs = "utf8mb4";
        mysql_options(m_, MYSQL_SET_CHARSET_NAME, cs.c_str());
        std::string ca = get({"ssl_ca"}), cert = get({"ssl_cert"}), key = get({"ssl_key"});
        if (!ca.empty() || !cert.empty() || !key.empty()) mysql_ssl_set(m_, key.empty() ? nullptr : key.c_str(), cert.empty() ? nullptr : cert.c_str(), ca.empty() ? nullptr : ca.c_str(), nullptr, nullptr);
        std::string host = get({"host", "server"}), user = get({"user", "uid"}), pw = get({"password", "pwd", "pass"}), db = get({"dbname", "database", "db"}), sock = get({"socket"}), port = get({"port"});
        if (!mysql_real_connect(m_, host.empty() ? nullptr : host.c_str(), user.empty() ? nullptr : user.c_str(), pw.empty() ? nullptr : pw.c_str(),
                                db.empty() ? nullptr : db.c_str(), port.empty() ? 0 : (unsigned)std::atoi(port.c_str()), sock.empty() ? nullptr : sock.c_str(), CLIENT_MULTI_RESULTS)) {
            std::string e = mysql_error(m_); disconnect(); throw database_exception("mysql connect failed: " + e);
        }
    }
    void disconnect() override { if (m_) { mysql_close(m_); m_ = nullptr; } }
    bool is_connected() const override { return m_ != nullptr; }
    std::string kind() const override { return kind_; }

    void create_table(const std::string& t, const std::vector<std::pair<std::string, std::string>>& cols) override {
        std::string sql = "CREATE TABLE IF NOT EXISTS " + quote_ident(t, '`', '`') + " ("; bool first = true;
        for (auto& c : cols) { sql += (first ? "" : ", ") + quote_ident(c.first, '`', '`') + " " + c.second; first = false; }
        run(sql + ")");
    }
    void drop_table(const std::string& t) override { run("DROP TABLE IF EXISTS " + quote_ident(t, '`', '`')); }
    void insert(const std::string& t, const Row& row) override {
        std::map<std::string, Value> o(row.begin(), row.end()); std::string cols, vals; int i = 0;
        for (auto& kv : o) { cols += (i ? ", " : "") + quote_ident(kv.first, '`', '`'); vals += (i++ ? ", " : "") + literal(kv.second); }
        run("INSERT INTO " + quote_ident(t, '`', '`') + " (" + cols + ") VALUES (" + vals + ")");
    }
    void update(const std::string& t, const Row& set, const std::string& where) override {
        std::map<std::string, Value> o(set.begin(), set.end()); std::string sql = "UPDATE " + quote_ident(t, '`', '`') + " SET "; int i = 0;
        for (auto& kv : o) sql += (i++ ? ", " : "") + quote_ident(kv.first, '`', '`') + " = " + literal(kv.second);
        if (!where.empty()) sql += " WHERE " + where;
        run(sql);
    }
    void remove(const std::string& t, const std::string& where) override { run("DELETE FROM " + quote_ident(t, '`', '`') + (where.empty() ? "" : " WHERE " + where)); }
    std::unique_ptr<RecordStream> query(const std::string& sql) override { return first_set(run(sql)); }
    std::unique_ptr<RecordStream> query_bound(const std::vector<std::string>& parts, const std::vector<Value>& values) override {
        std::string sql = parts.at(0); for (size_t i = 0; i < values.size(); ++i) sql += literal(values[i]) + parts.at(i + 1);
        return first_set(run(sql));
    }
    std::unique_ptr<RecordStream> scan_table(const std::string& t) override { return first_set(run("SELECT * FROM " + quote_ident(t, '`', '`'))); }
    std::vector<std::string> list_tables() override {
        std::vector<std::string> out; auto sets = run("SELECT table_name AS n FROM information_schema.tables WHERE table_schema = DATABASE() ORDER BY 1");
        if (!sets.empty()) for (auto& r : sets[0]) out.push_back(value_to_string(r.begin()->second)); return out;
    }
    // kind "procedure" (default): CALL p(...)  -- IN as literals, OUT/INOUT through session variables
    // kind "function":            SELECT f(...) AS return_value
    ProcResult call_procedure(const std::string& name, std::vector<ProcArg>& args, const ProcOptions& opt) override {
        if (opt.want_return) throw database_exception("mysql: stored procedures have no return value (use an OUT parameter, or kind: function)");
        std::string nm = ident_checked(name), list; ProcResult res; int k = 0; std::vector<std::pair<std::string, const ProcArg*>> outs;
        for (auto& a : args) {
            if (!list.empty()) list += ", ";
            if (opt.kind == "function") { if (a.dir != ProcArg::In) throw database_exception("mysql: functions take IN arguments only"); list += literal(a.value); continue; }
            if (a.dir == ProcArg::In) { list += literal(a.value); continue; }
            std::string var = "@_udb_" + std::to_string(++k);
            run("SET " + var + " = " + (a.dir == ProcArg::InOut ? literal(a.value) : std::string("NULL")));
            list += var; outs.emplace_back(var, &a);
        }
        if (opt.kind == "function") { auto sets = run("SELECT " + nm + "(" + list + ") AS return_value"); res.sets = std::move(sets); return res; }
        res.sets = run("CALL " + nm + "(" + list + ")");
        if (!outs.empty()) {
            std::string sel = "SELECT "; for (size_t i = 0; i < outs.size(); ++i) sel += (i ? ", " : "") + outs[i].first + " AS " + quote_ident("o" + std::to_string(i), '`', '`');
            auto sets = run(sel);
            if (!sets.empty() && !sets[0].empty()) for (size_t i = 0; i < outs.size(); ++i) {
                const Value& v = sets[0][0]["o" + std::to_string(i)];
                res.outputs[outs[i].second->name] = std::holds_alternative<std::string>(v) ? typed_output(std::get<std::string>(v), outs[i].second->type) : v;
            }
        }
        return res;
    }
};
#endif // UDB_HAS_MYSQL

// =====================================================================================================
//  ODBC (SQL Server, Oracle, DB2, Sybase, Teradata, ... through the vendor's ODBC driver)
// =====================================================================================================
#ifdef UDB_HAS_ODBC
class OdbcDriver : public IDatabaseDriver {
    SQLHENV env_ = SQL_NULL_HENV; SQLHDBC dbc_ = SQL_NULL_HDBC; std::string kind_; bool connected_ = false;
    static std::string diag(SQLSMALLINT type, SQLHANDLE h) {
        std::string out;
        for (SQLSMALLINT i = 1;; ++i) {
            SQLCHAR state[8] = {0}, msg[1024] = {0}; SQLINTEGER native = 0; SQLSMALLINT len = 0;
            if (!SQL_SUCCEEDED(SQLGetDiagRec(type, h, i, state, &native, msg, (SQLSMALLINT)sizeof msg, &len))) break;
            out += (out.empty() ? "" : "; ") + trim_nl(std::string((char*)msg)) + " [SQLSTATE " + (char*)state + "]";
        }
        return out.empty() ? "unknown ODBC error" : out;
    }
    [[noreturn]] static void fail(const std::string& what, SQLSMALLINT type, SQLHANDLE h) { throw database_exception(what + ": " + diag(type, h)); }
    struct Stmt {
        SQLHSTMT h = SQL_NULL_HSTMT;
        explicit Stmt(SQLHDBC d) { if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, d, &h))) throw database_exception("odbc: cannot allocate a statement"); }
        ~Stmt() { if (h) SQLFreeHandle(SQL_HANDLE_STMT, h); }
        Stmt(const Stmt&) = delete; Stmt& operator=(const Stmt&) = delete;
    };
    struct Param { SQLSMALLINT ctype = SQL_C_CHAR, sqltype = SQL_VARCHAR; SQLULEN colsize = 1; std::vector<char> buf; SQLLEN ind = 0; SQLSMALLINT io = SQL_PARAM_INPUT; };
    static std::unique_ptr<Param> make_in(const Value& v) {
        auto p = std::make_unique<Param>();
        if (std::holds_alternative<std::monostate>(v)) { p->buf.assign(1, 0); p->ind = SQL_NULL_DATA; }
        else if (std::holds_alternative<bool>(v)) { p->ctype = SQL_C_BIT; p->sqltype = SQL_BIT; p->buf.assign(1, std::get<bool>(v) ? 1 : 0); }
        else if (std::holds_alternative<int>(v) || std::holds_alternative<long long>(v)) { long long x = value_to_int(v); p->ctype = SQL_C_SBIGINT; p->sqltype = SQL_BIGINT; p->buf.resize(sizeof x); std::memcpy(p->buf.data(), &x, sizeof x); }
        else if (std::holds_alternative<double>(v)) { double x = std::get<double>(v); if (!std::isfinite(x)) throw database_exception("non-finite SQL number"); p->ctype = SQL_C_DOUBLE; p->sqltype = SQL_DOUBLE; p->colsize = 15; p->buf.resize(sizeof x); std::memcpy(p->buf.data(), &x, sizeof x); }
        else if (std::holds_alternative<std::vector<std::uint8_t>>(v)) { auto& b = std::get<std::vector<std::uint8_t>>(v); p->ctype = SQL_C_BINARY; p->sqltype = SQL_VARBINARY; p->buf.assign(b.begin(), b.end()); if (p->buf.empty()) p->buf.assign(1, 0); p->colsize = b.size() ? b.size() : 1; p->ind = (SQLLEN)b.size(); }
        else { const std::string& s = std::get<std::string>(v); if (s.find('\0') != std::string::npos) throw database_exception("NUL byte in SQL value");
            p->buf.assign(s.begin(), s.end()); p->buf.push_back(0); p->colsize = s.empty() ? 1 : s.size(); p->sqltype = s.size() > 4000 ? SQL_LONGVARCHAR : SQL_VARCHAR; p->ind = (SQLLEN)s.size(); }
        return p;
    }
    static std::unique_ptr<Param> make_out(const ProcArg& a) {
        std::unique_ptr<Param> p = a.dir == ProcArg::InOut ? make_in(a.value) : std::make_unique<Param>();
        p->io = a.dir == ProcArg::InOut ? SQL_PARAM_INPUT_OUTPUT : SQL_PARAM_OUTPUT;
        if (a.type == "integer") { p->ctype = SQL_C_SBIGINT; p->sqltype = SQL_BIGINT; p->buf.resize(sizeof(long long)); if (a.dir == ProcArg::InOut) { long long x = value_to_int(a.value); std::memcpy(p->buf.data(), &x, sizeof x); p->ind = 0; } }
        else if (a.type == "number") { p->ctype = SQL_C_DOUBLE; p->sqltype = SQL_DOUBLE; p->colsize = 15; p->buf.resize(sizeof(double)); if (a.dir == ProcArg::InOut) { double x = value_to_double(a.value); std::memcpy(p->buf.data(), &x, sizeof x); p->ind = 0; } }
        else if (a.type == "boolean") { p->ctype = SQL_C_BIT; p->sqltype = SQL_BIT; p->buf.assign(1, a.dir == ProcArg::InOut ? (value_to_int(a.value) ? 1 : 0) : 0); }
        else { size_t cap = (size_t)(a.size > 0 ? a.size : 4096); std::string init = a.dir == ProcArg::InOut ? value_to_string(a.value) : ""; p->ctype = SQL_C_CHAR; p->sqltype = SQL_VARCHAR; p->colsize = cap;
            p->buf.assign(cap + 1, 0); std::memcpy(p->buf.data(), init.data(), std::min(init.size(), cap)); p->ind = a.dir == ProcArg::InOut ? (SQLLEN)std::min(init.size(), cap) : 0; }
        return p;
    }
    static Value out_value(const Param& p, const std::string& type) {
        if (p.ind == SQL_NULL_DATA) return std::monostate{};
        if (type == "integer") { long long x; std::memcpy(&x, p.buf.data(), sizeof x); return x; }
        if (type == "number") { double x; std::memcpy(&x, p.buf.data(), sizeof x); return x; }
        if (type == "boolean") return p.buf[0] != 0;
        size_t n = p.ind >= 0 ? std::min((size_t)p.ind, p.buf.size() - 1) : std::strlen(p.buf.data());
        return std::string(p.buf.data(), n);
    }
    static void bind(SQLHSTMT h, int index, Param& p) {
        SQLLEN buflen = (SQLLEN)p.buf.size(); if (p.ctype == SQL_C_CHAR && p.io == SQL_PARAM_INPUT) buflen = (SQLLEN)p.buf.size();
        SQLRETURN rc = SQLBindParameter(h, (SQLUSMALLINT)index, p.io, p.ctype, p.sqltype, p.colsize, 0, p.buf.data(), buflen, &p.ind);
        if (!SQL_SUCCEEDED(rc)) fail("odbc bind parameter " + std::to_string(index) + " failed", SQL_HANDLE_STMT, h);
    }
    static void fetch_sets(SQLHSTMT h, std::vector<std::vector<Row>>& sets) {
        for (;;) {
            SQLSMALLINT ncols = 0; SQLNumResultCols(h, &ncols);
            if (ncols > 0) {
                std::vector<std::string> names((size_t)ncols); std::vector<SQLSMALLINT> types((size_t)ncols);
                for (SQLSMALLINT c = 1; c <= ncols; ++c) { SQLCHAR nm[256] = {0}; SQLSMALLINT nl = 0, dt = 0, dd = 0, nu = 0; SQLULEN cs = 0;
                    SQLDescribeCol(h, (SQLUSMALLINT)c, nm, (SQLSMALLINT)sizeof nm, &nl, &dt, &cs, &dd, &nu); names[(size_t)c - 1] = (char*)nm; types[(size_t)c - 1] = dt; }
                std::vector<Row> rows; SQLRETURN rc;
                while (SQL_SUCCEEDED(rc = SQLFetch(h))) {
                    Row row;
                    for (SQLSMALLINT c = 1; c <= ncols; ++c) {
                        SQLLEN ind = 0; SQLSMALLINT t = types[(size_t)c - 1]; Value v; const std::string& nm = names[(size_t)c - 1];
                        if (t == SQL_INTEGER || t == SQL_SMALLINT || t == SQL_TINYINT || t == SQL_BIGINT) { SQLBIGINT x = 0; SQLGetData(h, (SQLUSMALLINT)c, SQL_C_SBIGINT, &x, sizeof x, &ind); v = ind == SQL_NULL_DATA ? Value{std::monostate{}} : Value{(long long)x}; }
                        else if (t == SQL_REAL || t == SQL_FLOAT || t == SQL_DOUBLE) { double x = 0; SQLGetData(h, (SQLUSMALLINT)c, SQL_C_DOUBLE, &x, sizeof x, &ind); v = ind == SQL_NULL_DATA ? Value{std::monostate{}} : Value{x}; }
                        else if (t == SQL_BIT) { unsigned char x = 0; SQLGetData(h, (SQLUSMALLINT)c, SQL_C_BIT, &x, sizeof x, &ind); v = ind == SQL_NULL_DATA ? Value{std::monostate{}} : Value{x != 0}; }
                        else if (t == SQL_BINARY || t == SQL_VARBINARY || t == SQL_LONGVARBINARY) {
                            std::vector<std::uint8_t> bytes; char buf[4096]; bool null = false; SQLRETURN r2;
                            while ((r2 = SQLGetData(h, (SQLUSMALLINT)c, SQL_C_BINARY, buf, sizeof buf, &ind)) == SQL_SUCCESS || r2 == SQL_SUCCESS_WITH_INFO) {
                                if (ind == SQL_NULL_DATA) { null = true; break; } size_t got = (ind == SQL_NO_TOTAL || (size_t)ind > sizeof buf) ? sizeof buf : (size_t)ind; bytes.insert(bytes.end(), buf, buf + got); if (r2 == SQL_SUCCESS) break; }
                            v = null ? Value{std::monostate{}} : Value{bytes};
                        } else {
                            std::string text; char buf[4096]; bool null = false; SQLRETURN r2;
                            while ((r2 = SQLGetData(h, (SQLUSMALLINT)c, SQL_C_CHAR, buf, sizeof buf, &ind)) == SQL_SUCCESS || r2 == SQL_SUCCESS_WITH_INFO) {
                                if (ind == SQL_NULL_DATA) { null = true; break; }
                                size_t got = (ind == SQL_NO_TOTAL || (size_t)ind >= sizeof buf) ? sizeof buf - 1 : (size_t)ind; text.append(buf, got); if (r2 == SQL_SUCCESS) break; }
                            v = null ? Value{std::monostate{}} : Value{text};
                        }
                        row[nm] = std::move(v);
                    }
                    rows.push_back(std::move(row));
                }
                if (rc != SQL_NO_DATA) fail("odbc fetch failed", SQL_HANDLE_STMT, h);
                sets.push_back(std::move(rows));
            }
            SQLRETURN more = SQLMoreResults(h);
            if (more == SQL_NO_DATA) break;
            if (!SQL_SUCCEEDED(more)) fail("odbc next result failed", SQL_HANDLE_STMT, h);
        }
    }
    std::vector<std::vector<Row>> execute(const std::string& sql, std::vector<std::unique_ptr<Param>>& params, bool* done_out = nullptr) {
        (void)done_out;
        if (!connected_) throw database_exception("odbc: not connected");
        Stmt st(dbc_); std::vector<std::vector<Row>> sets;
        if (!SQL_SUCCEEDED(SQLPrepare(st.h, (SQLCHAR*)sql.c_str(), SQL_NTS))) fail("odbc prepare failed", SQL_HANDLE_STMT, st.h);
        for (size_t i = 0; i < params.size(); ++i) bind(st.h, (int)i + 1, *params[i]);
        SQLRETURN rc = SQLExecute(st.h);
        if (rc != SQL_NO_DATA && !SQL_SUCCEEDED(rc)) fail("odbc execute failed", SQL_HANDLE_STMT, st.h);
        if (rc != SQL_NO_DATA) fetch_sets(st.h, sets);
        last_ = std::move(params);                      // keep output buffers alive for call_procedure
        return sets;
    }
    std::vector<std::unique_ptr<Param>> last_;
    std::unique_ptr<RecordStream> first_set(std::vector<std::vector<Row>> sets) { return std::make_unique<VectorStream>(sets.empty() ? std::vector<Row>{} : std::move(sets[0])); }
public:
    explicit OdbcDriver(std::string kind = "odbc") : kind_(std::move(kind)) {}
    ~OdbcDriver() override { disconnect(); }
    void connect(const std::string& conn) override {
        disconnect();
        if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env_))) throw database_exception("odbc: cannot allocate an environment");
        SQLSetEnvAttr(env_, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
        SQLAllocHandle(SQL_HANDLE_DBC, env_, &dbc_);
        SQLCHAR out[1024]; SQLSMALLINT outlen = 0;
        SQLRETURN rc = SQLDriverConnect(dbc_, nullptr, (SQLCHAR*)conn.c_str(), SQL_NTS, out, (SQLSMALLINT)sizeof out, &outlen, SQL_DRIVER_NOPROMPT);
        if (!SQL_SUCCEEDED(rc)) { std::string m = diag(SQL_HANDLE_DBC, dbc_); disconnect(); throw database_exception(kind_ + " connect failed: " + m); }
        connected_ = true;
    }
    void disconnect() override {
        if (connected_) SQLDisconnect(dbc_);
        if (dbc_) { SQLFreeHandle(SQL_HANDLE_DBC, dbc_); dbc_ = SQL_NULL_HDBC; }
        if (env_) { SQLFreeHandle(SQL_HANDLE_ENV, env_); env_ = SQL_NULL_HENV; }
        connected_ = false;
    }
    bool is_connected() const override { return connected_; }
    std::string kind() const override { return kind_; }

    void create_table(const std::string& t, const std::vector<std::pair<std::string, std::string>>& cols) override {
        std::string sql = "CREATE TABLE " + quote_ident(t) + " ("; bool first = true;
        for (auto& c : cols) { sql += (first ? "" : ", ") + quote_ident(c.first) + " " + c.second; first = false; }
        std::vector<std::unique_ptr<Param>> none; execute(sql + ")", none);
    }
    void drop_table(const std::string& t) override { std::vector<std::unique_ptr<Param>> none; execute("DROP TABLE " + quote_ident(t), none); }
    void insert(const std::string& t, const Row& row) override {
        std::map<std::string, Value> o(row.begin(), row.end()); std::string cols, ph; std::vector<std::unique_ptr<Param>> ps; int i = 0;
        for (auto& kv : o) { cols += (i ? ", " : "") + quote_ident(kv.first); ph += (i ? ", ?" : "?"); ps.push_back(make_in(kv.second)); ++i; }
        execute("INSERT INTO " + quote_ident(t) + " (" + cols + ") VALUES (" + ph + ")", ps);
    }
    void update(const std::string& t, const Row& set, const std::string& where) override {
        std::map<std::string, Value> o(set.begin(), set.end()); std::string sql = "UPDATE " + quote_ident(t) + " SET "; std::vector<std::unique_ptr<Param>> ps; int i = 0;
        for (auto& kv : o) { sql += (i++ ? ", " : "") + quote_ident(kv.first) + " = ?"; ps.push_back(make_in(kv.second)); }
        if (!where.empty()) sql += " WHERE " + where;
        execute(sql, ps);
    }
    void remove(const std::string& t, const std::string& where) override { std::vector<std::unique_ptr<Param>> none; execute("DELETE FROM " + quote_ident(t) + (where.empty() ? "" : " WHERE " + where), none); }
    std::unique_ptr<RecordStream> query(const std::string& sql) override { std::vector<std::unique_ptr<Param>> none; return first_set(execute(sql, none)); }
    std::unique_ptr<RecordStream> query_bound(const std::vector<std::string>& parts, const std::vector<Value>& values) override {
        std::string sql = parts.at(0); std::vector<std::unique_ptr<Param>> ps;
        for (size_t i = 0; i < values.size(); ++i) { sql += "?" + parts.at(i + 1); ps.push_back(make_in(values[i])); }
        return first_set(execute(sql, ps));
    }
    std::unique_ptr<RecordStream> scan_table(const std::string& t) override { std::vector<std::unique_ptr<Param>> none; return first_set(execute("SELECT * FROM " + quote_ident(t), none)); }
    std::vector<std::string> list_tables() override {
        std::vector<std::string> out; Stmt st(dbc_); std::vector<std::vector<Row>> sets;
        if (!SQL_SUCCEEDED(SQLTables(st.h, nullptr, 0, nullptr, 0, nullptr, 0, (SQLCHAR*)"TABLE", SQL_NTS))) fail("odbc list tables failed", SQL_HANDLE_STMT, st.h);
        fetch_sets(st.h, sets); if (!sets.empty()) for (auto& r : sets[0]) { auto it = r.find("TABLE_NAME"); if (it != r.end()) out.push_back(value_to_string(it->second)); }
        return out;
    }
    // {call proc(?, ?)}  or  {? = call proc(?, ?)}  (opt.want_return); OUT/INOUT through bound parameters.
    ProcResult call_procedure(const std::string& name, std::vector<ProcArg>& args, const ProcOptions& opt) override {
        std::string nm = ident_checked(name), q; std::vector<std::unique_ptr<Param>> ps; ProcResult res; size_t ret_index = (size_t)-1;
        if (opt.want_return) { auto p = std::make_unique<Param>(); p->io = SQL_PARAM_OUTPUT; p->ctype = SQL_C_SBIGINT; p->sqltype = SQL_BIGINT; p->buf.resize(sizeof(long long)); ret_index = ps.size(); ps.push_back(std::move(p)); }
        std::vector<std::pair<size_t, const ProcArg*>> outs; std::string list;
        for (auto& a : args) {
            list += list.empty() ? "?" : ", ?";
            if (a.dir == ProcArg::In) ps.push_back(make_in(a.value)); else { outs.emplace_back(ps.size(), &a); ps.push_back(make_out(a)); }
        }
        q = std::string("{") + (opt.want_return ? "? = " : "") + "call " + nm + (list.empty() ? "" : "(" + list + ")") + "}";
        res.sets = execute(q, ps);          // ps moves into last_ (stable buffers), read below
        if (ret_index != (size_t)-1) res.outputs["return_value"] = out_value(*last_[ret_index], "integer");
        for (auto& o : outs) res.outputs[o.second->name] = out_value(*last_[o.first], o.second->type);
        last_.clear();
        return res;
    }
};
#endif // UDB_HAS_ODBC
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
