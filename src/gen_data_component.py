#!/usr/bin/env python3
"""
gen_data_component.py - data component builder
==============================================

Reads a YAML component definition and emits a C++ cppux plugin (header, impl,
ABI bridge, describe.json, CMakeLists.txt, build script), copies the bundled
headers it needs next to them, and optionally runs the build.

The generated code calls mapdb_store.hpp, universal_db.hpp, entity_editor.hpp
and webtable_system.hpp directly. gencontainer.hpp is used only for its value
types, because gc::container has no implementation yet.

Anything that cannot work is rejected here with a message, rather than being
emitted as code that fails to compile or silently does nothing.
"""

import argparse
import json
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

try:
    import yaml
except ImportError:
    sys.exit("Error: PyYAML is required. Install with: pip install pyyaml")


# ============================================================================
# CONFIGURATION
# ============================================================================

# canonical include name -> accepted file names next to this script
HEADER_FILES = {
    "gencontainer":  ("gencontainer.hpp",),
    "mapdb":         ("mapdb_store.hpp",),
    "universal_db":  ("universal_db.hpp",),
    "entity_editor": ("entity_editor.hpp", "entity.editor.hpp"),
    "webtable":      ("webtable_system.hpp", "web_table_system.hpp"),
}
INCLUDE_ORDER = list(HEADER_FILES)

FILE_DRIVERS = {"csv", "tsv", "json", "jsonl", "xml", "yaml", "ini", "rss", "atom"}
SERVER_DRIVERS = {"mysql", "postgresql", "oracle"}
SQL_DRIVERS = {"sqlite"} | SERVER_DRIVERS
UDB_DRIVERS = SQL_DRIVERS | FILE_DRIVERS | {"memory"}
VALID_DRIVERS = UDB_DRIVERS | {"mapdb"}
FILE_FORMATS = {"csv", "tsv", "json", "jsonl", "xml", "yaml", "ini", "rss", "atom", "feed", "webtable"}
FORMAT_ALIASES = {"yml": "yaml", "ndjson": "jsonl", "rdf": "rss"}
RECORD_FORMATS = {"json", "jsonl", "yaml", "xml"}   # formats that accept a `record` selector
OUTPUT_FORMATS = {"json", "csv", "yaml", "xml", "html", "text"}

VALID_SYNC = {"off", "text_to_db", "db_to_text", "two_way"}
VALID_EVICTION = {"none", "lru", "fifo"}
VALID_OVERFLOW = {"evict", "spill", "stream", "throw_error"}
VALID_KINDS = {"plugin_component", "service_component", "widget_component",
               "source_component", "library_component"}
VALID_TARGETS = {"linux", "windows", "macos"}
VALID_COMPILERS = {"gcc", "clang", "msvc"}
VALID_CONFIGS = {"Debug", "Release", "RelWithDebInfo", "MinSizeRel"}
VALID_OUTPUT = {"static", "shared", "cxb_vm"}

# type -> (C++ type, cppux accessor)
TYPES = {
    "string":  ("std::string", "cppux::as_string"),
    "integer": ("std::int64_t", "cppux::as_number_int"),
    "number":  ("double", "cppux::as_number"),
    "boolean": ("bool", "cppux::as_bool"),
}

CPP_KEYWORDS = set("""alignas alignof and and_eq asm auto bitand bitor bool break case catch char
char8_t char16_t char32_t class compl concept const consteval constexpr constinit const_cast continue
co_await co_return co_yield decltype default delete do double dynamic_cast else enum explicit export
extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq nullptr
operator or or_eq private protected public register reinterpret_cast requires return short signed sizeof
static static_assert static_cast struct switch template this thread_local throw true try typedef typeid
typename union unsigned using virtual void volatile wchar_t while xor xor_eq""".split())

# exported as cx_<name>, so these would clash with symbols cppux already defines
RESERVED_METHODS = {"available", "caps", "component_load", "component_init",
                    "component_start", "component_stop"}


def fail(msg):
    sys.exit(f"Error: {msg}")


def warn(msg):
    print(f"Warning: {msg}", file=sys.stderr)


# ============================================================================
# C++ TEXT HELPERS
# ============================================================================

def cpp_escape(s):
    """Escape for a C++ string literal (3-digit octal is unambiguous)."""
    out = []
    for ch in str(s):
        if ch in '\\"':
            out.append("\\" + ch)
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif ord(ch) < 0x20 or ord(ch) == 0x7F:
            out.append(f"\\{ord(ch):03o}")
        else:
            out.append(ch)
    return "".join(out)


def lit(s):
    """A std::string literal, split so MSVC's per-literal limit is not hit."""
    s = str(s)
    parts = [s[i:i + 2000] for i in range(0, len(s), 2000)] or [""]
    return "std::string(" + "\n      ".join(f'"{cpp_escape(p)}"' for p in parts) + ")"


def one_line(s):
    return re.sub(r"[\r\n\\]+", " ", str(s))


def class_name(spec):
    raw = spec["metadata"]["name"]
    name = "".join(w[:1].upper() + w[1:] for w in raw.split("_")) or "Component"
    return "C" + name if name[0].isdigit() else name


# ============================================================================
# LOADING & VALIDATION
# ============================================================================

def check_ident(name, what):
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
        fail(f"{what} '{name}' must be an identifier (letters, digits, underscore)")
    if name in CPP_KEYWORDS or "__" in name or re.match(r"_[A-Z]", name):
        fail(f"{what} '{name}' is a C++ keyword or reserved identifier")
    return name


def as_map(v, what):
    if v is None:
        return {}
    if not isinstance(v, dict):
        fail(f"{what} must be a mapping")
    return v


def as_list(v, what):
    if v is None:
        return []
    if not isinstance(v, list):
        fail(f"{what} must be a list")
    return v


def named_list(v, what):
    items = as_list(v, what + "s")
    seen = set()
    for item in items:
        if not isinstance(item, dict) or "name" not in item:
            fail(f"every {what} needs a 'name'")
        check_ident(item["name"], f"{what} name")
        if item["name"] in seen:
            fail(f"duplicate {what} '{item['name']}'")
        seen.add(item["name"])
    return items


def string_list(v, what):
    items = as_list(v, what)
    if not all(isinstance(x, str) for x in items):
        fail(f"{what} must be a list of strings")
    return items


def check_enum(value, valid, what):
    if value not in valid:
        fail(f"{what} must be one of {sorted(valid)}, got '{value}'")


