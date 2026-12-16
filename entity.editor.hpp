// entity_editor.hpp -- Read/write entity files (csv, json, xml, yaml, ini)
// into/from row collections, with type detection.
// (c) Anthony Matarazzo 2026 -- MIT License
#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace entityeditor {
namespace fs = std::filesystem;

using Value = std::variant<std::monostate, bool, long long, double, std::string>;
using Row   = std::unordered_map<std::string, Value>;

inline std::string value_to_string(const Value& v) {
    if (std::holds_alternative<std::monostate>(v)) return "";
    if (std::holds_alternative<bool>(v))       return std::get<bool>(v) ? "true" : "false";
    if (std::holds_alternative<long long>(v))  return std::to_string(std::get<long long>(v));
    if (std::holds_alternative<double>(v)) {
        std::ostringstream os; os << std::get<double>(v); return os.str();
    }
    return std::get<std::string>(v);
}
inline std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r\n"); if (a==std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");  return s.substr(a, b-a+1);
}
// Type detection: integer -> double -> bool -> string.
inline Value detect(const std::string& raw) {
    std::string s = trim(raw);
    if (s.empty()) return std::monostate{};
    if (s=="true")  return true;
    if (s=="false") return false;
    char* end = nullptr;
    long long i = std::strtoll(s.c_str(), &end, 10);
    if (end && *end=='\0') return i;
    double d = std::strtod(s.c_str(), &end);
    if (end && *end=='\0') return d;
    return s;
}
inline std::string ext_of(const std::string& path) {
    std::string e = fs::path(path).extension().string();
    std::transform(e.begin(), e.end(), e.begin(),
                   [](unsigned char c){ return std::tolower(c); });
    return e;
}

// ---- CSV --------------------------------------------------------------------
struct CsvOptions { char delim = ','; bool header = true; bool detect_types = true; };
inline std::vector<Row> parse_csv(const std::string& text, const CsvOptions& opt = {}) {
    std::vector<Row> rows;
    std::istringstream is(text);
    std::string line; std::vector<std::string> header; bool first = true;
    auto split = [&](const std::string& s) {
        std::vector<std::string> out; std::string cur; bool q = false;
        for (size_t i=0;i<s.size();++i) {
            char c = s[i];
            if (c=='"') q = !q;
            else if (c==opt.delim && !q) { out.push_back(cur); cur.clear(); }
            else cur += c;
        }
        out.push_back(cur);
        return out;
    };
    while (std::getline(is, line)) {
        line = trim(line);
        if (line.empty()) continue;
        auto fields = split(line);
        if (first && opt.header) { header = fields; first = false; continue; }
        first = false;
        Row r;
        for (size_t i=0;i<fields.size();++i) {
            std::string key = (i < header.size()) ? header[i] : std::to_string(i);
            r[key] = opt.detect_types ? detect(fields[i]) : Value{fields[i]};
        }
        rows.push_back(std::move(r));
    }
    return rows;
}
inline std::string write_csv(const std::vector<Row>& rows, const CsvOptions& opt = {}) {
    std::vector<std::string> header;
    if (!rows.empty()) for (auto& kv : rows.front()) header.push_back(kv.first);
    std::ostringstream os;
    if (opt.header) {
        for (size_t i=0;i<header.size();++i)
            os << header[i] << (i+1<header.size()?opt.delim:'\n');
    }
    for (auto& r : rows) {
        for (size_t i=0;i<header.size();++i) {
            auto it = r.find(header[i]);
            std::string v = it==r.end() ? "" : value_to_string(it->second);
            if (v.find(opt.delim)!=std::string::npos || v.find('"')!=std::string::npos) {
                std::string q = "\"";
                for (char c : v) { if (c=='"') q += "\""; q += c; }
                v = q + "\"";
            }
            os << v << (i+1<header.size()?opt.delim:'\n');
        }
    }
    return os.str();
}

// ---- JSON (flat array of objects) ------------------------------------------
inline std::vector<Row> parse_json(const std::string& text) {
    std::vector<Row> rows;
    size_t i = text.find('[');
    if (i == std::string::npos) return rows;
    size_t depth = 0; std::string obj;
    for (++i; i<text.size(); ++i) {
        char c = text[i];
        if (c=='{') { if (++depth==1) { obj.clear(); obj+=c; continue; } }
        if (c=='}') { if (--depth==0) { obj+=c; /*parse*/ 
            Row r; size_t p = obj.find('{');
            while (p != std::string::npos) {
                auto k1 = obj.find('"', p); if (k1==std::string::npos) break;
                auto k2 = obj.find('"', k1+1); if (k2==std::string::npos) break;
                std::string key = obj.substr(k1+1, k2-k1-1);
                auto colon = obj.find(':', k2); if (colon==std::string::npos) break;
                size_t j = colon+1;
                while (j<obj.size() && isspace((unsigned char)obj[j])) ++j;
                if (j>=obj.size()) break;
                if (obj[j]=='"') {
                    auto v2 = obj.find('"', j+1);
                    r[key] = obj.substr(j+1, v2-j-1);
                    p = obj.find(',', v2);
                } else {
                    auto end = obj.find_first_of(",}", j);
                    std::string tok = trim(obj.substr(j, end-j));
                    r[key] = detect(tok);
                    p = (end<obj.size() && obj[end]==',') ? end : std::string::npos;
                }
            }
            rows.push_back(std::move(r)); continue; } }
        if (depth>=1) obj += c;
        if (c==']' && depth==0) break;
    }
    return rows;
}
inline std::string write_json(const std::vector<Row>& rows) {
    std::ostringstream os; os << "[\n";
    for (size_t i=0;i<rows.size();++i) {
        os << "  {";
        bool first = true;
        for (auto& kv : rows[i]) {
            if (!first) os << ", ";
            first = false;
            os << "\"" << kv.first << "\": ";
            if (std::holds_alternative<std::string>(kv.second))
                os << "\"" << std::get<std::string>(kv.second) << "\"";
            else if (std::holds_alternative<bool>(kv.second))
                os << (std::get<bool>(kv.second) ? "true" : "false");
            else if (std::holds_alternative<std::monostate>(kv.second))
                os << "null";
            else
                os << value_to_string(kv.second);
        }
        os << "}" << (i+1<rows.size()?",":"") << "\n";
    }
    os << "]\n";
    return os.str();
}

