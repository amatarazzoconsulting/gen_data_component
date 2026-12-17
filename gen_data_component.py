#!/usr/bin/env python3
"""
gen_data_component.py — GenContainer Component Builder (corrected)
==================================================================

Reads a YAML component definition, analyzes required GenContainer subsystems,
emits a complete C++ cppux plugin (header, impl, ABI bridge, describe.json,
CMakeLists.txt, build script) and optionally invokes the platform build chain.

Emitted #include filenames:
    gencontainer.hpp   mapdb_store.hpp   universal_db.hpp
    entity_editor.hpp  webtable_system.hpp
"""

import argparse
import json
import re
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

SUBSYSTEM_HEADERS = {
    "gencontainer":  "gencontainer.hpp",
    "mapdb":         "mapdb_store.hpp",
    "universal_db":  "universal_db.hpp",
    "entity_editor": "entity_editor.hpp",
    "webtable":      "webtable_system.hpp",
}
INCLUDE_ORDER = ["gencontainer", "mapdb", "universal_db", "entity_editor", "webtable"]

UDB_DRIVERS = {"memory", "sqlite", "mysql", "postgresql", "oracle",
               "csv", "json", "xml", "yaml", "ini"}
VALID_DRIVERS = UDB_DRIVERS | {"mapdb"}
ENTITY_FORMATS = {"csv", "json", "xml", "yaml", "ini"}
VALID_FILE_FORMATS = ENTITY_FORMATS | {"webtable"}

# Enum values must match gencontainer.hpp exactly.
VALID_SYNC     = {"off", "text_to_db", "db_to_text", "two_way"}
VALID_EVICTION = {"none", "lru", "fifo"}
VALID_OVERFLOW = {"evict", "spill", "stream", "throw_error"}

VALID_KINDS = {"plugin_component", "service_component", "widget_component",
               "source_component", "library_component"}
VALID_TARGETS = {"linux", "windows", "macos"}
VALID_COMPILERS = {"gcc", "clang", "msvc"}
VALID_CONFIGS = {"Debug", "Release", "RelWithDebInfo", "MinSizeRel"}
VALID_OUTPUT = {"static", "shared", "cxb_vm"}

CPPUX_ABI_INCLUDE = "<cppux/abi/component.hpp>"
CPPUX_SDK_INCLUDE = "<cppux/plugin_sdk.h>"

YAML_TO_CPP_TYPE = {
    "string":  ("std::string", "cppux::as_string"),
    "integer": ("int64_t",     "cppux::as_number_int"),
    "number":  ("double",      "cppux::as_number"),
    "boolean": ("bool",        "cppux::as_bool"),
}


# ============================================================================
# C++ STRING UTILITIES
# ============================================================================

def cpp_escape(s):
    """Escape for a C++ string literal. Uses octal for control chars to avoid
    the \\xNN-then-hex-digit ambiguity."""
    if not isinstance(s, str):
        s = str(s)
    out = []
    for ch in s:
        if ch == '\\':   out.append('\\\\')
        elif ch == '"':  out.append('\\"')
        elif ch == '\n': out.append('\\n')
        elif ch == '\r': out.append('\\r')
        elif ch == '\t': out.append('\\t')
        elif ord(ch) < 0x20: out.append(f'\\{ord(ch):03o}')  # 3-digit octal, unambiguous
        else: out.append(ch)
    return ''.join(out)


def cpp_raw_string(s, tag="CPP"):
    return f'R"{tag}({s}){tag}"'


# ============================================================================
# NAME HELPERS
# ============================================================================

def class_name(spec):
    raw = re.sub(r'[^0-9A-Za-z_]', '_', spec["metadata"]["name"])
    if raw and raw[0].isdigit():
        raw = "_" + raw
    return "".join(w.capitalize() for w in raw.split("_")) or "Component"


def cpp_kind_base(kind):
    return kind  # alias names match the kind strings


# ============================================================================
# LOADING & VALIDATION
# ============================================================================

def _uniq(names, what):
    seen = set()
    for n in names:
        if n in seen:
            sys.exit(f"Error: duplicate {what} '{n}'")
        seen.add(n)


