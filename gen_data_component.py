#!/usr/bin/env python3
"""
gen_data_component.py — GenContainer Component Builder
======================================================

Reads a YAML component definition, analyzes which GenContainer subsystems
are required, emits a complete C++ cppux plugin (header, impl, ABI bridge,
describe.json, CMakeLists.txt, build script) and optionally invokes the
platform build chain (gcc / clang / msvc on Linux / macOS / Windows).

Emitted #include filenames:
    gencontainer.hpp        -> unified facade (gc::container)
    mapdb_store.hpp         -> MapDB native storage
    universal_db.hpp        -> Universal DB drivers
    entity_editor.hpp       -> file import/export
    webtable_system.hpp     -> WebTable text entities + sync

Usage:
    gen_data_component.py DEFINITION.yaml [options]
"""

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

try:
    import yaml
except ImportError:
    sys.exit("Error: PyYAML is required. Install with: pip install pyyaml")


# ============================================================================
# SUBSYSTEM CONFIGURATION
# ============================================================================

SUBSYSTEM_HEADERS = {
    "gencontainer":  "gencontainer.hpp",
    "mapdb":         "mapdb_store.hpp",
    "universal_db":  "universal_db.hpp",
    "entity_editor": "entity_editor.hpp",
    "webtable":      "webtable_system.hpp",
}

INCLUDE_ORDER = [
    "gencontainer", "mapdb", "universal_db",
    "entity_editor", "webtable",
]

UDB_DRIVERS = {
    "memory", "sqlite", "mysql", "postgresql", "oracle",
    "csv", "json", "xml", "yaml", "ini",
}

ENTITY_FORMATS = {"csv", "json", "xml", "yaml", "ini"}

CPPUX_ABI_INCLUDE = "<cppux/abi/component.hpp>"
CPPUX_SDK_INCLUDE = "<cppux/plugin_sdk.h>"


# ============================================================================
# C++ STRING UTILITIES
# ============================================================================

def cpp_escape(s):
    """Escape a string for safe injection into a C++ string literal."""
    if not isinstance(s, str):
        return str(s)
    out = []
    for ch in s:
        if ch == '\\':
            out.append('\\\\')
        elif ch == '"':
            out.append('\\"')
        elif ch == '\n':
            out.append('\\n')
        elif ch == '\r':
            out.append('\\r')
        elif ch == '\t':
            out.append('\\t')
        elif ord(ch) < 0x20:
            out.append(f'\\x{ord(ch):02x}')
        else:
            out.append(ch)
    return ''.join(out)


def cpp_raw_string(s, tag="CPP"):
    """Wrap a string in a C++ raw string literal R"tag(...)tag"."""
    return f'R"{tag}({s}){tag}"'


# ============================================================================
# DEFINITION LOADING & VALIDATION
# ============================================================================

def load_spec(path):
    p = Path(path)
    if not p.exists():
        sys.exit(f"Error: definition file not found: {path}")
    with open(p, "r") as f:
        spec = yaml.safe_load(f) or {}

    meta = spec.get("metadata", {})
    if not meta.get("name"):
        sys.exit("Error: metadata.name is required")
    if not meta.get("version"):
        sys.exit("Error: metadata.version is required")

    valid_kinds = {
        "plugin_component", "service_component", "widget_component",
        "source_component", "library_component",
    }
    if meta.get("kind") not in valid_kinds:
        sys.exit(f"Error: metadata.kind must be one of {sorted(valid_kinds)}")

    # Validate backend references
    backend_names = {b["name"] for b in spec.get("backends", []) or []}
    for s in spec.get("sources", []) or []:
        if s.get("type") == "sql":
            be = s.get("backend")
            if be and be not in backend_names:
                sys.exit(f"Error: source '{s['name']}' references unknown backend '{be}'")

    # Validate transform references
    source_names = {s["name"] for s in spec.get("sources", []) or []}
    transform_names = {t["name"] for t in spec.get("transforms", []) or []}
    for t in spec.get("transforms", []) or []:
        for inp in t.get("inputs", []):
            if inp not in source_names:
                sys.exit(f"Error: transform '{t['name']}' references unknown source '{inp}'")
    for m in spec.get("publish", {}).get("abi", {}).get("methods", []) or []:
        tr = m.get("transform")
        if tr and tr not in transform_names:
            sys.exit(f"Error: method '{m['name']}' references unknown transform '{tr}'")

    return spec