// ---- XML (<root><record>…) --------------------------------------------------
inline std::vector<Row> parse_xml(const std::string& text) {
    std::vector<Row> rows; size_t pos = 0;
    while ((pos = text.find("<record>", pos)) != std::string::npos) {
        auto end = text.find("</record>", pos);
        if (end == std::string::npos) break;
        std::string block = text.substr(pos+8, end-pos-8);
        Row r; size_t p = 0;
        while (true) {
            auto lt = block.find('<', p); if (lt==std::string::npos) break;
            auto gt = block.find('>', lt); if (gt==std::string::npos) break;
            std::string tag = block.substr(lt+1, gt-lt-1);
            auto clt = block.find("</"+tag+">", gt);
            if (clt == std::string::npos) break;
            r[tag] = detect(block.substr(gt+1, clt-gt-1));
            p = clt + tag.size() + 3;
        }
        rows.push_back(std::move(r));
        pos = end;
    }
    return rows;
}
inline std::string xml_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            default: out += c;
        }
    }
    return out;
}
inline std::string write_xml(const std::vector<Row>& rows) {
    std::ostringstream os; os << "<root>\n";
    for (auto& r : rows) {
        os << "  <record>";
        for (auto& kv : r)
            os << "<" << kv.first << ">" << xml_escape(value_to_string(kv.second))
               << "</" << kv.first << ">";
        os << "</record>\n";
    }
    os << "</root>\n";
    return os.str();
}

// ---- YAML (flat list of mappings) ------------------------------------------
inline std::vector<Row> parse_yaml(const std::string& text) {
    std::vector<Row> rows;
    std::istringstream is(text);
    std::string line; Row current; bool have = false;
    auto kv = [&](const std::string& t, Row& r) {
        auto colon = t.find(':');
        if (colon == std::string::npos) return;
        r[trim(t.substr(0,colon))] = detect(trim(t.substr(colon+1)));
    };
    while (std::getline(is, line)) {
        std::string t = trim(line);
        if (t.empty() || t[0]=='#') continue;
        if (t[0]=='-') {
            if (have) rows.push_back(current);
            current.clear(); have = true;
            t = trim(t.substr(1));
            if (!t.empty()) kv(t, current);
        } else if (have) kv(t, current);
    }
    if (have) rows.push_back(current);
    return rows;
}
inline std::string write_yaml(const std::vector<Row>& rows) {
    std::ostringstream os;
    for (auto& r : rows) {
        bool first = true;
        for (auto& kv : r) {
            os << (first ? "- " : "  ") << kv.first << ": "
               << value_to_string(kv.second) << "\n";
            first = false;
        }
    }
    return os.str();
}

// ---- INI --------------------------------------------------------------------
inline std::vector<Row> parse_ini(const std::string& text) {
    std::vector<Row> rows;
    std::istringstream is(text);
    std::string line; Row current; bool have = false;
    while (std::getline(is, line)) {
        std::string t = trim(line);
        if (t.empty() || t[0]==';' || t[0]=='#') continue;
        if (t.front()=='[' && t.back()==']') {
            if (have) rows.push_back(current);
            current.clear(); have = true;
            current["section"] = t.substr(1, t.size()-2);
        } else {
            auto eq = t.find('=');
            if (eq == std::string::npos) continue;
            if (!have) { current.clear(); have = true; }
            current[trim(t.substr(0,eq))] = detect(trim(t.substr(eq+1)));
        }
    }
    if (have) rows.push_back(current);
    return rows;
}
inline std::string write_ini(const std::vector<Row>& rows) {
    std::ostringstream os;
    for (auto& r : rows) {
        auto it = r.find("section");
        if (it != r.end()) os << "[" << value_to_string(it->second) << "]\n";
        for (auto& kv : r)
            if (kv.first != "section")
                os << kv.first << "=" << value_to_string(kv.second) << "\n";
        os << "\n";
    }
    return os.str();
}

// ---- generic load/save by extension ----------------------------------------
inline std::vector<Row> load_file(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) return {};
    std::stringstream ss; ss << f.rdbuf();
    std::string text = ss.str(), ext = ext_of(path);
    if (ext == ".csv" || ext == ".tsv")
        return parse_csv(text, {ext==".tsv" ? '\t' : ',', true, true});
    if (ext == ".json") return parse_json(text);
    if (ext == ".xml")  return parse_xml(text);
    if (ext == ".yaml" || ext == ".yml") return parse_yaml(text);
    if (ext == ".ini")  return parse_ini(text);
    return {};
}
inline bool save_file(const std::string& path, const std::vector<Row>& rows) {
    std::string ext = ext_of(path), out;
    if (ext == ".csv" || ext == ".tsv") out = write_csv(rows, {ext==".tsv"?'\t':',',true,true});
    else if (ext == ".json") out = write_json(rows);
    else if (ext == ".xml")  out = write_xml(rows);
    else if (ext == ".yaml" || ext == ".yml") out = write_yaml(rows);
    else if (ext == ".ini")  out = write_ini(rows);
    else return false;
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;
    f << out;
    return true;
}

} // namespace entityeditor