def load_spec(path):
    p = Path(path)
    if not p.exists():
        sys.exit(f"Error: definition file not found: {path}")
    with open(p, "r") as f:
        spec = yaml.safe_load(f) or {}

    meta = spec.get("metadata", {})
    name = meta.get("name")
    if not name:
        sys.exit("Error: metadata.name is required")
    if not re.match(r'^[A-Za-z_][A-Za-z0-9_]*$', name):
        sys.exit(f"Error: metadata.name '{name}' must be a valid identifier "
                 f"(letters, digits, underscore; not starting with a digit)")
    if not meta.get("version"):
        sys.exit("Error: metadata.version is required")
    if meta.get("kind") not in VALID_KINDS:
        sys.exit(f"Error: metadata.kind must be one of {sorted(VALID_KINDS)}")

    # build enums (with defaults)
    build = spec.setdefault("build", {})
    build.setdefault("target", "linux")
    build.setdefault("compiler", "gcc")
    build.setdefault("configuration", "Release")
    build.setdefault("output_type", "shared")
    if build["target"] not in VALID_TARGETS:
        sys.exit(f"Error: build.target must be one of {sorted(VALID_TARGETS)}")
    if build["compiler"] not in VALID_COMPILERS:
        sys.exit(f"Error: build.compiler must be one of {sorted(VALID_COMPILERS)}")
    if build["configuration"] not in VALID_CONFIGS:
        sys.exit(f"Error: build.configuration must be one of {sorted(VALID_CONFIGS)}")
    if build["output_type"] not in VALID_OUTPUT:
        sys.exit(f"Error: build.output_type must be one of {sorted(VALID_OUTPUT)}")

    backends = spec.get("backends", []) or []
    sources  = spec.get("sources", []) or []
    transforms = spec.get("transforms", []) or []
    methods  = spec.get("publish", {}).get("abi", {}).get("methods", []) or []

    _uniq([b["name"] for b in backends], "backend")
    _uniq([s["name"] for s in sources], "source")
    _uniq([t["name"] for t in transforms], "transform")
    _uniq([m["name"] for m in methods], "method")

    backend_driver = {}
    for b in backends:
        drv = (b.get("driver") or "").lower()
        if drv not in VALID_DRIVERS:
            sys.exit(f"Error: backend '{b['name']}' has unknown driver '{drv}'")
        backend_driver[b["name"]] = drv

    source_names = {s["name"] for s in sources}
    transform_names = {t["name"] for t in transforms}

    for s in sources:
        stype = (s.get("type") or "").lower()
        if stype == "sql":
            be = s.get("backend")
            if be not in backend_driver:
                sys.exit(f"Error: source '{s['name']}' references unknown backend '{be}'")
            if backend_driver[be] == "mapdb":
                sys.exit(f"Error: sql source '{s['name']}' requires a Universal DB "
                         f"backend (mapdb has no SQL query engine)")
        elif stype == "file":
            fmt = (s.get("format") or "").lower()
            if fmt not in VALID_FILE_FORMATS:
                sys.exit(f"Error: file source '{s['name']}' has invalid format '{fmt}'")
            if fmt == "webtable":
                sync = (s.get("sync") or "off").lower()
                if sync not in VALID_SYNC:
                    sys.exit(f"Error: source '{s['name']}' has invalid sync '{sync}' "
                             f"(valid: {sorted(VALID_SYNC)})")
        elif stype not in ("abi", "literal", "env"):
            sys.exit(f"Error: source '{s['name']}' has unknown type '{stype}'")

    for t in transforms:
        for inp in t.get("inputs", []) or []:
            if inp not in source_names:
                sys.exit(f"Error: transform '{t['name']}' references unknown source '{inp}'")

    for m in methods:
        for sn in m.get("sources", []) or []:
            if sn not in source_names:
                sys.exit(f"Error: method '{m['name']}' references unknown source '{sn}'")
        tr = m.get("transform")
        if tr and tr not in transform_names:
            sys.exit(f"Error: method '{m['name']}' references unknown transform '{tr}'")
        upd = m.get("update")
        if upd:
            if m.get("async"):
                sys.exit(f"Error: method '{m['name']}' cannot be both async and update")
            if upd.get("backend") not in backend_driver:
                sys.exit(f"Error: method '{m['name']}' update references unknown "
                         f"backend '{upd.get('backend')}'")

    mem = spec.get("memory") or {}
    if mem:
        ev = (mem.get("eviction") or "lru").lower()
        ov = (mem.get("on_overflow") or "spill").lower()
        if ev not in VALID_EVICTION:
            sys.exit(f"Error: memory.eviction must be one of {sorted(VALID_EVICTION)}")
        if ov not in VALID_OVERFLOW:
            sys.exit(f"Error: memory.on_overflow must be one of {sorted(VALID_OVERFLOW)}")

    return spec