# ============================================================================
# SUBSYSTEM ANALYSIS
# ============================================================================

def analyze_subsystems(spec):
    uses = {k: False for k in SUBSYSTEM_HEADERS}

    for b in spec.get("backends", []) or []:
        driver = (b.get("driver") or "").lower()
        if driver == "mapdb":
            uses["mapdb"] = True
            uses["gencontainer"] = True
        elif driver in UDB_DRIVERS:
            uses["universal_db"] = True
            uses["gencontainer"] = True

    for s in spec.get("sources", []) or []:
        stype = (s.get("type") or "").lower()
        sfmt  = (s.get("format") or "").lower()
        if stype == "file":
            if sfmt == "webtable":
                uses["webtable"] = True
                uses["gencontainer"] = True
            elif sfmt in ENTITY_FORMATS:
                uses["entity_editor"] = True
                uses["gencontainer"] = True

    if spec.get("memory"):
        uses["gencontainer"] = True

    publish = spec.get("publish", {}) or {}
    for m in publish.get("abi", {}).get("methods", []) or []:
        if m.get("sources") or m.get("transform") or m.get("update"):
            uses["gencontainer"] = True
    if publish.get("file_output"):
        uses["gencontainer"] = True

    return uses


def build_include_lines(uses):
    lines = []
    for key in INCLUDE_ORDER:
        if uses.get(key):
            lines.append(f'#include "{SUBSYSTEM_HEADERS[key]}"')
    lines.append(f"#include {CPPUX_ABI_INCLUDE}")
    lines.append("#include <string_view>")
    lines.append("#include <unordered_map>")
    lines.append("#include <vector>")
    lines.append("#include <string>")
    lines.append("#include <memory>")
    lines.append("#include <sstream>")
    return lines


# ============================================================================
# NAME HELPERS
# ============================================================================

def class_name(spec):
    return "".join(w.capitalize() for w in spec["metadata"]["name"].split("_"))


def cpp_kind_base(kind):
    return {
        "plugin_component":  "plugin_component",
        "service_component": "service_component",
        "widget_component":  "widget_component",
        "source_component":  "source_component",
        "library_component": "library_component",
    }[kind]


# Map YAML param types to C++ types and cppux accessor calls
YAML_TO_CPP_TYPE = {
    "string":  ("std::string", "cppux::as_string"),
    "integer": ("int64_t",     "cppux::as_number_int"),
    "number":  ("double",      "cppux::as_number"),
    "boolean": ("bool",        "cppux::as_bool"),
}


# ============================================================================
# HEADER EMITTER
# ============================================================================

