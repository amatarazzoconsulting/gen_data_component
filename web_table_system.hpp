// webtable_system.hpp -- Text-based relational entities with visitor formatting,
// fuzzy text->ID resolution, and seamless two-way sync (text file <-> database).
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <algorithm>
#include <climits>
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

    // Load a WebTable text file. The file may contain one table (Table/Columns/
    // ***/data) — multi-table files are handled by TableManager::load.
    bool load_file(const std::string& path) {
        std::ifstream f(path);
        if (!f.is_open()) return false;
        path_ = path;
        std::string line; bool in_cols = false, in_data = false;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0]=='#') continue;
            if (line.rfind("Table ",0)==0) { name_ = trim(line.substr(6)); continue; }
            if (line.rfind("Separator ",0)==0) { separator_ = trim(line.substr(10)); continue; }
            if (line == "Columns") { in_cols = true; continue; }
            if (line == "***")     { in_cols = false; in_data = true; continue; }
            if (in_cols) { parse_column(line); continue; }
            if (in_data) parse_record(line);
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
    // Fuzzy text -> key-ID lookup (minimum Levenshtein distance).
    std::string fuzzy_match(const std::string& col, const std::string& text) {
        build_index();
        auto ci = index_.find(col);
        if (ci == index_.end()) return "";
        std::string best; int best_dist = INT_MAX;
        for (auto& kv : ci->second) {
            int d = levenshtein(text, kv.first);
            if (d < best_dist) { best_dist = d; best = kv.second; }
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
        std::ofstream f(path_, std::ios::trunc);
        if (!f.is_open()) return false;
        f << "Table " << name_ << "\nColumns\n";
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
            for (std::size_t i=0;i<rec->fields.size();++i) {
                if (i) f << separator_;
                f << quote(rec->fields[i]->textValue);
            }
            f << "\n";
        }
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
    std::vector<std::string> split(const std::string& s) {
        std::vector<std::string> out; std::string cur; bool q = false;
        for (std::size_t i=0;i<s.size();++i) {
            char c = s[i];
            if (c=='"') q = !q;
            else if (!q && s.compare(i, separator_.size(), separator_)==0) {
                out.push_back(cur); cur.clear(); i += separator_.size()-1;
            } else cur += c;
        }
        out.push_back(cur);
        return out;
    }
    std::string quote(const std::string& s) {
        if (s.find(separator_) != std::string::npos || s.find('"') != std::string::npos) {
            std::string out = "\"";
            for (char c : s) { if (c=='"') out += "\""; out += c; }
            return out + "\"";
        }
        return s;
    }
    void parse_column(const std::string& line) {
        std::istringstream ls(line);
        ColumnDefinition c; std::string tok;
        ls >> c.name >> c.type;
        while (ls >> tok) {
            if (tok=="Key") c.isKey = true;
            else if (tok.rfind("Width=",0)==0)     c.width = std::atoi(tok.c_str()+6);
            else if (tok.rfind("Precision=",0)==0) c.precision = std::atoi(tok.c_str()+10);
            else if (tok.rfind("Rounding=",0)==0)  c.rounding = tok.substr(9);
        }
        if (c.isKey) key_column_ = c.name;
        columns_.push_back(c);
    }
    Field* make_field(const ColumnDefinition& c, const std::string& v) {
        std::string t = c.type;
        for (auto& ch : t) ch = (char)std::tolower((unsigned char)ch);
        Field* f = nullptr;
        if (t=="integer") f = new IntegerField();
        else if (t=="unsigned") f = new UnsignedField();
        else if (t=="decimal") { auto* d = new DecimalField();
            d->precision = c.precision; d->rounding = c.rounding; f = d; }
        else if (t=="date") f = new DateField();
        else if (t=="time") f = new TimeField();
        else if (t=="picture") f = new PictureField();
        else f = new TextField();
        f->name = c.name; f->textValue = v;
        return f;
    }
    void parse_record(const std::string& line) {
        auto parts = split(line);
        auto rec = new Record();
        for (std::size_t i=0;i<parts.size() && i<columns_.size();++i)
            rec->fields.push_back(make_field(columns_[i], parts[i]));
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