# ============================================================================
# SUBSYSTEM ANALYSIS
# ============================================================================

def analyze_subsystems(spec):
    uses = {k: False for k in SUBSYSTEM_HEADERS}

    for b in spec.get("backends", []) or []:
        drv = (b.get("driver") or "").lower()
        if drv == "mapdb":
            uses["mapdb"] = True; uses["gencontainer"] = True
        elif drv in UDB_DRIVERS:
            uses["universal_db"] = True; uses["gencontainer"] = True

    for s in spec.get("sources", []) or []:
        stype = (s.get("type") or "").lower()
        sfmt  = (s.get("format") or "").lower()
        if stype == "file":
            if sfmt == "webtable":
                uses["webtable"] = True
            elif sfmt in ENTITY_FORMATS:
                uses["entity_editor"] = True
            uses["gencontainer"] = True
        elif stype == "abi":
            uses["gencontainer"] = True   # gc::detect used by abi fetcher

    if spec.get("memory"):
        uses["gencontainer"] = True

    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []
    if methods:
        # dispatcher always references gc::row, so any ABI method needs the facade
        uses["gencontainer"] = True
    if spec.get("publish", {}).get("file_output"):
        uses["gencontainer"] = True

    return uses


def build_include_lines(uses):
    lines = []
    for key in INCLUDE_ORDER:
        if uses.get(key):
            lines.append(f'#include "{SUBSYSTEM_HEADERS[key]}"')
    lines.append(f"#include {CPPUX_ABI_INCLUDE}")
    lines += ["#include <array>", "#include <cstdint>", "#include <string_view>",
              "#include <unordered_map>", "#include <vector>", "#include <string>",
              "#include <memory>", "#include <sstream>"]
    return lines


# ============================================================================
# HEADER EMITTER
# ============================================================================