def load_spec(path, overrides=None):
    p = Path(path)
    if not p.is_file():
        fail(f"definition file not found: {path}")
    try:
        spec = yaml.safe_load(p.read_text(encoding="utf-8-sig"))
    except (yaml.YAMLError, UnicodeDecodeError) as e:
        fail(f"cannot read {path}: {e}")
    spec = as_map(spec, "the definition")

    meta = as_map(spec.get("metadata"), "metadata")
    spec["metadata"] = meta
    if not meta.get("name"):
        fail("metadata.name is required")
    check_ident(meta["name"], "metadata.name")
    if meta["name"] in ("gencontainer", "mapdb_store", "universal_db",
                        "entity_editor", "webtable_system"):
        fail(f"metadata.name '{meta['name']}' collides with a bundled header")
    if meta.get("version") in (None, ""):
        fail("metadata.version is required")
    meta["version"] = str(meta["version"])
    check_enum(meta.get("kind"), VALID_KINDS, "metadata.kind")

    build = as_map(spec.get("build"), "build")
    spec["build"] = build
    for key, default, valid in (("target", "linux", VALID_TARGETS),
                                ("compiler", "gcc", VALID_COMPILERS),
                                ("configuration", "Release", VALID_CONFIGS),
                                ("output_type", "shared", VALID_OUTPUT)):
        if overrides and overrides.get(key):
            build[key] = overrides[key]
        build.setdefault(key, default)
        check_enum(build[key], valid, f"build.{key}")
    if build["compiler"] == "msvc" and build["target"] != "windows":
        fail("compiler 'msvc' requires target 'windows'")
    for key in ("extra_flags", "cmake_args", "dependencies"):
        build[key] = string_list(build.get(key), f"build.{key}")
    for dep in build["dependencies"]:
        check_ident(dep, "build dependency")

    backends = named_list(spec.get("backends"), "backend")
    sources = named_list(spec.get("sources"), "source")
    transforms = named_list(spec.get("transforms"), "transform")
    publish = as_map(spec.get("publish"), "publish")
    abi = as_map(publish.get("abi"), "publish.abi")
    methods = named_list(abi.get("methods"), "method")
    spec.update(backends=backends, sources=sources, transforms=transforms,
                publish=publish)
    publish["abi"] = dict(abi, methods=methods)

    drivers = {}
    for b in backends:
        drv = str(b.get("driver") or "").lower()
        drv = FORMAT_ALIASES.get(drv, drv)
        check_enum(drv, VALID_DRIVERS, f"backend '{b['name']}' driver")
        uri = str(b.get("uri") or "")
        if drv not in ("memory", "sqlite") and not uri:
            fail(f"backend '{b['name']}' requires a uri")
        b["driver"], b["uri"] = drv, uri
        drivers[b["name"]] = drv
        if drv in SERVER_DRIVERS:
            warn(f"backend '{b['name']}': the bundled {drv} driver is a placeholder; "
                 f"calls that use it will return an error")
        if b.get("credentials_env"):
            warn(f"backend '{b['name']}': credentials_env values are never written into "
                 f"the source; set those variables in the environment")

    for s in sources:
        n = s["name"]
        st = str(s.get("type") or "").lower()
        check_enum(st, {"sql", "file", "abi", "literal", "env"}, f"source '{n}' type")
        s["type"] = st
        if st == "sql":
            if s.get("backend") not in drivers:
                fail(f"source '{n}' references unknown backend '{s.get('backend')}'")
            if not str(s.get("sql") or "").strip():
                fail(f"source '{n}' requires sql")
            drv = drivers[s["backend"]]
            if drv == "mapdb":
                fail(f"sql source '{n}': mapdb has no SQL query engine")
            if drv not in SQL_DRIVERS:
                check_simple_sql(s["sql"], s.get("params"), f"source '{n}'", drv)
        elif st == "file":
            s["format"] = str(s.get("format") or "").lower()
            s["format"] = FORMAT_ALIASES.get(s["format"], s["format"])
            check_enum(s["format"], FILE_FORMATS, f"source '{n}' format")
            if s.get("record") is not None:
                if s["format"] not in RECORD_FORMATS:
                    fail(f"source '{n}': 'record' applies only to {sorted(RECORD_FORMATS)}")
                if not isinstance(s["record"], str) or not s["record"].strip():
                    fail(f"source '{n}': record must be a non-empty string "
                         f"(an element name for xml, a dotted path such as data.items for json/yaml)")
            if not s.get("path_template"):
                fail(f"source '{n}' requires path_template")
            sync = s.get("sync", "off")
            sync = "off" if sync is False else str(sync).lower()
            check_enum(sync, VALID_SYNC, f"source '{n}' sync")
            if sync != "off":
                warn(f"source '{n}': sync '{sync}' is not implemented; the file is read "
                     f"fresh on every call and never written")
        elif st == "literal" and "value" not in s:
            fail(f"literal source '{n}' requires value")
        elif st == "env" and not s.get("var"):
            fail(f"env source '{n}' requires var")

    source_names = {s["name"] for s in sources}
    for t in transforms:
        for inp in string_list(t.get("inputs"), f"transform '{t['name']}' inputs"):
            if inp not in source_names:
                fail(f"transform '{t['name']}' references unknown source '{inp}'")
        t["output_format"] = str(t.get("output_format") or "text").lower()
        check_enum(t["output_format"], OUTPUT_FORMATS,
                   f"transform '{t['name']}' output_format")

    transform_names = {t["name"] for t in transforms}
    for m in methods:
        n = m["name"]
        if n in RESERVED_METHODS:
            fail(f"method name '{n}' is reserved by cppux")
        params = named_list(m.get("params"), "param")
        for prm in params:
            prm["type"] = str(prm.get("type") or "string").lower()
            check_enum(prm["type"], set(TYPES), f"method '{n}' param '{prm['name']}' type")
        m["params"] = params
        m["sources"] = string_list(m.get("sources"), f"method '{n}' sources")
        for sn in m["sources"]:
            if sn not in source_names:
                fail(f"method '{n}' references unknown source '{sn}'")
        if m.get("transform") and m["transform"] not in transform_names:
            fail(f"method '{n}' references unknown transform '{m['transform']}'")
        upd = as_map(m.get("update"), f"method '{n}' update")
        if upd:
            if m.get("async"):
                fail(f"method '{n}' cannot be both async and update")
            if m["sources"] or m.get("transform"):
                fail(f"method '{n}': update cannot be combined with sources/transform")
            drv = drivers.get(upd.get("backend"))
            if drv is None:
                fail(f"method '{n}' update references unknown backend '{upd.get('backend')}'")
            if drv == "mapdb":
                fail(f"method '{n}': the mapdb backend has no SQL engine and cannot execute updates")
            if drv not in SQL_DRIVERS:
                check_simple_sql(str(upd.get("sql") or ""), upd.get("params"),
                                 f"method '{n}' update", drv)
            if not str(upd.get("sql") or "").strip():
                fail(f"method '{n}' update requires sql")

    fo = as_map(publish.get("file_output"), "publish.file_output")
    if fo:
        if not fo.get("path_template"):
            fail("file_output requires path_template")
        if fo.get("transform") not in transform_names:
            fail(f"file_output references unknown transform '{fo.get('transform')}'")
        if not any(m.get("transform") == fo["transform"] for m in methods):
            fail("file_output: no ABI method uses its transform, so nothing would write it")

    mem = as_map(spec.get("memory"), "memory")
    if mem:
        check_enum(str(mem.get("eviction") or "lru").lower(), VALID_EVICTION, "memory.eviction")
        check_enum(str(mem.get("on_overflow") or "spill").lower(), VALID_OVERFLOW,
                   "memory.on_overflow")
        warn("the memory section has no effect until gc::container is implemented")
    return spec