def emit_header(spec, uses):
    meta   = spec["metadata"]
    cname  = class_name(spec)
    name   = meta["name"]
    kind   = cpp_kind_base(meta["kind"])
    ver    = meta["version"]
    incs   = build_include_lines(uses)

    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []

    method_sigs = []
    for m in methods:
        async_flag = "true" if m.get("async") else "false"
        sig = cpp_escape(m.get("signature", ""))
        method_sigs.append(f'    {{"{m["name"]}", "{sig}", {async_flag}}},')
    methods_block = "\n".join(method_sigs)

    # Backend members
    backend_members = []
    for b in spec.get("backends", []) or []:
        bname  = b["name"]
        driver = (b.get("driver") or "").lower()
        if driver == "mapdb":
            backend_members.append(
                f'  std::unique_ptr<mapdb::store> be_{bname};')
        elif driver in UDB_DRIVERS:
            backend_members.append(
                f'  std::unique_ptr<udb::UniversalDatabase> be_{bname};')
    backends_block = "\n".join(backend_members)

    # Source fetcher declarations
    fetcher_decls = []
    for s in spec.get("sources", []) or []:
        sname = s["name"]
        stype = (s.get("type") or "").lower()
        if stype in ("sql", "file"):
            fetcher_decls.append(
                f'  std::vector<gc::row> fetch_{sname}(const param_map_t& params);')
        elif stype == "abi":
            fetcher_decls.append(
                f'  gc::value fetch_{sname}(const param_map_t& params);')
    fetchers_block = "\n".join(fetcher_decls)

    # Transform renderer declarations
    renderer_decls = []
    for t in spec.get("transforms", []) or []:
        renderer_decls.append(
            f'  std::string render_{t["name"]}(\n'
            f'      const std::unordered_map<std::string, std::vector<gc::row>>& src,\n'
            f'      const param_map_t& params);')
    renderers_block = "\n".join(renderer_decls)

    # Strongly-typed ABI method declarations
    abi_decls = []
    for m in methods:
        params = m.get("params", []) or []
        typed_args = []
        for p in params:
            cpp_t, _ = YAML_TO_CPP_TYPE.get(p.get("type", "string"),
                                              ("std::string", "cppux::as_string"))
            typed_args.append(f"{cpp_t} {p['name']}")
        args_str = ", ".join(typed_args)

        if m.get("async"):
            abi_decls.append(
                f'  void {m["name"]}_impl({args_str}, cppux::resume_fn resume);')
        else:
            abi_decls.append(
                f'  cppux::value {m["name"]}_impl({args_str});')
    abi_block = "\n".join(abi_decls)

    uses_facade = "true" if uses.get("gencontainer") else "false"
    subsystem_list = ", ".join(k for k in INCLUDE_ORDER if uses.get(k)) or "none"

    return f'''// ============================================================================
// {name}.hpp  —  auto-generated by gen_data_component.py
// Component: {name} v{ver}  ({meta["kind"]})
// Subsystems: {subsystem_list}
// DO NOT EDIT BY HAND — regenerate from {name}.yaml
// ============================================================================
#pragma once

{chr(10).join(incs)}

struct {cname} : cppux::abi::{kind}<{cname}> {{
  static constexpr std::string_view kind_name = "{kind.replace("_component","")}";
  static constexpr std::string_view name      = "{cpp_escape(name)}";
  static constexpr std::string_view version   = "{cpp_escape(ver)}";
  static constexpr bool uses_gencontainer     = {uses_facade};

  using param_map_t = std::unordered_map<std::string, std::string>;

  static constexpr std::array<cppux::abi::method_sig, {len(methods)}> methods = {{{{
{methods_block}
  }}}};

  // ---- lifecycle ----
  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  // ---- dispatch ----
  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn resume);

private:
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

    # Backend initialization
    init_lines = []
    for b in spec.get("backends", []) or []:
        bname  = b["name"]
        driver = (b.get("driver") or "").lower()
        uri    = cpp_escape(b.get("uri", ""))
        if driver == "mapdb":
            init_lines.append(
                f'  be_{bname} = std::make_unique<mapdb::store>("{uri}");')
        elif driver in UDB_DRIVERS:
            init_lines.append(
                f'  be_{bname} = std::make_unique<udb::UniversalDatabase>'
                f'("{cpp_escape(driver)}", "{uri}");')
    init_block = "\n".join(init_lines)

    # Memory policy (lowercase enums)
    mem = spec.get("memory") or {}
    mem_lines = []
    if mem:
        mem_lines.append("  gc::memory_policy pol;")
        if "budget_bytes" in mem:
            mem_lines.append(f"  pol.budget_bytes = {mem['budget_bytes']};")
        if "cache_rows" in mem:
            mem_lines.append(f"  pol.cache_rows = {mem['cache_rows']};")
        if "map_capacity_bytes" in mem:
            mem_lines.append(f"  pol.map_capacity_bytes = {mem['map_capacity_bytes']};")
        if "join_budget_bytes" in mem:
            mem_lines.append(f"  pol.join_budget_bytes = {mem['join_budget_bytes']};")
        ev = (mem.get("eviction") or "lru").lower()
        ov = (mem.get("on_overflow") or "spill").lower()
        mem_lines.append(f"  pol.eviction = gc::eviction::{ev};")
        mem_lines.append(f"  pol.on_overflow = gc::overflow::{ov};")
    mem_block = "\n".join(mem_lines)

    # Source fetcher implementations
    fetcher_impls = []
    for s in spec.get("sources", []) or []:
        sname = s["name"]
        stype = (s.get("type") or "").lower()
        if stype == "sql":
            be    = s.get("backend", "")
            sql   = s.get("sql", "").strip()
            fetcher_impls.append(f'''