def emit_header(spec, uses):
    meta  = spec["metadata"]
    cname = class_name(spec)
    name  = meta["name"]
    kind  = cpp_kind_base(meta["kind"])
    ver   = meta["version"]
    incs  = build_include_lines(uses)

    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []
    method_sigs = []
    for m in methods:
        async_flag = "true" if m.get("async") else "false"
        sig = cpp_escape(m.get("signature", ""))
        # f-string {{ }} -> single braces: {"name","sig",bool}
        method_sigs.append(f'    {{"{cpp_escape(m["name"])}", "{sig}", {async_flag}}},')
    methods_block = "\n".join(method_sigs)

    backend_members = []
    for b in spec.get("backends", []) or []:
        drv = (b.get("driver") or "").lower()
        if drv == "mapdb":
            backend_members.append(f'  std::unique_ptr<mapdb::store> be_{b["name"]};')
        elif drv in UDB_DRIVERS:
            backend_members.append(f'  std::unique_ptr<udb::UniversalDatabase> be_{b["name"]};')
    backends_block = "\n".join(backend_members)

    # The facade container used by file/webtable/abi sources and the dispatcher.
    gc_member = "  gc::container gc_;" if uses.get("gencontainer") else ""

    fetcher_decls = []
    for s in spec.get("sources", []) or []:
        stype = (s.get("type") or "").lower()
        if stype in ("sql", "file"):
            fetcher_decls.append(
                f'  std::vector<gc::row> fetch_{s["name"]}(const param_map_t& params);')
        elif stype == "abi":
            fetcher_decls.append(
                f'  gc::value fetch_{s["name"]}(const param_map_t& params);')
    fetchers_block = "\n".join(fetcher_decls)

    renderer_decls = []
    for t in spec.get("transforms", []) or []:
        renderer_decls.append(
            f'  std::string render_{t["name"]}(\n'
            f'      const std::unordered_map<std::string, std::vector<gc::row>>& src,\n'
            f'      const param_map_t& params);')
    renderers_block = "\n".join(renderer_decls)

    abi_decls = []
    for m in methods:
        typed = []
        for p in m.get("params", []) or []:
            cpp_t, _ = YAML_TO_CPP_TYPE.get(p.get("type", "string"), YAML_TO_CPP_TYPE["string"])
            typed.append(f"{cpp_t} {p['name']}")
        args = ", ".join(typed)
        if m.get("async"):
            abi_decls.append(f'  void {m["name"]}_impl({args}, cppux::resume_fn resume);')
        else:
            abi_decls.append(f'  cppux::value {m["name"]}_impl({args});')
    abi_block = "\n".join(abi_decls)

    uses_facade = "true" if uses.get("gencontainer") else "false"
    subsystem_list = ", ".join(k for k in INCLUDE_ORDER if uses.get(k)) or "none"
    kind_short = kind.replace("_component", "")

    return f'''// ============================================================================
// {name}.hpp  —  auto-generated by gen_data_component.py
// Component: {name} v{ver}  ({kind})
// Subsystems: {subsystem_list}
// DO NOT EDIT BY HAND — regenerate from {name}.yaml
// ============================================================================
#pragma once

{chr(10).join(incs)}

struct {cname} : cppux::abi::{kind}<{cname}> {{
  static constexpr std::string_view kind_name = "{kind_short}";
  static constexpr std::string_view name      = "{cpp_escape(name)}";
  static constexpr std::string_view version   = "{cpp_escape(ver)}";
  static constexpr bool uses_gencontainer     = {uses_facade};

  using param_map_t = std::unordered_map<std::string, std::string>;

  // Nested braced-init is the correct aggregate form for std::array.
  static constexpr std::array<cppux::abi::method_sig, {len(methods)}> methods = {{{{
{methods_block}
  }}}};

  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn resume);

private:
{gc_member if gc_member else "  // no facade container"}
{backends_block if backends_block else "  // no backends"}

{fetchers_block if fetchers_block else "  // no sources"}

{renderers_block if renderers_block else "  // no transforms"}

{abi_block if abi_block else "  // no abi methods"}

  static std::string substitute_named(std::string s, const std::string& key,
                                      const std::string& value);
}};
'''


# ============================================================================
# IMPL EMITTER
# ============================================================================