# ============================================================================
# SQL: parsed at generation time, values are always quoted at run time
# ============================================================================

SQL_TOKEN = re.compile(r"""
    (?P<quoted_param>':(?P<qp>[A-Za-z_]\w*)')
  | (?P<string>'(?:[^']|'')*')
  | (?P<ident>"(?:[^"]|"")*"|`[^`]*`)
  | (?P<comment>--[^\n]*|/\*.*?\*/)
  | (?P<cast>::)
  | :(?P<param>[A-Za-z_]\w*)
  | (?P<semi>;)
  | (?P<bad>['"`])
  | (?P<other>.)
""", re.S | re.X)


def split_sql(sql, what):
    """Return [(is_param, text)] for one SQL statement."""
    parts, buf, ended = [], [], False
    for m in SQL_TOKEN.finditer(sql):
        kind, text = m.lastgroup, m.group(0)
        if ended and kind != "comment" and not text.isspace():
            fail(f"{what}: only one SQL statement is allowed")
        if kind == "bad":
            fail(f"{what}: unterminated quote in SQL")
        if kind == "string" and re.search(r":[A-Za-z_]", text):
            fail(f"{what}: a :param cannot sit inside a longer SQL string; "
                 f"concatenate it instead, e.g. '%' || :q || '%'")
        if kind in ("param", "quoted_param"):
            parts.append((False, "".join(buf)))
            parts.append((True, m.group("param") or m.group("qp")))
            buf = []
        elif kind == "semi":
            ended = True
        elif kind == "comment":
            buf.append(" ")
        else:
            buf.append(text)
    parts.append((False, "".join(buf)))
    return parts


SIMPLE_SQL_BAD = re.compile(r"\b(or|order|group|join|limit|offset|union|having|distinct|like|in|between|as|"
                            r"into\s+\w+\s+select)\b", re.I)


def check_simple_sql(sql, bindings, what, driver):
    """The memory and file drivers run a small SQL subset; reject anything else here."""
    text = "".join(("1" if is_param else part) for is_param, part in split_sql(sql, what))
    text = re.sub(r"'(?:[^']|'')*'", "''", text)
    head = text.strip().split(None, 1)[0].lower() if text.strip() else ""
    if head not in ("select", "insert", "update", "delete"):
        fail(f"{what}: the {driver} driver runs only SELECT, INSERT, UPDATE and DELETE")
    body = re.sub(r"\bis\s+not\s+null\b|\bis\s+null\b", "", text, flags=re.I)
    m = SIMPLE_SQL_BAD.search(body)
    v = None
    for cand in re.finditer(r"(<>|!=|<=|>=|=|<|>)\s*(\S+)", body):
        if not re.match(r"'|[-+]?\.?\d|(null|true|false)\b", cand.group(2), re.I):
            v = cand; break
    if v and not m:
        fail(f"{what}: after '{v.group(1)}' the {driver} driver needs a literal or :param, "
             f"not '{v.group(2)}' (columns cannot be compared or computed)")
    if m:
        fail(f"{what}: '{m.group(0).strip()}' is not supported by the {driver} driver "
             f"(supported: SELECT cols FROM t [WHERE a = v AND b > v], INSERT INTO t (cols) VALUES (...), "
             f"UPDATE t SET c = v [WHERE ...], DELETE FROM t [WHERE ...])")


def sql_lines(sql, bindings, params, backslash, what):
    """C++ statements building `sql` from the template and typed bindings."""
    ptypes = {p["name"]: p["type"] for p in params}
    binds = {}
    for b in named_list(bindings, "binding"):
        binds[b["name"]] = b
    lines = ["  std::string sql;"]
    for is_param, text in split_sql(sql, what):
        if not is_param:
            if text:
                lines.append(f"  sql += {lit(text)};")
            continue
        b = binds.get(text, {"name": text, "source": "abi"})
        src = str(b.get("source") or "abi").lower()
        if src == "abi":
            if text not in ptypes:
                fail(f"{what}: nothing supplies :{text} (add a method param or a binding)")
            value = f"gc::value(p_{text})"
        elif src == "literal":
            if "value" not in b:
                fail(f"{what}: literal binding '{text}' requires value")
            value = literal_value(b["value"])
        elif src == "env":
            if not b.get("var"):
                fail(f"{what}: env binding '{text}' requires var")
            value = f"gc::value(env_value({lit(b['var'])}))"
        else:
            fail(f"{what}: binding source '{src}' is not supported")
        lines.append(f"  sql += sql_literal({value}, {'true' if backslash else 'false'});")
    return lines


def literal_value(v):
    if isinstance(v, bool):
        return f"gc::value({'true' if v else 'false'})"
    if isinstance(v, int) and -2**63 < v < 2**63:
        return f"gc::value(std::int64_t{{{v}LL}})"
    if isinstance(v, float) and v == v and abs(v) != float("inf"):
        return f"gc::value(double({v!r}))"
    return f"gc::value({lit('' if v is None else v)})"


# ============================================================================
# TEMPLATES: parsed at generation time, rendered in a single pass
# ============================================================================

TAG = re.compile(r"\{\{([^{}]*)\}\}")
TAG_BODY = re.compile(r"\s*([#/]?)\s*([A-Za-z_]\w*)(?:\.([A-Za-z_]\w*))?\s*")


def parse_template(tpl, what):
    """Nodes: ('text', s) | ('var', name, column, in_quotes) | ('loop', name, nodes)."""
    # a loop tag alone on its line does not leave a blank line behind
    tpl = re.sub(r"(?m)^[ \t]*(\{\{\s*[#/]\s*\w+\s*\}\})[ \t]*\r?\n", r"\1", tpl)
    root, stack, pos, quoted = [], [], 0, False
    nodes = root

    def text(chunk):
        nonlocal quoted
        if not chunk:
            return
        nodes.append(("text", chunk))
        if len(re.findall(r'(?<!\\)"', chunk)) % 2:
            quoted = not quoted

    for m in TAG.finditer(tpl):
        text(tpl[pos:m.start()])
        pos = m.end()
        body = TAG_BODY.fullmatch(m.group(1))
        if not body or (body.group(1) and body.group(3)):
            fail(f"{what}: invalid template tag '{m.group(0)}'")
        mark, name, column = body.groups()
        if mark == "#":
            child = []
            nodes.append(("loop", name, child))
            stack.append((name, nodes))
            nodes = child
        elif mark == "/":
            if not stack or stack[-1][0] != name:
                fail(f"{what}: unmatched {{{{/{name}}}}}")
            nodes = stack.pop()[1]
        else:
            nodes.append(("var", name, column, quoted))
    text(tpl[pos:])
    if stack:
        fail(f"{what}: {{{{#{stack[-1][0]}}}}} is never closed")
    return root


