#!/usr/bin/env python3
"""
gen_data_component.py — GenContainer Component Builder
======================================================

Reads a YAML component definition, determines which GenContainer subsystems
the component requires, emits a complete C++ cppux plugin (header, impl, ABI
bridge, describe.json, CMakeLists.txt, build script) with the CORRECT
subsystem #include filenames, and optionally invokes the platform build chain.

Generated #include filenames:
    gencontainer.hpp        -> unified facade (gc::container)
    mapdb_store.hpp         -> MapDB native storage (schemas/tables as files)
    universal_db.hpp        -> Universal DB drivers (memory/sqlite/mysql/...)
    entity_editor.hpp       -> file import/export (csv/json/xml/yaml/ini)
    webtable_system.hpp     -> WebTable text entities + sync + fuzzy matching

Usage:
    gen_data_component.py DEFINITION.yaml [options]
"""

import argparse
import json
import os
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

# Map of subsystem key -> header filename (the real generated filenames).
SUBSYSTEM_HEADERS = {
    "gencontainer":  "gencontainer.hpp",
    "mapdb":         "mapdb_store.hpp",
    "universal_db":  "universal_db.hpp",
    "entity_editor": "entity_editor.hpp",
    "webtable":      "webtable_system.hpp",
}

# Order in which includes are emitted (facade first, then subsystems, then ABI).
INCLUDE_ORDER = ["gencontainer", "mapdb", "universal_db", "entity_editor", "webtable"]

# Drivers handled by universal_db.hpp.
UDB_DRIVERS = {
    "memory", "sqlite", "mysql", "postgresql", "oracle",
    "csv", "json", "xml", "yaml", "ini",
}

# Drivers/formats handled by entity_editor.hpp.
ENTITY_FORMATS = {"csv", "json", "xml", "yaml", "ini"}

# cppux ABI headers (always needed for a plugin).
CPPUX_ABI_INCLUDE = "<cppux/abi/component.hpp>"
CPPUX_SDK_INCLUDE = "<cppux/plugin_sdk.h>"


# ============================================================================
# DEFINITION LOADING & VALIDATION
# ============================================================================

def load_spec(path):
    """Load and minimally validate the YAML definition."""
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

    valid_kinds = {"plugin_component", "service_component", "widget_component",
                   "source_component", "library_component"}
    if meta.get("kind") not in valid_kinds:
        sys.exit(f"Error: metadata.kind must be one of {sorted(valid_kinds)}")

    return spec


# ============================================================================
# SUBSYSTEM ANALYSIS -> determines which #include filenames to emit
# ============================================================================

def analyze_subsystems(spec):
    """
    Inspect the definition and return a dict of subsystem -> bool indicating
    which GenContainer subsystem headers the component needs.
    """
    uses = {k: False for k in SUBSYSTEM_HEADERS}

    backends = spec.get("backends", []) or []
    sources  = spec.get("sources", []) or []
    memory   = spec.get("memory")
    publish  = spec.get("publish", {}) or {}

    # Backends decide mapdb vs universal_db.
    for b in backends:
        driver = (b.get("driver") or "").lower()
        if driver == "mapdb":
            uses["mapdb"] = True
            uses["gencontainer"] = True
        elif driver in UDB_DRIVERS:
            uses["universal_db"] = True
            uses["gencontainer"] = True

    # Sources decide entity_editor (file import/export) and webtable (sync).
    for s in sources:
        stype  = (s.get("type") or "").lower()
        sfmt   = (s.get("format") or "").lower()
        if stype == "file":
            if sfmt == "webtable":
                uses["webtable"] = True
                uses["gencontainer"] = True
            elif sfmt in ENTITY_FORMATS:
                uses["entity_editor"] = True
                uses["gencontainer"] = True

    # Memory governor lives in the facade.
    if memory:
        uses["gencontainer"] = True

    # Any ABI method that fetches, transforms, or updates uses the facade.
    for m in publish.get("abi", {}).get("methods", []) or []:
        if m.get("sources") or m.get("transform") or m.get("update"):
            uses["gencontainer"] = True
    if publish.get("file_output"):
        uses["gencontainer"] = True

    return uses


def build_include_lines(uses):
    """Return ordered #include directive strings for the used subsystems."""
    lines = []
    for key in INCLUDE_ORDER:
        if uses.get(key):
            lines.append(f'#include "{SUBSYSTEM_HEADERS[key]}"')
    # Plugin ABI is always required for an emitted component.
    lines.append(f"#include {CPPUX_ABI_INCLUDE}")
    return lines