def emit_impl(spec, uses):
    meta  = spec["metadata"]
    cname = class_name(spec)
    name  = meta["name"]

    init_lines = []
    for b in spec.get("backends", []) or []:
        drv = (b.get("driver") or "").lower()
        uri = cpp_escape(b.get("uri", ""))
        if drv == "mapdb":
            init_lines.append(f'  be_{b["name"]} = std::make_unique<mapdb::store>("{uri}");')
        elif drv in UDB_DRIVERS:
            init_lines.append(
                f'  be_{b["name"]} = std::make_unique<udb::UniversalDatabase>("{cpp_escape(drv)}", "{uri}");')
    init_block = "\n".join(init_lines)

    mem = spec.get("memory") or {}
    mem_lines = []
    if mem:
        mem_lines.append("  gc::memory_policy pol;")
        for key in ("budget_bytes", "cache_rows", "map_capacity_bytes", "join_budget_bytes"):
            if key in mem:
                mem_lines.append(f"  pol.{key} = {int(mem[key])};")
        ev = (mem.get("eviction") or "lru").lower()
        ov = (mem.get("on_overflow") or "spill").lower()
        mem_lines.append(f"  pol.eviction = gc::eviction::{ev};")
        mem_lines.append(f"  pol.on_overflow = gc::overflow::{ov};")
        mem_lines.append("  gc_.memory(pol);")   # apply policy to the facade
    mem_block = "\n".join(mem_lines)

    # ---- source fetchers ----
    fetcher_impls = []
    for s in spec.get("sources", []) or []:
        sname = s["name"]
        stype = (s.get("type") or "").lower()
        if stype == "sql":
            be  = s.get("backend", "")
            sql = s.get("sql", "").strip()
            fetcher_impls.append(f'''
std::vector<gc::row> {cname}::fetch_{sname}(const param_map_t& params) {{
  std::string sql = {cpp_raw_string(sql)};
  for (const auto& kv : params)
    sql = substitute_named(sql, ":" + kv.first, kv.second);
  std::vector<gc::row> out;
  if (be_{be}) {{
    auto stream = be_{be}->query(sql);
    udb::Row ur;
    while (stream->next(ur)) {{
      gc::row gr;
      for (const auto& kv : ur)
        gr.emplace_back(kv.first, gc::detect(udb::value_to_string(kv.second)));
      out.push_back(std::move(gr));
    }}
  }}
  return out;
}}''')
        elif stype == "file":
            path_tpl = cpp_escape(s.get("path_template", ""))
            fmt  = (s.get("format") or "csv").lower()
            sync = (s.get("sync") or "off").lower()
            if fmt == "webtable":
                body = f'''  gc_.attach_text(path, gc::sync_mode::{sync});
  std::vector<gc::row> out;
  for (const auto& tn : gc_.store().tables())
    gc_.table(tn).scan([&](std::uint64_t, const gc::row& r) {{
      out.push_back(r); return true;
    }});
  return out;'''
            else:
                body = f'''  std::string t = gc_.import_file(path, "{cpp_escape(sname)}");
  std::vector<gc::row> out;
  gc_.table(t).scan([&](std::uint64_t, const gc::row& r) {{
    out.push_back(r); return true;
  }});
  return out;'''
            fetcher_impls.append(f'''
std::vector<gc::row> {cname}::fetch_{sname}(const param_map_t& params) {{
  std::string path = "{path_tpl}";
  // path_template uses single-brace placeholders: {{param}}
  for (const auto& kv : params)
    path = substitute_named(path, "{{" + kv.first + "}}", kv.second);
{body}
}}''')
        elif stype == "abi":
            abi_method = cpp_escape(s.get("abi_method", sname))
            fetcher_impls.append(f'''
gc::value {cname}::fetch_{sname}(const param_map_t& params) {{
  auto it = params.find("{abi_method}");
  return (it != params.end()) ? gc::detect(it->second) : gc::value{{}};
}}''')
    fetchers_block = "\n".join(fetcher_impls)

    # ---- transform renderers ----
    renderer_impls = []
    for t in spec.get("transforms", []) or []:
        tname = t["name"]
        tpl   = t.get("template", "")
        renderer_impls.append(f'''
std::string {cname}::render_{tname}(
    const std::unordered_map<std::string, std::vector<gc::row>>& src,
    const param_map_t& params) {{
  std::string out = {cpp_raw_string(tpl)};
  // templates use double-brace placeholders: {{{{param}}}} / {{{{source.column}}}}
  for (const auto& kv : params)
    out = substitute_named(out, "{{{{" + kv.first + "}}}}", kv.second);
  for (const auto& kv : src)
    for (const auto& row : kv.second)
      for (const auto& col : row)
        out = substitute_named(out,
            "{{{{" + kv.first + "." + col.first + "}}}}", gc::vstr(col.second));
  return out;
}}''')
    renderers_block = "\n".join(renderer_impls)

    # ---- ABI method bodies ----
    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []
    abi_impls = []
    for m in methods:
        mname  = m["name"]
        params = m.get("params", []) or []
        typed = []
        for p in params:
            cpp_t, _ = YAML_TO_CPP_TYPE.get(p.get("type", "string"), YAML_TO_CPP_TYPE["string"])
            typed.append(f"{cpp_t} {p['name']}")
        args = ", ".join(typed)

        pm_lines = []
        for p in params:
            pn, pt = p["name"], p.get("type", "string")
            if pt == "string":
                pm_lines.append(f'  pm["{cpp_escape(pn)}"] = {pn};')
            elif pt == "boolean":
                pm_lines.append(f'  pm["{cpp_escape(pn)}"] = {pn} ? "true" : "false";')
            else:
                pm_lines.append(f'  pm["{cpp_escape(pn)}"] = std::to_string({pn});')
        pm_block = "\n".join(pm_lines)

        src_block = "\n".join(
            f'  src["{cpp_escape(sn)}"] = fetch_{sn}(pm);' for sn in m.get("sources", []) or [])

        transform = m.get("transform")
        if transform:
            render_call = f'  std::string rendered = render_{transform}(src, pm);'
            result_expr = 'cppux::value(gc::detect(rendered))'
        else:
            render_call = '  // no transform configured'
            result_expr = 'cppux::value{}'

        update = m.get("update")
        if update:
            ube  = update.get("backend", "")
            usql = update.get("sql", "").strip()
            abi_impls.append(f'''
cppux::value {cname}::{mname}_impl({args}) {{
  param_map_t pm;
{pm_block}
  std::string sql = {cpp_raw_string(usql)};
  for (const auto& kv : pm)
    sql = substitute_named(sql, ":" + kv.first, kv.second);
  if (be_{ube}) be_{ube}->query(sql);
  return cppux::value(true);
}}''')
        elif m.get("async"):
            abi_impls.append(f'''
void {cname}::{mname}_impl({args}, cppux::resume_fn resume) {{
  param_map_t pm;
{pm_block}
  std::unordered_map<std::string, std::vector<gc::row>> src;
{src_block}
{render_call}
  resume({result_expr}, "");
}}''')
        else:
            abi_impls.append(f'''
cppux::value {cname}::{mname}_impl({args}) {{
  param_map_t pm;
{pm_block}
  std::unordered_map<std::string, std::vector<gc::row>> src;
{src_block}
{render_call}
  return {result_expr};
}}''')
    abi_block = "\n".join(abi_impls)

    # ---- dispatch ----
    dispatch_sync, dispatch_async = [], []
    for m in methods:
        mname  = m["name"]
        params = m.get("params", []) or []
        n_req  = len(params)
        extracts, call_args = [], []
        for i, p in enumerate(params):
            cpp_t, accessor = YAML_TO_CPP_TYPE.get(p.get("type", "string"), YAML_TO_CPP_TYPE["string"])
            extracts.append(f'    {cpp_t} arg_{p["name"]} = {accessor}(a[{i}]);')
            call_args.append(f'arg_{p["name"]}')
        extract_block = "\n".join(extracts)
        call_str = ", ".join(call_args)
        if m.get("async"):
            dispatch_async.append(f'''
  if (m == "{cpp_escape(mname)}") {{
    if (n < {n_req}) {{ resume(cppux::value::null(), "missing arguments"); return; }}
{extract_block}
    {mname}_impl({call_str}, std::move(resume));
    return;
  }}''')
        else:
            dispatch_sync.append(f'''
  if (m == "{cpp_escape(mname)}") {{
    if (n < {n_req}) return cppux::value::null();
{extract_block}
    return {mname}_impl({call_str});
  }}''')
    sync_block  = "\n".join(dispatch_sync)
    async_block = "\n".join(dispatch_async)

    return f'''// ============================================================================
// {name}.cpp  —  auto-generated by gen_data_component.py
// ============================================================================
#include "{name}.hpp"

int {cname}::on_load() {{ return 0; }}

int {cname}::on_init() {{
{mem_block if mem_block else "  // default memory policy"}
{init_block if init_block else "  // no backends to open"}
  return 0;
}}

void {cname}::on_unload() {{ /* facade flushes on destruction */ }}

bool {cname}::probe() {{ return true; }}

cppux::value {cname}::invoke(std::string_view m, const cppux::value* a, size_t n) {{
{sync_block}
  return unsupported(m);   // R4 typed failure (provided by cppux base)
}}

void {cname}::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                           cppux::resume_fn resume) {{
{async_block}
  resume(cppux::value::null(), "unsupported: " + std::string(m));
}}

std::string {cname}::substitute_named(std::string s, const std::string& key,
                                      const std::string& value) {{
  if (key.empty()) return s;   // defensive: avoid infinite loop on empty key
  size_t pos = s.find(key);
  while (pos != std::string::npos) {{
    s.replace(pos, key.size(), value);
    pos = s.find(key, pos + value.size());
  }}
  return s;
}}
{fetchers_block}
{renderers_block}
{abi_block}
'''