def referenced_names(nodes):
    """Names a template mentions."""
    out = []
    for node in nodes:
        if node[0] == "loop":
            out.append(node[1])
            out += referenced_names(node[2])
        elif node[0] == "var":
            out.append(node[1])
    return out


def template_lines(nodes, fmt, params, sources, what, depth=0, loop=None, ind="  "):
    """sources maps name -> type for the sources fetched by this method."""
    lines = []
    for node in nodes:
        if node[0] == "text":
            lines.append(f"{ind}out += {lit(node[1])};")
            continue
        if node[0] == "loop":
            name, child = node[1], node[2]
            if name not in sources:
                fail(f"{what}: {{{{#{name}}}}} is not a source")
            row = f"row{depth}"
            lines.append(f"{ind}for (const gc::row& {row} : src.at(\"{name}\")) {{")
            lines += template_lines(child, fmt, params, sources, what,
                                    depth + 1, row, ind + "  ")
            lines.append(f"{ind}}}")
            continue
        _, name, column, quoted = node
        q = "true" if quoted else "false"
        emit = lambda expr: f"{ind}out += emit_value({expr}, \"{fmt}\", {q});"
        if column:
            if name not in sources:
                fail(f"{what}: {{{{{name}.{column}}}}} refers to unknown source '{name}'")
            if column == "count":
                expr = f"gc::value(std::int64_t(src.at(\"{name}\").size()))"
            else:
                expr = f"first_field(src.at(\"{name}\"), \"{column}\")"
            lines.append(emit(expr))
            continue
        if name in params:
            fallback = f"gc::value(p_{name})"
        elif name == "now":
            fallback = "gc::value(now_utc())"
        elif sources.get(name) in ("abi", "literal", "env"):
            fallback = f"first_field(src.at(\"{name}\"), \"value\")"
        elif name in sources:
            fallback = None
        elif loop:
            fallback = "gc::value{}"
        else:
            fail(f"{what}: nothing supplies {{{{{name}}}}}")
        if fallback is None:
            lines.append(f"{ind}out += emit_rows(src.at(\"{name}\"), \"{fmt}\");")
        elif loop:
            lines.append(emit(f"gc::rget({loop}, \"{name}\") ? *gc::rget({loop}, \"{name}\") "
                              f": {fallback}"))
        else:
            lines.append(emit(fallback))
    return lines


# ============================================================================
# PATHS
# ============================================================================

def path_lines(template, params, what, var="path"):
    """Build a path. A placeholder that is the whole path or its leading directory
    may hold any path; anywhere else it must be a single safe file name part."""
    ptypes = {p["name"]: p["type"] for p in params}
    lines = [f"  std::string {var};"]
    pos = 0
    for m in re.finditer(r"\{([A-Za-z_]\w*)\}", template):
        if m.start() > pos:
            lines.append(f"  {var} += {lit(template[pos:m.start()])};")
        name = m.group(1)
        if name not in ptypes:
            fail(f"{what}: path needs {{{name}}} but no param supplies it")
        rest = template[m.end():]
        whole_or_root = m.start() == 0 and (not rest or rest.startswith("/"))
        fn = "path_value" if whole_or_root else "path_part"
        lines.append(f"  {var} += {fn}(gc::vstr(gc::value(p_{name})));")
        pos = m.end()
    if pos < len(template):
        lines.append(f"  {var} += {lit(template[pos:])};")
    return lines


# ============================================================================
# ANALYSIS
# ============================================================================

def analyze_subsystems(spec):
    uses = {k: False for k in HEADER_FILES}
    uses["gencontainer"] = True            # value types used by every component
    for b in spec.get("backends", []):
        uses["mapdb" if b["driver"] == "mapdb" else "universal_db"] = True
    for s in spec.get("sources", []):
        if s["type"] == "file":
            uses["webtable" if s["format"] == "webtable" else "entity_editor"] = True
    return uses


def plan_methods(spec):
    """Work out, per method, which sources to fetch and check they can be supplied."""
    sources = {s["name"]: s for s in spec["sources"]}
    transforms = {t["name"]: t for t in spec["transforms"]}
    fo = spec["publish"].get("file_output") or {}
    plans, writers = [], 0
    for m in spec["publish"]["abi"]["methods"]:
        n = m["name"]
        params = {p["name"]: p["type"] for p in m["params"]}
        plan = {"method": m, "nodes": None, "transform": None, "write": False}
        needed = list(m["sources"])
        if m.get("transform"):
            t = transforms[m["transform"]]
            plan["transform"] = t
            plan["nodes"] = parse_template(str(t.get("template") or ""),
                                           f"transform '{t['name']}'")
            needed += [x for x in referenced_names(plan["nodes"])
                       if x in sources and x not in params]
        plan["sources"] = list(dict.fromkeys(needed))
        for sn in plan["sources"]:
            s = sources[sn]
            what = f"method '{n}' source '{sn}'"
            if s["type"] == "file":
                for req in string_list(s.get("required_params"), what + " required_params"):
                    if req not in params:
                        fail(f"{what} requires param '{req}'")
                path_lines(s["path_template"], m["params"], what)
            elif s["type"] == "abi":
                key = s.get("abi_method") or sn
                if key not in params:
                    fail(f"{what}: add a method param named '{key}' to supply it")
        if fo and m.get("transform") == fo["transform"]:
            required = string_list(fo.get("required_params"), "file_output required_params")
            required += re.findall(r"\{([A-Za-z_]\w*)\}", fo["path_template"])
            if all(r in params for r in required):
                plan["write"] = True
                writers += 1
        plans.append(plan)
    if fo and not writers:
        fail("file_output: no method using its transform has all the params its path needs")
    return plans


# ============================================================================
# C++ EMITTERS
# ============================================================================