def build_abi_include_lines():
    """Includes for the *_abi.cpp translation unit."""
    return [
        f"#include {CPPUX_SDK_INCLUDE}",
        '#include "' + "{name}.hpp" + '"',  # placeholder, filled by caller
    ]


# ============================================================================
# CODE EMITTERS
# ============================================================================

def class_name(spec):
    """Convert metadata.name (snake_case) into a PascalCase C++ class name."""
    return "".join(w.capitalize() for w in spec["metadata"]["name"].split("_"))


def cpp_kind_base(kind):
    """Map metadata.kind to the cppux CRTP base alias."""
    return {
        "plugin_component":  "plugin_component",
        "service_component": "service_component",
        "widget_component":  "widget_component",
        "source_component":  "source_component",
        "library_component": "library_component",
    }[kind]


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
        method_sigs.append(
            f'    {{"{m["name"]}", "{m.get("signature","")}", {async_flag}}},'
        )
    methods_block = "\n".join(method_sigs) if method_sigs else "    "

    # Backend members.
    backend_members = []
    for b in spec.get("backends", []) or []:
        bname = b["name"]
        driver = (b.get("driver") or "").lower()
        if driver == "mapdb":
            backend_members.append(
                f'  std::unique_ptr<mapdb::store> be_{bname};')
        elif driver in UDB_DRIVERS:
            backend_members.append(
                f'  std::unique_ptr<udb::UniversalDatabase> be_{bname};')
    backends_block = "\n".join(backend_members)

    # Source fetcher declarations.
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

    # Transform renderer declarations.
    renderer_decls = []
    for t in spec.get("transforms", []) or []:
        renderer_decls.append(
            f'  std::string render_{t["name"]}(\n'
            f'      const std::unordered_map<std::string, std::vector<gc::row>>& src,\n'
            f'      const param_map_t& params);')
    renderers_block = "\n".join(renderer_decls)

    # ABI method body declarations.
    abi_decls = []
    for m in methods:
        if m.get("async"):
            abi_decls.append(
                f'  void {m["name"]}_async(const cppux::value* a, size_t n, '
                f'cppux::resume_fn resume);')
        else:
            abi_decls.append(
                f'  cppux::value {m["name"]}(const cppux::value* a, size_t n);')
    abi_block = "\n".join(abi_decls)

    uses_facade = "true" if uses.get("gencontainer") else "false"

    return f'''// ============================================================================
// {name}.hpp  —  auto-generated by gen_data_component.py
// Component: {name} v{ver}  ({meta["kind"]})
// Subsystems: {", ".join(k for k in INCLUDE_ORDER if uses.get(k)) or "none"}
// DO NOT EDIT BY HAND — regenerate from {name}.yaml
// ============================================================================
#pragma once

{chr(10).join(incs)}

#include <string>
#include <vector>
#include <array>
#include <memory>
#include <unordered_map>

struct {cname} : cppux::abi::{kind}<{cname}> {{
  static constexpr std::string_view kind_name = "{kind.replace("_component","")}";
  static constexpr std::string_view name      = "{name}";
  static constexpr std::string_view version   = "{ver}";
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


def emit_impl(spec, uses):
    meta  = spec["metadata"]
    cname = class_name(spec)
    name  = meta["name"]

    # Backend initialization.
    init_lines = []
    for b in spec.get("backends", []) or []:
        bname, driver, uri = b["name"], (b.get("driver") or "").lower(), b.get("uri", "")
        if driver == "mapdb":
            init_lines.append(
                f'  be_{bname} = std::make_unique<mapdb::store>("{uri}");')
        elif driver in UDB_DRIVERS:
            init_lines.append(
                f'  be_{bname} = std::make_unique<udb::UniversalDatabase>("{driver}", "{uri}");')
    init_block = "\n".join(init_lines)

    # Memory policy.
    mem = spec.get("memory") or {}
    mem_lines = []
    if mem:
        mem_lines.append("  gc::memory_policy pol;")
        if "budget_bytes" in mem:       mem_lines.append(f"  pol.budget_bytes = {mem['budget_bytes']};")
        if "cache_rows" in mem:         mem_lines.append(f"  pol.cache_rows = {mem['cache_rows']};")
        if "map_capacity_bytes" in mem: mem_lines.append(f"  pol.map_capacity_bytes = {mem['map_capacity_bytes']};")
        if "join_budget_bytes" in mem:  mem_lines.append(f"  pol.join_budget_bytes = {mem['join_budget_bytes']};")
        ev = mem.get("eviction", "lru")
        ov = mem.get("on_overflow", "spill")
        mem_lines.append(f"  pol.eviction = gc::eviction::{ev};")
        mem_lines.append(f"  pol.on_overflow = gc::overflow::{ov};")
    mem_block = "\n".join(mem_lines)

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
  // Flush any native mapdb stores so schemas/tables persist.
  // (mapdb::store flushes on destruction as well.)
}}

bool {cname}::probe() {{ return true; }}

cppux::value {cname}::invoke(std::string_view m, const cppux::value* a, size_t n) {{
  // Synchronous methods dispatch here; unknown names return a typed failure.
  return unsupported(m);
}}

void {cname}::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                           cppux::resume_fn resume) {{
  // Asynchronous methods dispatch here.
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
'''