std::vector<gc::row> {cname}::fetch_{sname}(const param_map_t& params) {{
  std::string sql = {cpp_raw_string(sql)};
  for (const auto& kv : params)
    sql = substitute_named(sql, ":" + kv.first, kv.second);
  std::vector<gc::row> out;
  if (be_{be}) {{
    auto stream = be_{be}->query(sql);
    gc::row r;
    while (stream->next(r)) out.push_back(r);
  }}
  return out;
}}''')
        elif stype == "file":
            path_tpl = s.get("path_template", "")
            fmt      = (s.get("format") or "csv").lower()
            sync     = s.get("sync", "off")
            fetcher_impls.append(f'''
std::vector<gc::row> {cname}::fetch_{sname}(const param_map_t& params) {{
  std::string path = "{cpp_escape(path_tpl)}";
  for (const auto& kv : params)
    path = substitute_named(path, "{{" + kv.first + "}}", kv.second);
  std::vector<gc::row> out;
  {"// WebTable sync" if fmt == "webtable" else "// File import"}
  {"gc_.attach_text(path, gc::sync_mode::" + sync + ");" if fmt == "webtable" else f'gc_.import_file(path, "{cpp_escape(sname)}");'}
  gc_.scan("{cpp_escape(sname)}", [&](std::uint64_t, const gc::row& r) {{
    out.push_back(r); return true;
  }});
  return out;
}}''')
        elif stype == "abi":
            abi_method = s.get("abi_method", sname)
            fetcher_impls.append(f'''
gc::value {cname}::fetch_{sname}(const param_map_t& params) {{
  auto it = params.find("{cpp_escape(abi_method)}");
  return (it != params.end()) ? gc::detect(it->second) : gc::value{{}};
}}''')
    fetchers_block = "\n".join(fetcher_impls)

    # Transform renderer implementations
    renderer_impls = []
    for t in spec.get("transforms", []) or []:
        tname    = t["name"]
        tpl      = t.get("template", "")
        out_fmt  = t.get("output_format", "json")
        renderer_impls.append(f'''
std::string {cname}::render_{tname}(
    const std::unordered_map<std::string, std::vector<gc::row>>& src,
    const param_map_t& params) {{
  std::string tpl = {cpp_raw_string(tpl)};
  std::string out = tpl;
  // Substitute parameters
  for (const auto& kv : params)
    out = substitute_named(out, "{{{{" + kv.first + "}}}}", kv.second);
  // Substitute source fields
  for (const auto& kv : src)
    for (const auto& row : kv.second)
      for (const auto& col : row)
        out = substitute_named(out,
            "{{{{" + kv.first + "." + col.first + "}}}}",
            gc::vstr(col.second));
  return out;
}}''')
    renderers_block = "\n".join(renderer_impls)

    # Strongly-typed ABI method implementations
    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []
    abi_impls = []
    for m in methods:
        mname  = m["name"]
        params = m.get("params", []) or []
        typed_args = []
        for p in params:
            cpp_t, _ = YAML_TO_CPP_TYPE.get(p.get("type", "string"),
                                              ("std::string", "cppux::as_string"))
            typed_args.append(f"{cpp_t} {p['name']}")
        args_str = ", ".join(typed_args)

        # Build param_map_t from typed args
        pm_lines = []
        for p in params:
            pn = p["name"]
            pt = p.get("type", "string")
            if pt == "string":
                pm_lines.append(f'  pm["{cpp_escape(pn)}"] = {pn};')
            elif pt == "boolean":
                pm_lines.append(f'  pm["{cpp_escape(pn)}"] = {pn} ? "true" : "false";')
            else:
                pm_lines.append(f'  pm["{cpp_escape(pn)}"] = std::to_string({pn});')
        pm_block = "\n".join(pm_lines)

        sources = m.get("sources", []) or []
        src_fetches = []
        for sn in sources:
            src_fetches.append(f'  src["{cpp_escape(sn)}"] = fetch_{sn}(pm);')
        src_block = "\n".join(src_fetches)

        transform = m.get("transform")
        if transform:
            render_call = f'  std::string rendered = render_{transform}(src, pm);'
            result_expr = 'gc::detect(rendered)'
        else:
            render_call = '  std::string rendered = "{}";'
            result_expr = 'gc::value{}'

        update = m.get("update")
        if update:
            ube   = update.get("backend", "")
            usql  = update.get("sql", "").strip()
            abi_impls.append(f'''