# Support code copied into every component.
HELPERS = r'''#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
namespace {

cppux::value failure(const std::string& why) {   // R4: typed failure
  return cppux::value::record({{"ok", cppux::value(false)}, {"err", cppux::value(why)}});
}

std::string env_value(const std::string& name) {
  const char* v = std::getenv(name.c_str());
  if (!v) throw std::runtime_error("environment variable not set: " + name);
  return v;
}

std::string expand_env(const std::string& s) {
  std::string out;
  std::size_t pos = 0;
  while (true) {
    auto a = s.find("${", pos);
    auto b = a == std::string::npos ? a : s.find('}', a + 2);
    if (b == std::string::npos) return out + s.substr(pos);
    out += s.substr(pos, a - pos) + env_value(s.substr(a + 2, b - a - 2));
    pos = b + 1;
  }
}

std::string path_value(const std::string& v) {
  if (v.empty() || v.find('\0') != std::string::npos) throw std::runtime_error("invalid path value");
  return v;
}

std::string path_part(const std::string& v) {
  if (path_value(v).find_first_of("/\\:") != std::string::npos || v == "." || v == "..")
    throw std::runtime_error("path parameter may not contain path separators: " + v);
  return v;
}

std::string now_utc() {
  std::time_t t = std::time(nullptr);
  char buf[32];
  std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&t));
  return buf;
}

bool is_json_number(const std::string& s) {
  std::size_t i = 0, n = s.size();
  auto digits = [&] { std::size_t a = i; while (i < n && s[i] >= '0' && s[i] <= '9') ++i; return i > a; };
  if (i < n && s[i] == '-') ++i;
  if (i < n && s[i] == '0') ++i; else if (!digits()) return false;
  if (i < n && s[i] == '.') { ++i; if (!digits()) return false; }
  if (i < n && (s[i] == 'e' || s[i] == 'E')) {
    ++i; if (i < n && (s[i] == '+' || s[i] == '-')) ++i; if (!digits()) return false; }
  return i == n && n > 0;
}

// Type text read from a file only when nothing is lost ("00123" and "1.50" stay text).
gc::value typed(const std::string& s) {
  if (s == "true") return gc::value(true);
  if (s == "false") return gc::value(false);
  if (is_json_number(s)) {
    gc::value v = gc::detect(s);
    if (gc::vstr(v) == s) return v;
  }
  return gc::value(s);
}

std::string json_string(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
    else out += static_cast<char>(c);
  }
  return out;
}

std::string markup(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

// quoted = the template already has this tag inside "..."
std::string emit_value(const gc::value& v, const std::string& fmt, bool quoted) {
  const std::string s = gc::vstr(v);
  const bool text = std::holds_alternative<std::string>(v);
  const bool nul = std::holds_alternative<std::monostate>(v);
  if (fmt == "json" || fmt == "yaml") {
    if (quoted) return json_string(s);
    if (nul) return "null";
    if (text) return "\"" + json_string(s) + "\"";
    if (std::holds_alternative<double>(v) && !std::isfinite(std::get<double>(v))) return "null";
    return s;
  }
  if (fmt == "xml" || fmt == "html") return markup(s);
  if (fmt == "csv") {
    std::string d;
    for (char c : s) { if (c == '"') d += '"'; d += c; }
    if (quoted || s.find_first_of(",\"\r\n") == std::string::npos) return quoted ? d : s;
    return "\"" + d + "\"";
  }
  return s;
}

// {{source}}: all rows, serialized per output_format.
std::string emit_rows(const std::vector<gc::row>& rows, const std::string& fmt) {
  std::string out;
  if (fmt == "json") {
    out = "[";
    for (std::size_t i = 0; i < rows.size(); ++i) {
      out += i ? ",{" : "{";
      for (std::size_t j = 0; j < rows[i].size(); ++j) {
        if (j) out += ",";
        out += "\"" + json_string(rows[i][j].first) + "\":" + emit_value(rows[i][j].second, fmt, false);
      }
      out += "}";
    }
    return out + "]";
  }
  if (fmt == "csv" && !rows.empty()) {
    for (std::size_t j = 0; j < rows[0].size(); ++j)
      out += (j ? "," : "") + emit_value(gc::value(rows[0][j].first), fmt, false);
    out += "\n";
  }
  for (const auto& r : rows) {
    if (fmt == "xml") out += "<record>";
    else if (fmt == "html") out += "<tr>";
    for (std::size_t j = 0; j < r.size(); ++j) {
      const std::string v = emit_value(r[j].second, fmt, false);
      if (fmt == "xml") out += "<" + r[j].first + ">" + v + "</" + r[j].first + ">";
      else if (fmt == "html") out += "<td>" + v + "</td>";
      else if (fmt == "yaml") out += (j ? "  " : "- ") + emit_value(gc::value(r[j].first), fmt, false) + ": " + v + "\n";
      else out += (j ? "," : "") + v;
    }
    if (fmt == "xml") out += "</record>\n";
    else if (fmt == "html") out += "</tr>\n";
    else if (fmt != "yaml") out += "\n";
  }
  return out;
}

gc::value first_field(const std::vector<gc::row>& rows, const char* column) {
  if (rows.empty()) return gc::value{};
  const gc::value* v = gc::rget(rows.front(), column);
  return v ? *v : gc::value{};
}

std::string sql_literal(const gc::value& v, bool backslash) {
  if (std::holds_alternative<std::monostate>(v)) return "NULL";
  if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "1" : "0";
  if (std::holds_alternative<std::int64_t>(v)) return gc::vstr(v);
  if (std::holds_alternative<double>(v)) {
    if (!std::isfinite(std::get<double>(v))) throw std::runtime_error("non-finite SQL number");
    std::ostringstream os; os << std::setprecision(17) << std::get<double>(v); return os.str();
  }
  std::string out = "'";
  for (char c : gc::vstr(v)) {
    if (c == '\0') throw std::runtime_error("NUL byte in SQL value");
    if (c == '\'' || (backslash && c == '\\')) out += c;
    out += c;
  }
  return out + "'";
}

void write_file(const std::string& path, const std::string& body) {
  const std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << body;
    f.close();
    if (!f) throw std::runtime_error("cannot write " + path);
  }
  std::filesystem::rename(tmp, path);
}
'''

ENTITY_HELPER = r'''
// `record`: element name (xml) or dotted path (json/jsonl/yaml) selecting the records.
std::vector<gc::row> read_entities(const std::string& path, const std::string& format,
                                   const std::string& record) {
  const std::string text = entityeditor::read_text(path);
  std::vector<entityeditor::Row> in;
  const bool delimited = format == "csv" || format == "tsv";
  if (delimited) {
    entityeditor::CsvOptions o; o.lossless = true;   // "00123" and "1.50" stay text; quoted fields are always text
    if (format == "tsv") o.delim = '\t';
    in = entityeditor::parse_csv(text, o);
  } else if (format == "xml") {
    entityeditor::XmlOptions o; o.record = record; in = entityeditor::parse_xml(text, o);
  } else if (format == "json" || format == "jsonl" || format == "yaml") {
    entityeditor::TreeOptions o; o.path = record;
    in = format == "json" ? entityeditor::parse_json(text, o)
       : format == "jsonl" ? entityeditor::parse_jsonl(text, o) : entityeditor::parse_yaml(text, o);
  } else {
    in = entityeditor::parse_as(format, text);
  }
  std::vector<gc::row> out;
  for (const auto& r : in) {
    std::map<std::string, entityeditor::Value> ordered(r.begin(), r.end());
    gc::row row;
    for (const auto& kv : ordered) {
      gc::value v = std::visit([&](const auto& x) -> gc::value {
        using X = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<X, long long>) return gc::value(static_cast<std::int64_t>(x));
        else if constexpr (std::is_same_v<X, std::string>) return gc::value(x);
        else return gc::value(x);
      }, kv.second);
      row.emplace_back(kv.first, std::move(v));
    }
    out.push_back(std::move(row));
  }
  return out;
}
'''