# ============================================================================
# ABI BRIDGE / DESCRIBE / CMAKE / BUILD SCRIPT
# ============================================================================

def emit_abi_bridge(spec):
    meta  = spec["metadata"]
    cname = class_name(spec)
    name  = meta["name"]
    ver   = cpp_escape(meta["version"])
    desc  = cpp_escape((meta.get("description") or "").strip())
    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []
    exports = [f"CPPUX_EXPORT_COMPONENT({cname})"]
    for m in methods:
        exports.append(f'CPPUX_EXPORT_{"ASYNC" if m.get("async") else "SYNC"}({m["name"]})')
    return f'''// ============================================================================
// {name}_abi.cpp  —  auto-generated cppux ABI bridge
// ============================================================================
#include {CPPUX_SDK_INCLUDE}
#include "{name}.hpp"

CX_PLUGIN({cname}, "{ver}", "{desc}")

{chr(10).join(exports)}
'''


def emit_describe_json(spec, uses):
    meta = spec["metadata"]
    methods = {}
    for m in spec.get("publish", {}).get("abi", {}).get("methods", []) or []:
        methods[m["name"]] = {
            "signature": m.get("signature", ""),
            "async": bool(m.get("async", False)),
            "sources": m.get("sources", []),
            "transform": m.get("transform"),
            "params": m.get("params", []),
        }
    doc = {
        "abi": 1,
        "name": meta["name"],
        "version": meta["version"],
        "kind": meta["kind"],
        "subsystems": [k for k in INCLUDE_ORDER if uses.get(k)],
        "methods": methods,
    }
    return json.dumps(doc, indent=2, default=str) + "\n"