cppux::value {cname}::{mname}_impl({args_str}) {{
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
void {cname}::{mname}_impl({args_str}, cppux::resume_fn resume) {{
  param_map_t pm;
{pm_block}
  std::unordered_map<std::string, std::vector<gc::row>> src;
{src_block}
{render_call}
  resume({result_expr}, "");
}}''')
        else:
            abi_impls.append(f'''
cppux::value {cname}::{mname}_impl({args_str}) {{
  param_map_t pm;
{pm_block}
  std::unordered_map<std::string, std::vector<gc::row>> src;
{src_block}
{render_call}
  return cppux::value({result_expr});
}}''')
    abi_block = "\n".join(abi_impls)

    # Dispatch: invoke / invoke_async with strong-type unmarshalling
    dispatch_sync = []
    dispatch_async = []
    for m in methods:
        mname  = m["name"]
        params = m.get("params", []) or []
        n_expected = len(params)
        arg_extractions = []
        call_args = []
        for i, p in enumerate(params):
            cpp_t, accessor = YAML_TO_CPP_TYPE.get(p.get("type", "string"),
                                                    ("std::string", "cppux::as_string"))
            arg_extractions.append(f'    {cpp_t} arg_{p["name"]} = {accessor}(a[{i}]);')
            call_args.append(f'arg_{p["name"]}')
        extract_block = "\n".join(arg_extractions)
        call_str = ", ".join(call_args)

        if m.get("async"):
            dispatch_async.append(f'''
  if (m == "{cpp_escape(mname)}") {{
    if (n < {n_expected}) {{
      resume(cppux::value::null(), "missing arguments");
      return;
    }}
{extract_block}
    {mname}_impl({call_str}, std::move(resume));
    return;
  }}''')
        else:
            dispatch_sync.append(f'''
  if (m == "{cpp_escape(mname)}") {{
    if (n < {n_expected}) return cppux::value::null();
{extract_block}
    return {mname}_impl({call_str});
  }}''')

    sync_dispatch_block = "\n".join(dispatch_sync)
    async_dispatch_block = "\n".join(dispatch_async)

    return f'''// ============================================================================
// {name}.cpp  —  auto-generated by gen_data_component.py
// ============================================================================
#include "{name}.hpp"
#include <sstream>

int {cname}::on_load() {{ return 0; }}

int {cname}::on_init() {{
{mem_block if mem_block else "  // default memory policy"}
{init_block if init_block else "  // no backends to open"}
  return 0;
}}

void {cname}::on_unload() {{
  // Flush any native stores
}}

bool {cname}::probe() {{ return true; }}

cppux::value {cname}::invoke(std::string_view m, const cppux::value* a, size_t n) {{
{sync_dispatch_block}
  return unsupported(m);
}}

void {cname}::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                           cppux::resume_fn resume) {{
{async_dispatch_block}
  resume(cppux::value::null(), "unsupported: " + std::string(m));
}}

std::string {cname}::substitute_named(std::string s, const std::string& key,
                                      const std::string& value) {{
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
# ABI BRIDGE EMITTER
# ============================================================================

def emit_abi_bridge(spec):
    meta  = spec["metadata"]
    cname = class_name(spec)
    name  = meta["name"]
    ver   = meta["version"]
    desc  = cpp_escape((meta.get("description") or "").strip())

    methods = spec.get("publish", {}).get("abi", {}).get("methods", []) or []
    export_lines = [f"CPPUX_EXPORT_COMPONENT({cname})"]
    for m in methods:
        if m.get("async"):
            export_lines.append(f'CPPUX_EXPORT_ASYNC({m["name"]})')
        else:
            export_lines.append(f'CPPUX_EXPORT_SYNC({m["name"]})')
    exports_block = "\n".join(export_lines)

    return f'''// ============================================================================
// {name}_abi.cpp  —  auto-generated cppux ABI bridge
// ============================================================================
#include {CPPUX_SDK_INCLUDE}
#include "{name}.hpp"

CX_PLUGIN({cname}, "{cpp_escape(ver)}", "{desc}")

{exports_block}
'''


# ============================================================================
# DESCRIBE.JSON EMITTER
# ============================================================================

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
    return json.dumps(doc, indent=2) + "\n"


# ============================================================================
# CMAKE EMITTER
# ============================================================================

def emit_cmake(spec, uses):
    meta  = spec["metadata"]
    name  = meta["name"]
    ver   = meta["version"]
    build = spec.get("build", {}) or {}

    output_type = build.get("output_type", "shared")
    lib_kind = "STATIC" if output_type == "static" else "SHARED"

    extra_flags = build.get("extra_flags", [])
    # Build a proper CMake list (semicolon-separated)
    flags_cmake = " ".join(extra_flags) if extra_flags else ""

    subsystem_list = ", ".join(
        SUBSYSTEM_HEADERS[k] for k in INCLUDE_ORDER if uses.get(k))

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

if(NOT "{flags_cmake}" STREQUAL "")
    target_compile_options({name} PRIVATE {flags_cmake})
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
'''


# ============================================================================
# BUILD SCRIPT EMITTER
# ============================================================================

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

    cc  = {"gcc": "gcc",   "clang": "clang"}[compiler]
    cxx = {"gcc": "g++",   "clang": "clang++"}[compiler]
    return f'''#!/usr/bin/env bash
# Auto-generated build script ({compiler} / {target})
set -euo pipefail
rm -rf build
mkdir build && cd build
CC={cc} CXX={cxx} cmake .. -DCMAKE_BUILD_TYPE={config} {cmake_args}
cmake --build . --parallel "$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
echo "Build complete. Output in $(pwd)"
'''


# ============================================================================
# GENERATION
# ============================================================================

def generate(spec, out_dir, verbose=False):
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    name = spec["metadata"]["name"]
    uses = analyze_subsystems(spec)

    if verbose:
        print(f"[subsystems] {name}:")
        for k in INCLUDE_ORDER:
            status = "USED" if uses.get(k) else "--"
            print(f"    {SUBSYSTEM_HEADERS[k]:<22} {status}")

    files = {
        out_dir / f"{name}.hpp":       emit_header(spec, uses),
        out_dir / f"{name}.cpp":       emit_impl(spec, uses),
        out_dir / f"{name}_abi.cpp":   emit_abi_bridge(spec),
        out_dir / "describe.json":     emit_describe_json(spec, uses),
        out_dir / "CMakeLists.txt":    emit_cmake(spec, uses),
    }

    target = spec.get("build", {}).get("target", "linux")
    script_name = "build.bat" if target == "windows" else "build.sh"
    files[out_dir / script_name] = emit_build_script(spec)

    for path, content in files.items():
        path.write_text(content)
        if path.name == "build.sh":
            path.chmod(0o755)
        print(f"  [emit] {path}")

    return out_dir


# ============================================================================
# BUILD
# ============================================================================

def run_build(out_dir, spec):
    target   = spec.get("build", {}).get("target", "linux")
    compiler = spec.get("build", {}).get("compiler", "gcc")

    if target == "windows" and compiler == "msvc":
        cmd = ["cmd", "/c", "build.bat"]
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
    ap.add_argument("--target", choices=["linux", "windows", "macos"],
                    help="override build.target")
    ap.add_argument("--compiler", choices=["gcc", "clang", "msvc"],
                    help="override build.compiler")
    ap.add_argument("--configuration",
                    choices=["Debug", "Release", "RelWithDebInfo", "MinSizeRel"],
                    help="override build.configuration")
    ap.add_argument("--output-type", choices=["static", "shared", "cxb_vm"],
                    help="override build.output_type")
    ap.add_argument("--clean", action="store_true", help="remove build dir first")
    ap.add_argument("--dry-run", action="store_true", help="print actions without running")
    ap.add_argument("-v", "--verbose", action="store_true", help="show subsystem analysis")
    args = ap.parse_args()

    spec = load_spec(args.spec)
    build = spec.setdefault("build", {})
    if args.target:        build["target"] = args.target
    if args.compiler:      build["compiler"] = args.compiler
    if args.configuration: build["configuration"] = args.configuration
    if args.output_type:   build["output_type"] = args.output_type

    name = spec["metadata"]["name"]
    out_dir = args.out or Path("gen") / name

    print(f"[gen_data_component] {name} v{spec['metadata']['version']} -> {out_dir}")

    if args.dry_run:
        uses = analyze_subsystems(spec)
        print("[dry-run] would emit includes:")
        for line in build_include_lines(uses):
            print("   ", line)
        return

    if args.clean:
        import shutil
        bdir = out_dir / "build"
        if bdir.exists():
            shutil.rmtree(bdir)

    generate(spec, out_dir, verbose=args.verbose)

    if args.build and not args.emit_only:
        rc = run_build(out_dir, spec)
        sys.exit(rc)

    print("\nGeneration complete.")


if __name__ == "__main__":
    main()