WEBTABLE_HELPER = r'''
std::vector<gc::row> read_webtable(const std::string& path) {
  webtable::Table table;
  if (!table.load_file(path)) throw std::runtime_error("cannot open " + path);
  std::vector<gc::row> out;
  table.iterate([&](webtable::Record& rec) {
    gc::row row;
    for (webtable::Field* f : rec.fields) {
      const bool numeric = dynamic_cast<webtable::IntegerField*>(f) ||
          dynamic_cast<webtable::UnsignedField*>(f) || dynamic_cast<webtable::DecimalField*>(f);
      row.emplace_back(f->name, numeric ? typed(f->textValue) : gc::value(f->textValue));
    }
    out.push_back(std::move(row));
  });
  return out;
}
'''

UDB_HELPER = r'''
std::vector<gc::row> drain(udb::RecordStream& stream) {
  std::vector<gc::row> out;
  udb::Row in;
  while (stream.next(in)) {
    std::map<std::string, udb::Value> ordered(in.begin(), in.end());
    gc::row row;
    for (const auto& kv : ordered)
      row.emplace_back(kv.first, std::visit([](const auto& x) -> gc::value {
        using X = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<X, int> || std::is_same_v<X, long long>)
          return gc::value(static_cast<std::int64_t>(x));
        else if constexpr (std::is_same_v<X, std::string>) return typed(x);
        else return gc::value(x);
      }, kv.second));
    out.push_back(std::move(row));
  }
  return out;
}
'''


def signature(m):
    return ", ".join(f"{TYPES[p['type']][0]} p_{p['name']}" for p in m["params"])


def emit_header(spec, uses):
    meta, cname = spec["metadata"], class_name(spec)
    name, kind = meta["name"], meta["kind"]
    methods = spec["publish"]["abi"]["methods"]
    incs = [f'#include "{HEADER_FILES[k][0]}"' for k in INCLUDE_ORDER if uses[k]]
    incs += ["#include <cppux/abi/component.hpp>"]
    incs += [f"#include <{h}>" for h in ("array", "cstdint", "map", "memory", "string",
                                         "string_view", "vector")]
    sigs = "\n".join(
        f'    {{"{m["name"]}", "{cpp_escape(m.get("signature", ""))}", '
        f'{"true" if m.get("async") else "false"}}},' for m in methods)
    members = []
    for b in spec["backends"]:
        t = "mapdb::store" if b["driver"] == "mapdb" else "udb::UniversalDatabase"
        members.append(f"  std::unique_ptr<{t}> be_{b['name']};")
    for m in methods:
        members.append(f"  cppux::value {m['name']}_impl({signature(m)});")
    nl = "\n"
    return f"""// {name}.hpp - generated by gen_data_component.py. DO NOT EDIT.
// {name} v{one_line(meta['version'])} ({kind})
#pragma once

{nl.join(incs)}

struct {cname} : cppux::abi::{kind}<{cname}> {{
  static constexpr std::string_view kind_name = "{kind.replace('_component', '')}";
  static constexpr std::string_view name      = "{name}";
  static constexpr std::string_view version   = "{cpp_escape(meta['version'])}";

  static constexpr std::array<cppux::abi::method_sig, {len(methods)}> methods = {{{{
{sigs}
  }}}};

  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn resume);

private:
  bool ready_ = false;
  std::string error_ = "component is not initialized";
{nl.join(members)}
}};
"""


def fetch_lines(s, m, drivers):
    sn, st = s["name"], s["type"]
    what = f"method '{m['name']}' source '{sn}'"
    target = f'src["{sn}"]'
    if st == "literal":
        return [f'  {target} = {{ gc::row{{ {{"value", {literal_value(s["value"])}}} }} }};']
    if st == "env":
        return [f'  {target} = {{ gc::row{{ {{"value", gc::value(env_value({lit(s["var"])}))}} }} }};']
    if st == "abi":
        key = s.get("abi_method") or sn
        return [f'  {target} = {{ gc::row{{ {{"value", gc::value(p_{key})}} }} }};']
    if st == "file":
        reader = ("read_webtable(path)" if s["format"] == "webtable"
                  else f'read_entities(path, "{s["format"]}", {lit(s.get("record") or "")})')
        return (["  {"] + ["  " + x for x in path_lines(s["path_template"], m["params"], what)]
                + [f"    {target} = {reader};", "  }"])
    be, drv = s["backend"], drivers[s["backend"]]
    body = sql_lines(s["sql"], s.get("params"), m["params"], drv == "mysql", what)
    return (["  {"] + ["  " + x for x in body]
            + [f"    {target} = drain(*be_{be}->query(sql));", "  }"])


def result_lines(plan):
    """Return statement, typed by the leading return type in the signature."""
    ret = re.search(r"->\s*(\w+)", str(plan["method"].get("signature", "")))
    ret = ret.group(1).lower() if ret else "string"
    if ret == "bool":
        return ["  return cppux::value(true);"]
    if ret == "number":
        return ["  return cppux::value(std::stod(out));"]
    return ["  return cppux::value(out);"]


def emit_method(spec, cname, plan):
    m = plan["method"]
    drivers = {b["name"]: b["driver"] for b in spec["backends"]}
    sources = {s["name"]: s for s in spec["sources"]}
    lines = [f"cppux::value {cname}::{m['name']}_impl({signature(m)}) {{"]
    upd = m.get("update")
    if upd:
        drv = drivers[upd["backend"]]
        lines += sql_lines(upd["sql"], upd.get("params"), m["params"], drv == "mysql",
                           f"method '{m['name']}' update")
        lines += [f"  be_{upd['backend']}->query(sql);", "  return cppux::value(true);", "}"]
        return "\n".join(lines)
    lines.append("  std::map<std::string, std::vector<gc::row>> src;")
    for sn in plan["sources"]:
        lines += fetch_lines(sources[sn], m, drivers)
    if not plan["transform"]:
        # no transform: return the fetched rows as JSON
        if not plan["sources"]:
            lines += [f'  return failure("{m["name"]}: no sources, transform or update configured");',
                      "}"]
            return "\n".join(lines)
        lines.append('  std::string out = "{";')
        for i, sn in enumerate(plan["sources"]):
            key = ("," if i else "") + f'"{sn}":'
            lines.append(f'  out += {lit(key)} + emit_rows(src["{sn}"], "json");')
        lines += ['  out += "}";', "  return cppux::value(out);", "}"]
        return "\n".join(lines)
    t = plan["transform"]
    lines.append("  std::string out;")
    lines += template_lines(plan["nodes"], t["output_format"],
                            {p["name"] for p in m["params"]},
                            {sn: sources[sn]["type"] for sn in plan["sources"]},
                            f"method '{m['name']}' transform '{t['name']}'")
    if plan["write"]:
        fo = spec["publish"]["file_output"]
        lines.append("  {")
        lines += ["  " + x for x in path_lines(fo["path_template"], m["params"], "file_output")]
        lines += ["    write_file(path, out);", "  }"]
    lines += result_lines(plan) + ["}"]
    return "\n".join(lines)


