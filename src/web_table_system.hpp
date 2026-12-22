// webtable_system.hpp -- Text-based relational entities with visitor formatting,
// fuzzy text->ID resolution, and seamless two-way sync (text file <-> database).
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <stdexcept>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace webtable {
namespace fs = std::filesystem;

// ---- fields + visitor -------------------------------------------------------
struct FieldVisitor;
struct Field {
    std::string name;
    std::string textValue;                 // all data stored as text
    virtual ~Field() = default;
    virtual void accept(FieldVisitor& v) = 0;
};
struct TextField     : Field { void accept(FieldVisitor&) override; };
struct IntegerField  : Field { void accept(FieldVisitor&) override; };
struct UnsignedField : Field { void accept(FieldVisitor&) override; };
struct DecimalField  : Field {
    int precision = 2; std::string rounding = "Nearest";
    void accept(FieldVisitor&) override;
};
struct DateField    : Field { void accept(FieldVisitor&) override; };
struct TimeField    : Field { void accept(FieldVisitor&) override; };
struct PictureField : Field { void accept(FieldVisitor&) override; };

struct FieldVisitor {
    virtual ~FieldVisitor() = default;
    virtual void visit(TextField&)     = 0;
    virtual void visit(IntegerField&)  = 0;
    virtual void visit(UnsignedField&) = 0;
    virtual void visit(DecimalField&)  = 0;
    virtual void visit(DateField&)     = 0;
    virtual void visit(TimeField&)     = 0;
    virtual void visit(PictureField&)  = 0;
};
inline void TextField::accept(FieldVisitor& v)     { v.visit(*this); }
inline void IntegerField::accept(FieldVisitor& v)  { v.visit(*this); }
inline void UnsignedField::accept(FieldVisitor& v) { v.visit(*this); }
inline void DecimalField::accept(FieldVisitor& v)  { v.visit(*this); }
inline void DateField::accept(FieldVisitor& v)     { v.visit(*this); }
inline void TimeField::accept(FieldVisitor& v)     { v.visit(*this); }
inline void PictureField::accept(FieldVisitor& v)  { v.visit(*this); }

// An HTML formatter visitor (example of the Visitor pattern).
class HtmlFormatter : public FieldVisitor {
    std::ostringstream os_;
public:
    void visit(TextField& f)     override { os_ << "<span>" << f.textValue << "</span>"; }
    void visit(IntegerField& f)  override { os_ << "<span>" << f.textValue << "</span>"; }
    void visit(UnsignedField& f) override { os_ << "<span>" << f.textValue << "</span>"; }
    void visit(DecimalField& f)  override { os_ << "<span>" << f.textValue << "</span>"; }
    void visit(DateField& f)     override { os_ << "<span>" << f.textValue << "</span>"; }
    void visit(TimeField& f)     override { os_ << "<span>" << f.textValue << "</span>"; }
    void visit(PictureField& f)  override { os_ << "<img src='" << f.textValue << "'/>"; }
    std::string html() const { return os_.str(); }
    void clear() { os_.str(""); os_.clear(); }
};

// ---- column / relationship / record ----------------------------------------
struct ColumnDefinition {
    std::string name, type;
    int width = 0, precision = 0;
    std::string rounding;
    bool isKey = false;
};
struct Relationship {
    std::string column, targetTable, targetColumn;
    bool fuzzy = false;
};
struct Record {
    std::vector<Field*> fields;
    ~Record() { for (auto f : fields) delete f; }
    Field* get(const std::string& n) {
        for (auto f : fields) if (f->name == n) return f;
        return nullptr;
    }
};

// ---- table ------------------------------------------------------------------
class Table;
class TableManager {
    std::unordered_map<std::string, Table*> tables_;
public:
    void add(Table* t);
    Table* get(const std::string& name);
};

class Table {
public:
    explicit Table(TableManager* mgr = nullptr) : manager_(mgr) {}
    ~Table() { for (auto r : data_) delete r; }

    const std::string& name() const { return name_; }
    std::size_t count() const { return data_.size(); }

    // Load a WebTable text file (one table: Table / Separator / Columns / *** / data).
    // Returns false if the file cannot be opened. Malformed content throws
    // std::runtime_error naming the line; the table is left empty in that case.
    // Loading replaces any earlier contents. Data fields may be "quoted" (with ""
    // for a quote) and may then span lines. Comment lines start with '#'.
    bool load_file(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f.is_open()) return false;
        std::stringstream ss; ss << f.rdbuf();
        std::string text = ss.str();
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
        clear_state(); path_ = path;
        std::istringstream is(text);
        std::string line, acc; std::size_t no = 0, rec_start = 0;
        bool in_cols = false, in_data = false, open = false;
        try {
            while (std::getline(is, line)) {
                ++no;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (in_data) {
                    if (open) acc += "\n" + line; else { acc = line; rec_start = no; }
                    open = ends_in_quote(acc);
                    if (open) continue;
                    if (!acc.empty() && acc[0] != '#') parse_record(acc, rec_start);
                    continue;
                }
                std::string t = trim(line);
                if (t.empty()) continue;
                if (t[0] == '#') { header_comments_.push_back(t); continue; }
                if (in_cols && t != "***") { parse_column(t, no); continue; }
                if (t.rfind("Table", 0) == 0 && (t.size() == 5 || t[5] == ' ')) { name_ = trim(t.substr(5)); continue; }
                if (line.rfind("Separator ", 0) == 0) { parse_separator(line.substr(10), no); continue; }
                if (t == "Columns") { in_cols = true; continue; }
                if (t == "***") {
                    if (columns_.empty()) throw std::runtime_error("'***' before any column definition");
                    in_cols = false; in_data = true; continue;
                }
                if (in_cols) { parse_column(t, no); continue; }
                throw std::runtime_error("unexpected text before 'Columns': " + t.substr(0, 40));
            }
            if (open) throw std::runtime_error("unterminated quoted field starting at line " + std::to_string(rec_start));
        } catch (const std::runtime_error& e) {
            std::string m = e.what(); clear_state();
            if (m.find("line ") == std::string::npos) m = "line " + std::to_string(no) + ": " + m;
            throw std::runtime_error("webtable: " + path + ": " + m);
        }
        build_index();
        return true;
    }

    void add_relationship(const Relationship& r) { relationships_.push_back(r); }

    // Resolve relationship columns: replace text with the target table's key ID,
    // using exact or fuzzy (Levenshtein) matching.
    void process_relationships(TableManager& mgr) {
        for (auto rel : relationships_) {
            Table* target = mgr.get(rel.targetTable);
            if (!target) continue;
            for (auto rec : data_) {
                Field* f = rec->get(rel.column);
                if (!f) continue;
                // Already an ID? skip.
                if (target->has_key_value(f->textValue)) continue;
                std::string id = rel.fuzzy
                    ? target->fuzzy_match(rel.targetColumn, f->textValue)
                    : target->exact_match(rel.targetColumn, f->textValue);
                if (!id.empty()) f->textValue = id;
            }
        }
    }

    // Exact text -> key-ID lookup using the auto-generated index.
    std::string exact_match(const std::string& col, const std::string& text) {
        build_index();
        auto ci = index_.find(col);
        if (ci == index_.end()) return "";
        auto k = ci->second.find(text);
        return k == ci->second.end() ? "" : k->second;
    }
    // Fuzzy text -> key-ID lookup: the closest value by Levenshtein distance, ties
    // broken alphabetically. Values further away than max(1, len/3) edits do not match.
    std::string fuzzy_match(const std::string& col, const std::string& text) {
        build_index();
        auto ci = index_.find(col);
        if (ci == index_.end() || text.empty()) return "";
        auto exact = ci->second.find(text);
        if (exact != ci->second.end()) return exact->second;
        std::string best, best_text; int best_dist = INT_MAX;
        int limit = std::max<int>(1, (int)text.size() / 3);
        for (auto& kv : ci->second) {
            int d = levenshtein(text, kv.first);
            if (d <= limit && (d < best_dist || (d == best_dist && kv.first < best_text))) { best_dist = d; best = kv.second; best_text = kv.first; }
        }
        return best;
    }
    bool has_key_value(const std::string& v) {
        build_index();
        if (key_column_.empty()) return false;
        auto ci = index_.find(key_column_);
        return ci != index_.end() && ci->second.count(v);
    }

    // Iterate records (for output / visiting).
    void iterate(const std::function<void(Record&)>& cb) {
        for (auto r : data_) cb(*r);
    }
    std::vector<Record*> request(std::size_t start, std::size_t count) {
        std::vector<Record*> out;
        for (std::size_t i = start; i < data_.size() && i < start+count; ++i)
            out.push_back(data_[i]);
        return out;
    }

    // ---- two-way sync -------------------------------------------------------
    // Write current records back to the text file (db -> text).
    bool save_file() {
        if (path_.empty()) return false;
        std::ostringstream f;
        for (auto& c : header_comments_) f << c << "\n";
        if (!name_.empty()) f << "Table " << name_ << "\n";
        if (separator_ != ",") f << "Separator " << (separator_ == "\t" ? std::string("\\t") : separator_) << "\n";
        f << "Columns\n";
        for (auto& c : columns_) {
            f << c.name << " " << c.type;
            if (c.isKey) f << " Key";
            if (c.width) f << " Width=" << c.width;
            if (c.precision) f << " Precision=" << c.precision;
            if (!c.rounding.empty()) f << " Rounding=" << c.rounding;
            f << "\n";
        }
        f << "***\n";
        for (auto rec : data_) {
            for (std::size_t i = 0; i < rec->fields.size(); ++i) {
                if (i) f << separator_;
                f << quote(rec->fields[i]->textValue, i == 0, rec->fields.size() == 1);
            }
            f << "\n";
        }
        const std::string tmp = path_ + ".tmp";
        {
            std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
            if (!o.is_open()) return false;
            o << f.str(); o.close();
            if (!o) { std::error_code e; fs::remove(tmp, e); return false; }
        }
        std::error_code ec; fs::rename(tmp, path_, ec);
        if (ec) { fs::remove(tmp, ec); return false; }
        return true;
    }
    std::uint64_t file_signature() const {
        std::error_code ec;
        auto t = fs::last_write_time(path_, ec);
        if (ec) return 0;
        return (std::uint64_t)t.time_since_epoch().count();
    }

private:
    std::string trim(const std::string& s) {
        auto a = s.find_first_not_of(" \t\r\n"); if (a==std::string::npos) return "";
        auto b = s.find_last_not_of(" \t\r\n"); return s.substr(a, b-a+1);
    }
    void clear_state() {
        for (auto r : data_) delete r;
        data_.clear(); columns_.clear(); index_.clear(); header_comments_.clear();
        name_.clear(); key_column_.clear(); separator_ = ",";
    }
    void parse_separator(std::string v, std::size_t) {
        if (v == "\\t") v = "\t";
        if (v.empty() || v.find_first_of("\"\r\n") != std::string::npos)
            throw std::runtime_error("invalid Separator (use a non-empty text without quotes; \\t means tab)");
        separator_ = v;
    }
    // True if `s` ends inside a quoted field (same rules as split()).
    bool ends_in_quote(const std::string& s) {
        bool q = false, at_start = true;
        for (std::size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (q) { if (c == '"') { if (i + 1 < s.size() && s[i + 1] == '"') ++i; else q = false; } }
            else if (c == '"' && at_start) { q = true; at_start = false; }
            else if (s.compare(i, separator_.size(), separator_) == 0) { i += separator_.size() - 1; at_start = true; }
            else at_start = false;
        }
        return q;
    }
    // Split one logical record. A quote opens a quoted field only at the start of a
    // field; inside quotes "" is a literal quote.
    std::vector<std::string> split(const std::string& s) {
        std::vector<std::string> out; std::string cur; bool q = false, at_start = true;
        for (std::size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (q) {
                if (c == '"') { if (i + 1 < s.size() && s[i + 1] == '"') { cur += '"'; ++i; } else q = false; }
                else cur += c;
            } else if (c == '"' && at_start) { q = true; at_start = false; }
            else if (s.compare(i, separator_.size(), separator_) == 0) {
                out.push_back(cur); cur.clear(); i += separator_.size() - 1; at_start = true;
            } else { cur += c; at_start = false; }
        }
        out.push_back(cur);
        return out;
    }
    std::string quote(const std::string& s, bool first_field, bool only_field) {
        bool need = s.find(separator_) != std::string::npos || s.find_first_of("\"\r\n") != std::string::npos ||
                    (!s.empty() && (s.front() == ' ' || s.back() == ' ' || s.front() == '\t' || s.back() == '\t')) ||
                    (first_field && !s.empty() && s[0] == '#') || (only_field && s.empty());
        if (!need) return s;
        std::string out = "\"";
        for (char c : s) { if (c == '"') out += '"'; out += c; }
        return out + "\"";
    }
    void parse_column(const std::string& line, std::size_t) {
        std::istringstream ls(line);
        ColumnDefinition c; std::string tok;
        ls >> c.name >> c.type;
        if (c.name.empty() || c.type.empty()) throw std::runtime_error("column needs a name and a type: " + line);
        std::string t = c.type; for (auto& ch : t) ch = (char)std::tolower((unsigned char)ch);
        static const char* known[] = {"text", "integer", "unsigned", "decimal", "date", "time", "picture"};
        if (std::find(std::begin(known), std::end(known), t) == std::end(known))
            throw std::runtime_error("unknown column type '" + c.type + "' (text, integer, unsigned, decimal, date, time, picture)");
        for (auto& o : columns_) if (o.name == c.name) throw std::runtime_error("duplicate column '" + c.name + "'");
        while (ls >> tok) {
            if (tok == "Key") c.isKey = true;
            else if (tok.rfind("Width=", 0) == 0)     c.width = std::atoi(tok.c_str() + 6);
            else if (tok.rfind("Precision=", 0) == 0) c.precision = std::atoi(tok.c_str() + 10);
            else if (tok.rfind("Rounding=", 0) == 0)  c.rounding = tok.substr(9);
            else throw std::runtime_error("unknown column option '" + tok + "'");
        }
        if (c.isKey) key_column_ = c.name;
        columns_.push_back(c);
    }
    static bool all_digits(const std::string& s, std::size_t from) {
        if (s.size() <= from) return false;
        for (std::size_t i = from; i < s.size(); ++i) if (!std::isdigit((unsigned char)s[i])) return false;
        return true;
    }
    Field* make_field(const ColumnDefinition& c, const std::string& v) {
        std::string t = c.type;
        for (auto& ch : t) ch = (char)std::tolower((unsigned char)ch);
        if (!v.empty()) {
            std::string tv = trim(v);
            if (t == "integer" && !all_digits(tv, (tv[0] == '-' || tv[0] == '+') ? 1 : 0))
                throw std::runtime_error("column '" + c.name + "' expects an integer, found '" + v + "'");
            if (t == "unsigned" && !all_digits(tv, 0))
                throw std::runtime_error("column '" + c.name + "' expects an unsigned integer, found '" + v + "'");
            if (t == "decimal") { char* e = nullptr; std::strtod(tv.c_str(), &e);
                if (tv.empty() || *e) throw std::runtime_error("column '" + c.name + "' expects a number, found '" + v + "'"); }
        }
        Field* f = nullptr;
        if (t == "integer") f = new IntegerField();
        else if (t == "unsigned") f = new UnsignedField();
        else if (t == "decimal") { auto* d = new DecimalField();
            d->precision = c.precision; d->rounding = c.rounding; f = d; }
        else if (t == "date") f = new DateField();
        else if (t == "time") f = new TimeField();
        else if (t == "picture") f = new PictureField();
        else f = new TextField();
        f->name = c.name; f->textValue = v;
        return f;
    }
    void parse_record(const std::string& line, std::size_t no) {
        auto parts = split(line);
        if (parts.size() != columns_.size())
            throw std::runtime_error("line " + std::to_string(no) + ": expected " + std::to_string(columns_.size()) +
                                     " fields, found " + std::to_string(parts.size()));
        auto rec = new Record();
        try {
            for (std::size_t i = 0; i < parts.size(); ++i) rec->fields.push_back(make_field(columns_[i], parts[i]));
        } catch (const std::runtime_error& e) { delete rec; throw std::runtime_error("line " + std::to_string(no) + ": " + e.what()); }
        data_.push_back(rec);
    }
    // Auto-generate an internal index: for the key column, map text -> key value.
    // For other columns, map text -> the row's key value (for relationship lookup).
    void build_index() {
        index_.clear();
        if (key_column_.empty()) return;
        for (auto rec : data_) {
            Field* kf = rec->get(key_column_);
            if (!kf) continue;
            index_[key_column_][kf->textValue] = kf->textValue;
            for (auto f : rec->fields)
                if (f->name != key_column_)
                    index_[f->name][f->textValue] = kf->textValue;
        }
    }
    static int levenshtein(const std::string& a, const std::string& b) {
        std::vector<std::vector<int>> dp(a.size()+1, std::vector<int>(b.size()+1,0));
        for (std::size_t i=0;i<=a.size();++i) dp[i][0] = (int)i;
        for (std::size_t j=0;j<=b.size();++j) dp[0][j] = (int)j;
        for (std::size_t i=1;i<=a.size();++i)
            for (std::size_t j=1;j<=b.size();++j) {
                int cost = a[i-1]==b[j-1] ? 0 : 1;
                dp[i][j] = std::min({dp[i-1][j]+1, dp[i][j-1]+1, dp[i-1][j-1]+cost});
            }
        return dp[a.size()][b.size()];
    }

    std::string name_, path_, separator_ = ",", key_column_;
    std::vector<ColumnDefinition> columns_;
    std::vector<std::string> header_comments_;
    std::vector<Record*> data_;
    std::vector<Relationship> relationships_;
    std::unordered_map<std::string, std::unordered_map<std::string,std::string>> index_;
    TableManager* manager_ = nullptr;
};

inline void TableManager::add(Table* t) { tables_[t->name()] = t; }
inline Table* TableManager::get(const std::string& name) {
    auto it = tables_.find(name);
    return it == tables_.end() ? nullptr : it->second;
}

// ---- two-way sync watcher ---------------------------------------------------
// Watches a text file and keeps a database copy in sync, in both directions.
enum class sync_mode { off, text_to_db, db_to_text, two_way };

class TextSync {
public:
    TextSync(std::string path, sync_mode mode = sync_mode::two_way)
        : path_(std::move(path)), mode_(mode) {
        last_sig_ = signature();
    }
    // Returns true if the text file changed since last check (external edit).
    bool text_changed() {
        std::uint64_t s = signature();
        if (s != last_sig_) { last_sig_ = s; return true; }
        return false;
    }
    void mark_written() { last_sig_ = signature(); }
    sync_mode mode() const { return mode_; }
    const std::string& path() const { return path_; }

private:
    std::uint64_t signature() const {
        std::error_code ec;
        auto t = fs::last_write_time(path_, ec);
        if (ec) return 0;
        return (std::uint64_t)t.time_since_epoch().count();
    }
    std::string path_;
    sync_mode mode_;
    std::uint64_t last_sig_ = 0;
};

} // namespace webtable