def emit_cmake(spec, uses):
    meta  = spec["metadata"]
    name  = meta["name"]
    ver   = meta["version"]
    build = spec.get("build", {}) or {}

    lib_kind = {"static": "STATIC", "shared": "SHARED", "cxb_vm": "MODULE"}[build["output_type"]]
    flags_cmake = ";".join(build.get("extra_flags", []))   # CMake list

    subsystem_list = ", ".join(SUBSYSTEM_HEADERS[k] for k in INCLUDE_ORDER if uses.get(k))
    deps = build.get("dependencies", [])
    find_lines = "\n".join(f"find_package({d} REQUIRED)" for d in deps)
    link_lines = "\n    ".join(f"{d}::{d}" for d in deps)

    return f'''# ============================================================================
# CMakeLists.txt  —  auto-generated by gen_data_component.py
# Component: {name} v{ver}
# Subsystem headers used: {subsystem_list or "none"}
# ============================================================================
cmake_minimum_required(VERSION 3.18)
project({name} VERSION {ver})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include_directories(${{CMAKE_CURRENT_SOURCE_DIR}})

{find_lines}
find_package(cppux REQUIRED)

add_library({name} {lib_kind}
    {name}.cpp
    {name}_abi.cpp
)

set(GC_EXTRA_FLAGS "{flags_cmake}")
if(NOT "${{GC_EXTRA_FLAGS}}" STREQUAL "")
    target_compile_options({name} PRIVATE ${{GC_EXTRA_FLAGS}})
endif()

target_link_libraries({name} PUBLIC
    cppux::cppux
    {link_lines}
)

install(TARGETS {name}
    LIBRARY DESTINATION lib/cppux
    ARCHIVE DESTINATION lib/cppux
    RUNTIME DESTINATION bin
)
install(FILES describe.json DESTINATION lib/cppux)
'''


def emit_build_script(spec):
    build    = spec.get("build", {}) or {}
    target   = build.get("target", "linux")
    compiler = build.get("compiler", "gcc")
    config   = build.get("configuration", "Release")
    cmake_args = " ".join(build.get("cmake_args", []))

    if target == "windows" and compiler == "msvc":
        return f'''@echo off
REM Auto-generated build script (MSVC / Windows)
if not exist build mkdir build
cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_BUILD_TYPE={config} {cmake_args}
cmake --build build --config {config} --parallel
echo Build complete. Output in build\\{config}
'''

    cc  = {"gcc": "gcc", "clang": "clang"}.get(compiler, "gcc")
    cxx = {"gcc": "g++", "clang": "clang++"}.get(compiler, "g++")
    return f'''#!/usr/bin/env bash
# Auto-generated build script ({compiler} / {target})
set -euo pipefail
mkdir -p build && cd build
CC={cc} CXX={cxx} cmake .. -DCMAKE_BUILD_TYPE={config} {cmake_args}
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
JOBS="$(echo "$JOBS" | tr -d '[:space:]')"
[ -z "$JOBS" ] && JOBS=4
cmake --build . --parallel "$JOBS"
echo "Build complete. Output in $(pwd)"
'''