def emit_impl(spec, uses, plans=None):
    plans = plan_methods(spec) if plans is None else plans
    cname, name = class_name(spec), spec["metadata"]["name"]
    helpers = HELPERS
    helpers += ENTITY_HELPER if uses["entity_editor"] else ""
    helpers += WEBTABLE_HELPER if uses["webtable"] else ""
    helpers += UDB_HELPER if uses["universal_db"] else ""
    helpers += "\n}  // namespace\n"

    init = []
    for b in spec["backends"]:
        if b["driver"] == "mapdb":
            init.append(f"    be_{b['name']} = std::make_unique<mapdb::store>(expand_env({lit(b['uri'])}));")
        else:
            init.append(f"    be_{b['name']} = std::make_unique<udb::UniversalDatabase>("
                        f"\"{b['driver']}\", expand_env({lit(b['uri'])}));")

    sync, asyn = [], []
    for plan in plans:
        m = plan["method"]
        is_async = bool(m.get("async"))
        n = len(m["params"])
        args = ", ".join(f"{TYPES[p['type']][1]}(a[{i}])" for i, p in enumerate(m["params"]))
        block = [f'  if (m == "{m["name"]}") {{']
        if is_async:
            block.append('    if (!ready_) { resume(cppux::value::null(), error_); return; }')
            if n:
                block.append(f'    if (n < {n}) {{ resume(cppux::value::null(), "missing arguments"); return; }}')
            block += ["    cppux::value result;",
                      "    try {",
                      f"      result = {m['name']}_impl({args});",
                      "    } catch (const std::exception& e) {",
                      "      resume(cppux::value::null(), e.what()); return;",
                      "    }",
                      '    resume(result, ""); return;', "  }"]
            asyn += block
        else:
            block.append("    if (!ready_) return failure(error_);")
            if n:
                block.append(f'    if (n < {n}) return failure("missing arguments");')
            block += [f"    try {{ return {m['name']}_impl({args}); }}",
                      "    catch (const std::exception& e) { return failure(e.what()); }", "  }"]
            sync += block

    nl = "\n"
    includes = ["cmath", "cstdio", "cstdlib", "ctime", "filesystem", "fstream", "iomanip",
                "sstream", "stdexcept", "type_traits", "variant"]
    return f"""// {name}.cpp - generated by gen_data_component.py. DO NOT EDIT.
#include "{name}.hpp"
{nl.join(f'#include <{h}>' for h in includes)}

{helpers}
int {cname}::on_load() {{ return 0; }}

int {cname}::on_init() {{
  ready_ = false;
  try {{
{nl.join(init)}
  }} catch (const std::exception& e) {{
    error_ = e.what();
    return 1;
  }}
  ready_ = true;
  return 0;
}}

void {cname}::on_unload() {{
  ready_ = false;
{nl.join(f"  be_{b['name']}.reset();" for b in spec['backends'])}
}}

bool {cname}::probe() {{ return ready_; }}

cppux::value {cname}::invoke(std::string_view m, const cppux::value* a, size_t n) {{
  (void)a; (void)n;
{nl.join(sync)}
  return unsupported(m);
}}

void {cname}::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                           cppux::resume_fn resume) {{
  (void)a; (void)n;
{nl.join(asyn)}
  resume(cppux::value::null(), "unsupported: " + std::string(m));
}}

{(nl + nl).join(emit_method(spec, cname, p) for p in plans)}
"""


def emit_abi_bridge(spec):
    cname, name = class_name(spec), spec["metadata"]["name"]
    # CPPUX_EXPORT_COMPONENT already defines the identity and lifecycle symbols,
    # so CX_PLUGIN must not be added as well.
    exports = [f"CPPUX_EXPORT_COMPONENT({cname})"]
    for m in spec["publish"]["abi"]["methods"]:
        exports.append(f"CPPUX_EXPORT_{'ASYNC' if m.get('async') else 'SYNC'}({m['name']})")
    nl = "\n"
    return f"""// {name}_abi.cpp - generated cppux ABI bridge
#include "{name}.hpp"

{nl.join(exports)}
"""


def emit_describe_json(spec, uses):
    meta = spec["metadata"]
    methods = {m["name"]: {"signature": m.get("signature", ""),
                           "async": bool(m.get("async")),
                           "sources": m["sources"],
                           "transform": m.get("transform"),
                           "params": m["params"]}
               for m in spec["publish"]["abi"]["methods"]}
    doc = {"abi": 1, "name": meta["name"], "version": meta["version"], "kind": meta["kind"],
           "description": str(meta.get("description") or "").strip(),
           "subsystems": [k for k in INCLUDE_ORDER if uses[k]], "methods": methods}
    return json.dumps(doc, indent=2, default=str) + "\n"