def emit_abi_bridge(spec):
    meta  = spec["metadata"]
    cname = class_name(spec)
    name  = meta["name"]
    ver   = meta["version"]
    desc  = (meta.get("description") or "").strip()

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

CX_PLUGIN({cname}, "{ver}", "{desc}")

{exports_block}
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
    return json.dumps(doc, indent=2) + "\n"


def emit_cmake(spec, uses):
    meta  = spec["metadata"]
    name  = meta["name"]
    ver   = meta["version"]
    build = spec.get("build", {}) or {}

    output_type = build.get("output_type", "shared")
    lib_kind = "STATIC" if output_type == "static" else "SHARED"

    extra_flags = " ".join(build.get("extra_flags", []))
    cmake_args  = " ".join(build.get("cmake_args", []))

    # Header search path note: subsystem headers are expected on the include path.
    subsystem_list = ", ".join(SUBSYSTEM_HEADERS[k] for k in INCLUDE_ORDER if uses.get(k))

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

# Subsystem headers (gencontainer.hpp, mapdb_store.hpp, universal_db.hpp,
# entity_editor.hpp, webtable_system.hpp) must be reachable on this path.
include_directories(${{CMAKE_CURRENT_SOURCE_DIR}})

find_package(cppux REQUIRED)

add_library({name} {lib_kind}
    {name}.cpp
    {name}_abi.cpp
)

if(NOT "{extra_flags}" STREQUAL "")
    target_compile_options({name} PRIVATE {extra_flags})
endif()

target_link_libraries({name} PUBLIC cppux::cppux)

install(TARGETS {name}
    LIBRARY DESTINATION lib/cppux
    ARCHIVE DESTINATION lib/cppux
    RUNTIME DESTINATION bin
)
'''


def emit_build_script(spec):
    build  = spec.get("build", {}) or {}
    target = build.get("target", "linux")
    compiler = build.get("compiler", "gcc")
    config = build.get("configuration", "Release")

    if target == "windows" and compiler == "msvc":
        return f'''@echo off
REM Auto-generated build script (MSVC / Windows)
if not exist build mkdir build
cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_BUILD_TYPE={config}
cmake --build build --config {config} --parallel
echo Build complete. Output in build\\{config}\\
'''
    cc  = {"gcc": "gcc",   "clang": "clang"}[compiler] if compiler != "msvc" else "cl"
    cxx = {"gcc": "g++",   "clang": "clang++"}[compiler] if compiler != "msvc" else "cl"
    return f'''#!/usr/bin/env bash
# Auto-generated build script ({compiler} / {target})
set -euo pipefail
rm -rf build
mkdir build && cd build
CC={cc} CXX={cxx} cmake .. -DCMAKE_BUILD_TYPE={config}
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
            print(f"    {SUBSYSTEM_HEADERS[k]:<22} {'USED' if uses.get(k) else '--'}")

    files = {
        out_dir / f"{name}.hpp":       emit_header(spec, uses),
        out_dir / f"{name}.cpp":       emit_impl(spec, uses),
        out_dir / f"{name}_abi.cpp":   emit_abi_bridge(spec),
        out_dir / "describe.json":     emit_describe_json(spec, uses),
        out_dir / "CMakeLists.txt":    emit_cmake(spec, uses),
    }
    script_name = "build.bat" if spec.get("build", {}).get("target") == "windows" else "build.sh"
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