# ============================================================================
# GENERATION & BUILD
# ============================================================================

def generate(spec, out_dir, verbose=False):
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    name = spec["metadata"]["name"]
    uses = analyze_subsystems(spec)

    if verbose:
        print(f"[subsystems] {name}:")
        for k in INCLUDE_ORDER:
            print(f"    {SUBSYSTEM_HEADERS[k]:<22} {'USED' if uses.get(k) else '--'}")

    files = {
        out_dir / f"{name}.hpp":     emit_header(spec, uses),
        out_dir / f"{name}.cpp":     emit_impl(spec, uses),
        out_dir / f"{name}_abi.cpp": emit_abi_bridge(spec),
        out_dir / "describe.json":   emit_describe_json(spec, uses),
        out_dir / "CMakeLists.txt":  emit_cmake(spec, uses),
    }
    script = "build.bat" if spec["build"]["target"] == "windows" else "build.sh"
    files[out_dir / script] = emit_build_script(spec)

    for path, content in files.items():
        path.write_text(content)
        if path.name == "build.sh":
            path.chmod(0o755)
        print(f"  [emit] {path}")
    return out_dir


def run_build(out_dir, spec):
    target   = spec["build"]["target"]
    compiler = spec["build"]["compiler"]
    out_dir  = Path(out_dir)
    if target == "windows" and compiler == "msvc":
        cmd = ["cmd", "/c", str(out_dir / "build.bat")]
    else:
        cmd = ["./build.sh"]
    print(f"\n=== Invoking build chain in {out_dir} ===")
    return subprocess.call(cmd, cwd=out_dir)


# ============================================================================
# CLI
# ============================================================================

def main():
    ap = argparse.ArgumentParser(
        description="GenContainer Component Builder — emit C++ cppux components from YAML")
    ap.add_argument("spec", help="YAML component definition file")
    ap.add_argument("-o", "--out", default=None, help="output directory")
    ap.add_argument("--emit-only", action="store_true", help="emit sources only")
    ap.add_argument("--build", action="store_true", help="emit then build")
    ap.add_argument("--target", choices=sorted(VALID_TARGETS))
    ap.add_argument("--compiler", choices=sorted(VALID_COMPILERS))
    ap.add_argument("--configuration", choices=sorted(VALID_CONFIGS))
    ap.add_argument("--output-type", choices=sorted(VALID_OUTPUT))
    ap.add_argument("--clean", action="store_true", help="remove build dir first")
    ap.add_argument("--dry-run", action="store_true", help="print actions without running")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    if args.build and args.emit_only:
        sys.exit("Error: --build and --emit-only are mutually exclusive")

    spec = load_spec(args.spec)
    build = spec["build"]
    if args.target:        build["target"] = args.target
    if args.compiler:      build["compiler"] = args.compiler
    if args.configuration: build["configuration"] = args.configuration
    if args.output_type:   build["output_type"] = args.output_type

    name = spec["metadata"]["name"]
    out_dir = Path(args.out) if args.out else Path("gen") / name

    print(f"[gen_data_component] {name} v{spec['metadata']['version']} -> {out_dir}")

    if args.dry_run:
        uses = analyze_subsystems(spec)
        print("[dry-run] would emit includes:")
        for line in build_include_lines(uses):
            print("   ", line)
        print(f"[dry-run] would {'clean build dir and ' if args.clean else ''}"
              f"{'build' if args.build else 'emit only'}")
        return

    if args.clean:
        import shutil
        bdir = out_dir / "build"
        if bdir.exists():
            shutil.rmtree(bdir)

    generate(spec, out_dir, verbose=args.verbose)

    if args.build:
        sys.exit(run_build(out_dir, spec))

    print("\nGeneration complete.")


if __name__ == "__main__":
    main()