def emit_cmake(spec, uses):
    meta, build = spec["metadata"], spec["build"]
    name = meta["name"]
    ver = re.match(r"\d+(\.\d+){0,3}", meta["version"])
    ver_clause = f" VERSION {ver.group(0)}" if ver else ""
    lib = {"static": "STATIC", "shared": "SHARED", "cxb_vm": "MODULE"}[build["output_type"]]
    bundled = set(HEADER_FILES) | set(h[0][:-4] for h in HEADER_FILES.values()) | {"cppux"}
    deps = [d for d in dict.fromkeys(build["dependencies"]) if d not in bundled]
    find = "\n".join(f"find_package({d} REQUIRED)" for d in deps)
    link = "".join(f" {d}::{d}" for d in deps)

    sqlite = ""
    if uses["universal_db"]:
        # universal_db.hpp compiles its SQLite driver whenever sqlite3.h is found
        required = " REQUIRED" if any(b["driver"] == "sqlite" for b in spec["backends"]) else ""
        sqlite = f"""find_package(SQLite3{required})
if(SQLite3_FOUND)
  target_include_directories({name} PRIVATE ${{SQLite3_INCLUDE_DIRS}})
  target_link_libraries({name} PRIVATE ${{SQLite3_LIBRARIES}})
endif()
"""
    flags = "".join(f'\ntarget_compile_options({name} PRIVATE "{cpp_escape(f)}")'
                    for f in build["extra_flags"])
    return f"""# Generated by gen_data_component.py
cmake_minimum_required(VERSION 3.18)
project({name}{ver_clause} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# pass -DCPPUX_SOURCE_DIR=<gen_desktop>/cppux-package/cppux, or install cppux
if(CPPUX_SOURCE_DIR)
  add_subdirectory(${{CPPUX_SOURCE_DIR}} cppux EXCLUDE_FROM_ALL)
else()
  find_package(cppux REQUIRED)
endif()
{find}

add_library({name} {lib} {name}.cpp {name}_abi.cpp)
target_include_directories({name} PRIVATE ${{CMAKE_CURRENT_SOURCE_DIR}})
if(MSVC)
  target_compile_options({name} PRIVATE /utf-8)
endif(){flags}
target_link_libraries({name} PRIVATE cppux::cppux{link})
{sqlite}
install(TARGETS {name}
    LIBRARY DESTINATION lib/cppux
    ARCHIVE DESTINATION lib/cppux
    RUNTIME DESTINATION bin)
install(FILES describe.json DESTINATION lib/cppux)
"""


def script_name(spec):
    return "build.bat" if spec["build"]["compiler"] == "msvc" else "build.sh"


def emit_build_script(spec):
    build = spec["build"]
    config, compiler = build["configuration"], build["compiler"]
    if compiler == "msvc":
        args = subprocess.list2cmdline(build["cmake_args"])
        return f"""@echo off
REM Generated build script (MSVC / Windows)
cmake -S . -B build -G "Visual Studio 17 2022" {args} %* || exit /b 1
cmake --build build --config {config} --parallel || exit /b 1
"""
    cc, cxx = {"gcc": ("gcc", "g++"), "clang": ("clang", "clang++")}[compiler]
    args = " ".join(shlex.quote(a) for a in build["cmake_args"])
    return f"""#!/usr/bin/env bash
# Generated build script ({compiler} / {build['target']})
set -euo pipefail
cd "$(dirname "$0")"
CC={cc} CXX={cxx} cmake -S . -B build -DCMAKE_BUILD_TYPE={config} {args} "$@"
cmake --build build --parallel
"""


# ============================================================================
# GENERATION & BUILD
# ============================================================================

def find_headers(uses):
    here = Path(__file__).resolve().parent
    found = {}
    # universal_db.hpp includes entity_editor.hpp itself, so it must travel with it
    wanted = dict(uses, entity_editor=uses["entity_editor"] or uses["universal_db"])
    for key in INCLUDE_ORDER:
        if not wanted[key]:
            continue
        for candidate in HEADER_FILES[key]:
            if (here / candidate).is_file():
                found[HEADER_FILES[key][0]] = here / candidate
                break
        else:
            fail(f"bundled header {HEADER_FILES[key][0]} not found next to {Path(__file__).name}")
    return found


def render_files(spec):
    """Everything is validated and rendered before anything is written."""
    name = spec["metadata"]["name"]
    uses = analyze_subsystems(spec)
    plans = plan_methods(spec)
    return uses, {
        f"{name}.hpp": emit_header(spec, uses),
        f"{name}.cpp": emit_impl(spec, uses, plans),
        f"{name}_abi.cpp": emit_abi_bridge(spec),
        "describe.json": emit_describe_json(spec, uses),
        "CMakeLists.txt": emit_cmake(spec, uses),
        script_name(spec): emit_build_script(spec),
    }


def generate(spec, out_dir, verbose=False):
    uses, files = render_files(spec)
    headers = find_headers(uses)
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    if verbose:
        for k in INCLUDE_ORDER:
            print(f"    {HEADER_FILES[k][0]:<22} {'USED' if uses[k] else '--'}")
    for fname, content in files.items():
        path = out_dir / fname
        path.write_text(content, encoding="utf-8",
                        newline="\r\n" if fname.endswith(".bat") else "\n")
        if fname.endswith(".sh"):
            path.chmod(0o755)
        print(f"  [emit] {path}")
    for fname, source in headers.items():
        dest = out_dir / fname
        if dest.resolve() != source.resolve():
            shutil.copyfile(source, dest)
            print(f"  [copy] {dest}")
    return out_dir


def run_build(out_dir, spec, cppux_source=None):
    script = script_name(spec)
    host = {"win32": "windows", "darwin": "macos"}.get(sys.platform, "linux")
    if spec["build"]["target"] != host:
        fail(f"cannot build a {spec['build']['target']} target on a {host} host "
             f"(no cross toolchain is configured)")
    cmd = ["cmd", "/c", script] if script.endswith(".bat") else ["bash", script]
    if cppux_source:
        cmd.append(f"-DCPPUX_SOURCE_DIR={Path(cppux_source).resolve()}")
    print(f"\n=== Building in {out_dir} ===")
    try:
        return subprocess.call(cmd, cwd=out_dir)
    except OSError as e:
        fail(f"cannot run the build script: {e}")


# ============================================================================
# CLI
# ============================================================================

def main(argv=None):
    ap = argparse.ArgumentParser(description="Emit C++ cppux components from YAML")
    ap.add_argument("spec", help="YAML component definition file")
    ap.add_argument("-o", "--out", help="output directory (default gen/<name>)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--emit-only", action="store_true", help="emit sources only")
    mode.add_argument("--build", action="store_true", help="emit then build")
    ap.add_argument("--target", choices=sorted(VALID_TARGETS))
    ap.add_argument("--compiler", choices=sorted(VALID_COMPILERS))
    ap.add_argument("--configuration", choices=sorted(VALID_CONFIGS))
    ap.add_argument("--output-type", choices=sorted(VALID_OUTPUT))
    ap.add_argument("--cppux-source", help="path to the cppux library sources")
    ap.add_argument("--clean", action="store_true", help="remove the build dir first")
    ap.add_argument("--dry-run", action="store_true", help="validate and list files only")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args(argv)

    spec = load_spec(args.spec, vars(args))
    name = spec["metadata"]["name"]
    out_dir = Path(args.out) if args.out else Path("gen") / name
    print(f"[gen_data_component] {name} v{spec['metadata']['version']} -> {out_dir}")

    if args.dry_run:
        uses, files = render_files(spec)
        print("[dry-run] would write:", ", ".join(list(files) + list(find_headers(uses))))
        return

    if args.clean and (out_dir / "build").is_dir():
        shutil.rmtree(out_dir / "build")
    generate(spec, out_dir, verbose=args.verbose)
    if args.build:
        sys.exit(run_build(out_dir, spec, args.cppux_source))
    print("\nGeneration complete.")


if __name__ == "__main__":
    main()
