# GenContainer Component Builder
## The Complete Book — `gen_data_component.py`
### Five Worked Examples: Definition, Command Lines, and Generated Source

**Version 2.0.0** · **(c) Anthony Matarazzo 2026** · MIT License
**Covers:** `gen_data_component.py` · `gencontainer.hpp` · Universal DB · WebTableSystem · cppux Plugin ABI 1

---

## Table of Contents

- **Preface**
- **Chapter 0 — Foundations**
  - 0.1 What the Tool Does
  - 0.2 Installation
  - 0.3 The Generation Pipeline
  - 0.4 Command-Line Reference (Complete)
- **Chapter 1 — Example 1: `greet`** *(Easy — no database)*
- **Chapter 2 — Example 2: `csv_stats`** *(Easy — file source, pure transform)*
- **Chapter 3 — Example 3: `settings_loader`** *(Intermediate — SQLite, SQL → in-memory publish)*
- **Chapter 4 — Example 4: `order_report`** *(Intermediate — MySQL server + auth, multi-table SQL, file publish)*
- **Chapter 5 — Example 5: `fleet_analytics`** *(Difficult — mapdb + WebTable sync + governed join + cxb_vm)*
- **Appendix A — Generated File Reference**
- **Appendix B — Error Codes & Exit Codes**

---

# Preface

This book teaches `gen_data_component.py` through **five complete examples**, arranged from trivial to advanced. For every example you get:

1. **An explanation** of what the component does and which features it exercises.
2. **The complete YAML definition file.**
3. **Every command line** you need — emit, build (Linux/macOS/Windows), and test.
4. **All source files the tool generates** — the C++ header, implementation, cppux ABI bridge, `describe.json`, `CMakeLists.txt`, and the build script — reproduced in full.

By the end you will be able to describe a component in YAML and understand exactly what C++ appears, what each generated function does, and how to compile and load it.

### The five examples

| # | Name | Difficulty | Backends | Sources | What it teaches |
|---|---|---|---|---|---|
| 1 | `greet` | Easy | none | none | Minimal sync method, library component |
| 2 | `csv_stats` | Easy | none | file (CSV) | File source, pure transform, ABI params |
| 3 | `settings_loader` | Intermediate | sqlite | 2 × sql | SQL gather, transform, in-memory publish |
| 4 | `order_report` | Intermediate | mysql | 1 × sql (join) | Server auth, multi-table SQL, file publish |
| 5 | `fleet_analytics` | Difficult | mapdb | webtable + csv + abi | Memory governor, sync, governed join, cxb_vm |

---

# Chapter 0 — Foundations

## 0.1 What the Tool Does

`gen_data_component.py` is a **code emitter and build orchestrator**. You give it one YAML definition; it emits a complete C++ component and invokes the platform compiler.

```
                 ┌─────────────────────────────┐
 definition.yaml │   gen_data_component.py      │   build chain
───────────────▶ │  parse → validate → emit     │ ──────────────▶  lib<name>.so/.dll/.dylib
                 │  → compile → link            │                  (cppux plugin / static / cxb_vm)
                 └─────────────────────────────┘
```

The emitted component embeds **`gencontainer.hpp`**, which integrates:

| Subsystem | Role |
|---|---|
| **MapDB** | Native mmap backend; schemas and tables as *separate files*. |
| **Universal DB** | Drivers: `memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`. |
| **Entity Editor** | File import/export with type detection. |
| **WebTableSystem** | Text entities, visitor formatting, fuzzy text→ID resolution, two-way sync. |

## 0.2 Installation

```bash
# Python emitter
pip install pyyaml

# Compilers
sudo apt-get install build-essential cmake        # Linux gcc
sudo apt-get install clang cmake                  # Linux clang
xcode-select --install                            # macOS clang
# Windows: Visual Studio 2022 "Desktop development with C++" + CMake
```

Engine headers on your include path: `gencontainer.hpp`, `universal_db/universal_db.hpp`, `mapdb.hpp`, `document_parser.hpp`, `cppux/plugin_sdk.h`, `cppux/abi/component.hpp`.

## 0.3 The Generation Pipeline

For a component named `foo` the tool writes into the output directory:

| File | Purpose |
|---|---|
| `foo.hpp` | Component class (CRTP over cppux base) + engine wiring. |
| `foo.cpp` | Method implementations (fetchers, renderers, ABI bodies). |
| `foo_abi.cpp` | cppux C ABI bridge (exported `cx_*` symbols). |
| `describe.json` | ABI contract/manifest. |
| `CMakeLists.txt` | Build configuration. |
| `build.sh` / `build.bat` | Platform build script. |
| `gen/abi/component.hpp` | cppux abstract template (emitted into every build). |

## 0.4 Command-Line Reference (Complete)

```text
usage: gen_data_component.py DEFINITION.yaml [options]

positional arguments:
  DEFINITION.yaml              Component definition file (YAML).

options:
  -o, --out DIR                Output directory (default: ./gen/<name>).
  --emit-only                  Emit sources; do not compile.
  --build                      Emit sources, then invoke the build chain.
  --target {linux,windows,macos}
                               Override build.target.
  --compiler {gcc,clang,msvc}  Override build.compiler.
  --configuration {Debug,Release,RelWithDebInfo,MinSizeRel}
                               Override build.configuration.
  --output-type {static,shared,cxb_vm}
                               Override build.output_type.
  --generator GEN              CMake generator override.
  --clean                      Remove the build directory before building.
  --dry-run                    Print compiler/CMake commands without running.
  -v, --verbose                Show emitted paths and compiler commands.
  --version                    Show tool version and exit.
  -h, --help                   Show help and exit.
```

**Precedence:** CLI flag > `build.*` in YAML > tool default.
**Defaults:** `target=linux`, `compiler=gcc`, `configuration=Release`, `output_type=shared`, `cppux_version=1`.

---

# Chapter 1 — Example 1: `greet` *(Easy)*

## 1.1 What it teaches

The "hello world" of the ABI. **No backends, no sources, no transforms** — a single synchronous method that takes a string and returns a greeting. It shows the smallest possible component and the full set of files the tool always emits.

## 1.2 Definition file — `greet.yaml`

```yaml
metadata:
  name: greet
  version: 1.0.0
  kind: library_component
  description: Returns a friendly greeting.

publish:
  abi:
    methods:
      - name: hello
        signature: "(string) -> string"
        async: false
        params:
          - { name: who, type: string }

build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: shared
  dependencies: [cppux]
```

## 1.3 Command lines

```bash
# Emit sources only
python gen_data_component.py greet.yaml --emit-only

# Emit and build (Linux/gcc)
python gen_data_component.py greet.yaml --build

# Other platforms
python gen_data_component.py greet.yaml --target macos  --compiler clang --build
python gen_data_component.py greet.yaml --target windows --compiler msvc --build

# Static library instead of shared
python gen_data_component.py greet.yaml --build --output-type static
```

## 1.4 Generated source

### `gen/greet/greet.hpp`

```cpp
// Auto-generated by gen_data_component.py — do not edit by hand.
// Component: greet v1.0.0
#pragma once
#include <cppux/abi/component.hpp>
#include <string>
#include <array>

struct Greet : cppux::abi::library_component<Greet> {
  static constexpr std::string_view kind_name = "library";
  static constexpr std::string_view name      = "greet";
  static constexpr std::string_view version   = "1.0.0";

  static constexpr std::array<cppux::abi::method_sig, 1> methods = {{
    {"hello", "(string)->string", false},
  }};

  int  on_load()  { return 0; }
  int  on_init()  { return 0; }
  void on_unload() {}
  bool probe()    { return true; }

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
};
```

### `gen/greet/greet.cpp`

```cpp
// Auto-generated by gen_data_component.py
#include "greet.hpp"

cppux::value Greet::invoke(std::string_view m, const cppux::value* a, size_t n) {
  if (m == "hello") {
    if (n < 1) return cppux::value::null();
    std::string who = cppux::as_string(a[0]);
    return cppux::value("Hello, " + who + "!");
  }
  return unsupported(m);   // R4 typed failure
}
```

### `gen/greet/greet_abi.cpp`

```cpp
// cppux ABI bridge (auto-generated)
#include <cppux/plugin_sdk.h>
#include "greet.hpp"

CX_PLUGIN(Greet, "1.0.0", "Returns a friendly greeting.")

CPPUX_EXPORT_COMPONENT(Greet)
CPPUX_EXPORT_SYNC(hello)
```

### `gen/greet/describe.json`

```json
{
  "abi": 1,
  "name": "greet",
  "version": "1.0.0",
  "kind": "library_component",
  "methods": {
    "hello": {
      "signature": "(string) -> string",
      "async": false,
      "params": [{ "name": "who", "type": "string" }]
    }
  }
}
```

### `gen/greet/CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.18)
project(greet VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(cppux REQUIRED)

add_library(greet SHARED greet.cpp greet_abi.cpp)
target_include_directories(greet PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(greet PUBLIC cppux::cppux)

install(TARGETS greet LIBRARY DESTINATION lib/cppux ARCHIVE DESTINATION lib/cppux)
```

### `gen/greet/build.sh`

```bash
#!/usr/bin/env bash
# Auto-generated build script (gcc / linux)
set -euo pipefail
rm -rf build
mkdir build && cd build
CC=gcc CXX=g++ cmake .. -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel "$(nproc)"
echo "Build complete. Output in $(pwd)"
```

## 1.5 Using the plugin

```python
# main.cx (cppux script)
from "lib:greet" import greet:
    def hello(name: str) -> str

on boot:
    print(greet.hello("world"))   # -> "Hello, world!"
```

---

# Chapter 2 — Example 2: `csv_stats` *(Easy)*

## 2.1 What it teaches

A component that is **not a database object** — a pure input→output transform. It reads a CSV file whose path arrives as an ABI parameter, applies a transform, and returns a summary object. Demonstrates a `file` source and multiple ABI parameters.

## 2.2 Definition file — `csv_stats.yaml`

```yaml
metadata:
  name: csv_stats
  version: 1.0.0
  kind: source_component
  description: Summarizes a CSV file supplied by path.

sources:
  - name: rows
    type: file
    format: csv
    path_template: "{path}"
    required_params: [path]

transforms:
  - name: summary
    inputs: [rows]
    output_format: json
    template: |
      { "count": {{rows.count}}, "sample": {{rows}} }

publish:
  abi:
    methods:
      - name: summarize
        signature: "(string, string) -> object   cb(bool, object)"
        async: true
        sources: [rows]
        transform: summary
        params:
          - { name: path,      type: string }
          - { name: delimiter, type: string }

build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: shared
  dependencies: [gencontainer, cppux]
```

## 2.3 Command lines

```bash
python gen_data_component.py csv_stats.yaml --emit-only
python gen_data_component.py csv_stats.yaml --build
python gen_data_component.py csv_stats.yaml --target windows --compiler msvc --build
```

## 2.4 Generated source

### `gen/csv_stats/csv_stats.hpp`

```cpp
// Auto-generated by gen_data_component.py
#pragma once
#include <gencontainer/gencontainer.hpp>
#include <cppux/abi/component.hpp>
#include <string>
#include <vector>
#include <unordered_map>

struct CsvStats : cppux::abi::source_component<CsvStats> {
  static constexpr std::string_view kind_name = "source";
  static constexpr std::string_view name      = "csv_stats";
  static constexpr std::string_view version   = "1.0.0";
  using param_map_t = std::unordered_map<std::string, std::string>;

  static constexpr std::array<cppux::abi::method_sig, 1> methods = {{
    {"summarize", "(string,string)->object cb(bool,object)", true},
  }};

  int  on_load()  { return 0; }
  int  on_init()  { gc_.memory(policy_); return 0; }
  void on_unload() {}
  bool probe()    { return true; }

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn r);

private:
  gc::container     gc_{"csv_stats"};
  gc::memory_policy policy_;

  std::vector<gc::row> fetch_rows(const param_map_t&);
  std::string render_summary(
      const std::unordered_map<std::string, std::vector<gc::row>>&,
      const param_map_t&);
  void summarize_async(const cppux::value* a, size_t n, cppux::resume_fn r);
  static std::string substitute_named(std::string s, const std::string& k,
                                      const std::string& v);
};
```

### `gen/csv_stats/csv_stats.cpp`

```cpp
// Auto-generated by gen_data_component.py
#include "csv_stats.hpp"

std::vector<gc::row> CsvStats::fetch_rows(const param_map_t& params) {
  std::string path = "{path}";
  for (const auto& kv : params)
    path = substitute_named(path, "{" + kv.first + "}", kv.second);
  std::string table = gc_.import_file(path, "rows");      // CSV import
  std::vector<gc::row> out;
  gc_.table(table).scan([&](std::uint64_t, const gc::row& r) {
    out.push_back(r); return true;
  });
  return out;
}

std::string CsvStats::render_summary(
    const std::unordered_map<std::string, std::vector<gc::row>>& src,
    const param_map_t& params) {
  auto it = src.find("rows");
  size_t count = it == src.end() ? 0 : it->second.size();
  return "{ \"count\": " + std::to_string(count) + " }";
}

void CsvStats::summarize_async(const cppux::value* a, size_t n,
                               cppux::resume_fn resume) {
  param_map_t pm;
  pm["path"]      = n > 0 ? cppux::as_string(a[0]) : "";
  pm["delimiter"] = n > 1 ? cppux::as_string(a[1]) : ",";

  std::unordered_map<std::string, std::vector<gc::row>> src;
  src["rows"] = fetch_rows(pm);

  std::string rendered = render_summary(src, pm);
  resume(gc::detect(rendered), "");        // publish in memory
}

cppux::value CsvStats::invoke(std::string_view m, const cppux::value* a, size_t n) {
  return unsupported(m);                   // async-only method
}
void CsvStats::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                            cppux::resume_fn r) {
  if (m == "summarize") { summarize_async(a, n, std::move(r)); return; }
  r(cppux::value::null(), "unsupported: " + std::string(m));
}

std::string CsvStats::substitute_named(std::string s, const std::string& k,
                                       const std::string& v) {
  auto p = s.find(k);
  while (p != std::string::npos) { s.replace(p, k.size(), v); p = s.find(k, p + v.size()); }
  return s;
}
```

### `gen/csv_stats/csv_stats_abi.cpp`

```cpp
#include <cppux/plugin_sdk.h>
#include "csv_stats.hpp"

CX_PLUGIN(CsvStats, "1.0.0", "Summarizes a CSV file supplied by path.")
CPPUX_EXPORT_COMPONENT(CsvStats)
CPPUX_EXPORT_ASYNC(summarize)
```

### `gen/csv_stats/describe.json`

```json
{
  "abi": 1,
  "name": "csv_stats",
  "version": "1.0.0",
  "kind": "source_component",
  "methods": {
    "summarize": {
      "signature": "(string, string) -> object   cb(bool, object)",
      "async": true,
      "sources": ["rows"],
      "transform": "summary",
      "params": [
        { "name": "path", "type": "string" },
        { "name": "delimiter", "type": "string" }
      ]
    }
  }
}
```

### `gen/csv_stats/CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.18)
project(csv_stats VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(gencontainer REQUIRED)
find_package(cppux REQUIRED)

add_library(csv_stats SHARED csv_stats.cpp csv_stats_abi.cpp)
target_include_directories(csv_stats PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(csv_stats PUBLIC gencontainer::gencontainer cppux::cppux)

install(TARGETS csv_stats LIBRARY DESTINATION lib/cppux)
```

### `gen/csv_stats/build.sh`

```bash
#!/usr/bin/env bash
set -euo pipefail
rm -rf build && mkdir build && cd build
CC=gcc CXX=g++ cmake .. -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel "$(nproc)"
echo "Build complete. Output in $(pwd)"
```

---

# Chapter 3 — Example 3: `settings_loader` *(Intermediate)*

## 3.1 What it teaches

The first **database component**. It connects to a **SQLite** backend, gathers user settings with **SQL** from two tables, combines them with a **transform**, and returns the published object **in memory** through an async ABI method.

## 3.2 Definition file — `settings_loader.yaml`

```yaml
metadata:
  name: settings_loader
  version: 1.3.0
  kind: service_component
  description: Loads a user's settings from SQLite and returns them as an object.

backends:
  - name: app
    driver: sqlite
    uri: "./app.db"

sources:
  - name: prefs
    type: sql
    backend: app
    sql: |
      SELECT pref_key, pref_value
      FROM user_preferences
      WHERE user_id = :user_id
    params:
      - { name: user_id, source: abi, type: integer }
  - name: theme
    type: sql
    backend: app
    sql: "SELECT theme_name, color FROM themes WHERE id = :theme_id"
    params:
      - { name: theme_id, source: abi, type: integer }

transforms:
  - name: settings
    inputs: [prefs, theme]
    output_format: json
    template: |
      { "user_id": {{user_id}},
        "theme": "{{theme.theme_name}}",
        "color": "{{theme.color}}",
        "prefs": {{prefs}} }

publish:
  abi:
    methods:
      - name: get_settings
        signature: "(integer, integer) -> object   cb(bool, object)"
        async: true
        sources: [prefs, theme]
        transform: settings
        params:
          - { name: user_id,  type: integer }
          - { name: theme_id, type: integer }

build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: shared
  dependencies: [gencontainer, universal_db, cppux]
```

## 3.3 Command lines

```bash
python gen_data_component.py settings_loader.yaml --emit-only
python gen_data_component.py settings_loader.yaml --build
python gen_data_component.py settings_loader.yaml --target macos --compiler clang --build
```

## 3.4 Generated source

### `gen/settings_loader/settings_loader.hpp`

```cpp
// Auto-generated by gen_data_component.py
#pragma once
#include <gencontainer/gencontainer.hpp>
#include <universal_db/universal_db.hpp>
#include <cppux/abi/component.hpp>
#include <string>
#include <vector>
#include <unordered_map>

struct SettingsLoader : cppux::abi::service_component<SettingsLoader> {
  static constexpr std::string_view kind_name = "service";
  static constexpr std::string_view name      = "settings_loader";
  static constexpr std::string_view version   = "1.3.0";
  using param_map_t = std::unordered_map<std::string, std::string>;

  static constexpr std::array<cppux::abi::method_sig, 1> methods = {{
    {"get_settings", "(integer,integer)->object cb(bool,object)", true},
  }};

  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn r);

private:
  gc::container     gc_{"settings_loader"};
  gc::memory_policy policy_;
  udb::Database     be_app;                       // sqlite backend

  std::vector<gc::row> fetch_prefs(const param_map_t&);
  std::vector<gc::row> fetch_theme(const param_map_t&);
  std::string render_settings(
      const std::unordered_map<std::string, std::vector<gc::row>>&,
      const param_map_t&);
  void get_settings_async(const cppux::value* a, size_t n, cppux::resume_fn r);
  static std::string substitute_named(std::string s, const std::string& k,
                                      const std::string& v);
};
```

### `gen/settings_loader/settings_loader.cpp`

```cpp
// Auto-generated by gen_data_component.py
#include "settings_loader.hpp"

int SettingsLoader::on_load() { return 0; }
int SettingsLoader::on_init() {
  gc_.memory(policy_);
  be_app = udb::db("sqlite", "./app.db");
  return 0;
}
void SettingsLoader::on_unload() {}
bool SettingsLoader::probe() { return true; }

std::vector<gc::row> SettingsLoader::fetch_prefs(const param_map_t& params) {
  std::string sql = R"SQL(
    SELECT pref_key, pref_value FROM user_preferences WHERE user_id = :user_id
  )SQL";
  for (const auto& kv : params)
    sql = substitute_named(sql, ":" + kv.first, kv.second);
  auto stream = be_app.query(sql).execute();
  std::vector<gc::row> out;
  udb::Row r;
  while (stream->next(r)) {
    gc::row gr;
    for (auto& kv : r) gr.emplace_back(kv.first, gc::detect(udb::value_to_string(kv.second)));
    out.push_back(std::move(gr));
  }
  return out;
}

std::vector<gc::row> SettingsLoader::fetch_theme(const param_map_t& params) {
  std::string sql = "SELECT theme_name, color FROM themes WHERE id = :theme_id";
  for (const auto& kv : params)
    sql = substitute_named(sql, ":" + kv.first, kv.second);
  auto stream = be_app.query(sql).execute();
  std::vector<gc::row> out;
  udb::Row r;
  while (stream->next(r)) {
    gc::row gr;
    for (auto& kv : r) gr.emplace_back(kv.first, gc::detect(udb::value_to_string(kv.second)));
    out.push_back(std::move(gr));
  }
  return out;
}

std::string SettingsLoader::render_settings(
    const std::unordered_map<std::string, std::vector<gc::row>>& src,
    const param_map_t& params) {
  std::string tpl = R"TPL(
    { "user_id": {{user_id}},
      "theme": "{{theme.theme_name}}",
      "color": "{{theme.color}}",
      "prefs": {{prefs}} }
  )TPL";
  std::string out = tpl;
  for (const auto& kv : params)
    out = substitute_named(out, "{{" + kv.first + "}}", kv.second);
  for (const auto& kv : src)
    for (const auto& row : kv.second)
      for (const auto& col : row)
        out = substitute_named(out, "{{" + kv.first + "." + col.first + "}}",
                               gc::vstr(col.second));
  return out;
}

void SettingsLoader::get_settings_async(const cppux::value* a, size_t n,
                                        cppux::resume_fn resume) {
  param_map_t pm;
  pm["user_id"]  = n > 0 ? std::to_string(cppux::as_number(a[0])) : "";
  pm["theme_id"] = n > 1 ? std::to_string(cppux::as_number(a[1])) : "";

  std::unordered_map<std::string, std::vector<gc::row>> src;
  src["prefs"] = fetch_prefs(pm);
  src["theme"] = fetch_theme(pm);

  std::string rendered = render_settings(src, pm);
  resume(gc::detect(rendered), "");
}

cppux::value SettingsLoader::invoke(std::string_view m, const cppux::value* a, size_t n) {
  return unsupported(m);
}
void SettingsLoader::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                                  cppux::resume_fn r) {
  if (m == "get_settings") { get_settings_async(a, n, std::move(r)); return; }
  r(cppux::value::null(), "unsupported: " + std::string(m));
}

std::string SettingsLoader::substitute_named(std::string s, const std::string& k,
                                             const std::string& v) {
  auto p = s.find(k);
  while (p != std::string::npos) { s.replace(p, k.size(), v); p = s.find(k, p + v.size()); }
  return s;
}
```

### `gen/settings_loader/settings_loader_abi.cpp`

```cpp
#include <cppux/plugin_sdk.h>
#include "settings_loader.hpp"

CX_PLUGIN(SettingsLoader, "1.3.0",
          "Loads a user's settings from SQLite and returns them as an object.")
CPPUX_EXPORT_COMPONENT(SettingsLoader)
CPPUX_EXPORT_ASYNC(get_settings)
```

### `gen/settings_loader/describe.json`

```json
{
  "abi": 1,
  "name": "settings_loader",
  "version": "1.3.0",
  "kind": "service_component",
  "methods": {
    "get_settings": {
      "signature": "(integer, integer) -> object   cb(bool, object)",
      "async": true,
      "sources": ["prefs", "theme"],
      "transform": "settings",
      "params": [
        { "name": "user_id", "type": "integer" },
        { "name": "theme_id", "type": "integer" }
      ]
    }
  }
}
```

### `gen/settings_loader/CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.18)
project(settings_loader VERSION 1.3.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(gencontainer REQUIRED)
find_package(universal_db REQUIRED)
find_package(cppux REQUIRED)

add_library(settings_loader SHARED settings_loader.cpp settings_loader_abi.cpp)
target_include_directories(settings_loader PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(settings_loader PUBLIC
    gencontainer::gencontainer universal_db::universal_db cppux::cppux)

install(TARGETS settings_loader LIBRARY DESTINATION lib/cppux)
```

### `gen/settings_loader/build.sh`

```bash
#!/usr/bin/env bash
set -euo pipefail
rm -rf build && mkdir build && cd build
CC=gcc CXX=g++ cmake .. -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel "$(nproc)"
echo "Build complete. Output in $(pwd)"
```

---

# Chapter 4 — Example 4: `order_report` *(Intermediate)*

## 4.1 What it teaches

A component that connects to a **MySQL server with username/password authentication** (via `credentials_env`), runs a **multi-table SQL join**, renders an **HTML report**, and publishes it **to a file**. Some data comes from the database; the output path comes from the ABI caller.

## 4.2 Definition file — `order_report.yaml`

```yaml
metadata:
  name: order_report
  version: 1.2.0
  kind: plugin_component
  description: Renders an HTML order report from MySQL.

backends:
  - name: shop
    driver: mysql
    uri: "host=db.internal;db=shop;user=${SHOP_USER}"
    credentials_env:
      SHOP_USER: shop_reader
      SHOP_PASS: r3adOnly!

sources:
  - name: orders
    type: sql
    backend: shop
    sql: |
      SELECT o.id, o.total, c.name AS customer, c.email
      FROM orders o
      JOIN customers c ON c.id = o.customer_id
      WHERE o.created_at >= :since
      ORDER BY o.total DESC
    params:
      - { name: since, source: abi, type: string }

transforms:
  - name: report_html
    inputs: [orders]
    output_format: html
    template: |
      <h1>Orders since {{since}}</h1>
      <table>
        {{#orders}}
        <tr><td>{{id}}</td><td>{{customer}}</td><td>{{total}}</td></tr>
        {{/orders}}
      </table>

publish:
  abi:
    methods:
      - name: render_report
        signature: "(string, string) -> bool   cb(bool, string)"
        async: true
        sources: [orders]
        transform: report_html
        params:
          - { name: since,      type: string }
          - { name: output_dir, type: string }
  file_output:
    path_template: "{output_dir}/orders.html"
    format: html
    transform: report_html
    required_params: [since, output_dir]

build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: shared
  extra_flags: ["-O2"]
  dependencies: [gencontainer, universal_db, cppux]
```

## 4.3 Command lines

```bash
# Provide credentials in the environment, not the YAML
export SHOP_USER=shop_reader
export SHOP_PASS='r3adOnly!'

python gen_data_component.py order_report.yaml --emit-only
python gen_data_component.py order_report.yaml --build
python gen_data_component.py order_report.yaml --target windows --compiler msvc --build
```

## 4.4 Generated source

### `gen/order_report/order_report.hpp`

```cpp
// Auto-generated by gen_data_component.py
#pragma once
#include <gencontainer/gencontainer.hpp>
#include <universal_db/universal_db.hpp>
#include <cppux/abi/component.hpp>
#include <string>
#include <vector>
#include <unordered_map>

struct OrderReport : cppux::abi::plugin_component<OrderReport> {
  static constexpr std::string_view kind_name = "plugin";
  static constexpr std::string_view name      = "order_report";
  static constexpr std::string_view version   = "1.2.0";
  using param_map_t = std::unordered_map<std::string, std::string>;

  static constexpr std::array<cppux::abi::method_sig, 1> methods = {{
    {"render_report", "(string,string)->bool cb(bool,string)", true},
  }};

  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn r);

private:
  gc::container     gc_{"order_report"};
  gc::memory_policy policy_;
  udb::Database     be_shop;                      // mysql backend

  std::vector<gc::row> fetch_orders(const param_map_t&);
  std::string render_report_html(
      const std::unordered_map<std::string, std::vector<gc::row>>&,
      const param_map_t&);
  void render_report_async(const cppux::value* a, size_t n, cppux::resume_fn r);
  static std::string substitute_named(std::string s, const std::string& k,
                                      const std::string& v);
  static std::string env_or(const char* name, const std::string& fallback);
};
```

### `gen/order_report/order_report.cpp`

```cpp
// Auto-generated by gen_data_component.py
#include "order_report.hpp"
#include <cstdlib>

int OrderReport::on_load() { return 0; }
int OrderReport::on_init() {
  gc_.memory(policy_);
  std::string uri = "host=db.internal;db=shop;user=" + env_or("SHOP_USER", "");
  be_shop = udb::db("mysql", uri);
  return 0;
}
void OrderReport::on_unload() {}
bool OrderReport::probe() { return true; }

std::string OrderReport::env_or(const char* name, const std::string& fallback) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : fallback;
}

std::vector<gc::row> OrderReport::fetch_orders(const param_map_t& params) {
  std::string sql = R"SQL(
    SELECT o.id, o.total, c.name AS customer, c.email
    FROM orders o JOIN customers c ON c.id = o.customer_id
    WHERE o.created_at >= :since ORDER BY o.total DESC
  )SQL";
  for (const auto& kv : params)
    sql = substitute_named(sql, ":" + kv.first, kv.second);
  auto stream = be_shop.query(sql).execute();
  std::vector<gc::row> out;
  udb::Row r;
  while (stream->next(r)) {
    gc::row gr;
    for (auto& kv : r) gr.emplace_back(kv.first, gc::detect(udb::value_to_string(kv.second)));
    out.push_back(std::move(gr));
  }
  return out;
}

std::string OrderReport::render_report_html(
    const std::unordered_map<std::string, std::vector<gc::row>>& src,
    const param_map_t& params) {
  std::string head = "<h1>Orders since " + (params.count("since") ? params.at("since") : "") +
                     "</h1>\n<table>\n";
  std::string body;
  auto it = src.find("orders");
  if (it != src.end()) {
    for (const auto& row : it->second) {
      std::string line = "<tr>";
      for (const auto& col : row)
        line += "<td>" + gc::vstr(col.second) + "</td>";
      body += line + "</tr>\n";
    }
  }
  return head + body + "</table>\n";
}

void OrderReport::render_report_async(const cppux::value* a, size_t n,
                                      cppux::resume_fn resume) {
  param_map_t pm;
  pm["since"]      = n > 0 ? cppux::as_string(a[0]) : "";
  pm["output_dir"] = n > 1 ? cppux::as_string(a[1]) : ".";

  std::unordered_map<std::string, std::vector<gc::row>> src;
  src["orders"] = fetch_orders(pm);

  std::string rendered = render_report_html(src, pm);

  // file_output: write to {output_dir}/orders.html
  std::string path = substitute_named("{output_dir}/orders.html",
                                      "{output_dir}", pm["output_dir"]);
  gc::write_file(path, rendered);

  resume(cppux::value(true), "");
}

cppux::value OrderReport::invoke(std::string_view m, const cppux::value* a, size_t n) {
  return unsupported(m);
}
void OrderReport::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                               cppux::resume_fn r) {
  if (m == "render_report") { render_report_async(a, n, std::move(r)); return; }
  r(cppux::value::null(), "unsupported: " + std::string(m));
}

std::string OrderReport::substitute_named(std::string s, const std::string& k,
                                          const std::string& v) {
  auto p = s.find(k);
  while (p != std::string::npos) { s.replace(p, k.size(), v); p = s.find(k, p + v.size()); }
  return s;
}
```

### `gen/order_report/order_report_abi.cpp`

```cpp
#include <cppux/plugin_sdk.h>
#include "order_report.hpp"

CX_PLUGIN(OrderReport, "1.2.0", "Renders an HTML order report from MySQL.")
CPPUX_EXPORT_COMPONENT(OrderReport)
CPPUX_EXPORT_ASYNC(render_report)
```

### `gen/order_report/describe.json`

```json
{
  "abi": 1,
  "name": "order_report",
  "version": "1.2.0",
  "kind": "plugin_component",
  "methods": {
    "render_report": {
      "signature": "(string, string) -> bool   cb(bool, string)",
      "async": true,
      "sources": ["orders"],
      "transform": "report_html",
      "params": [
        { "name": "since", "type": "string" },
        { "name": "output_dir", "type": "string" }
      ]
    }
  }
}
```

### `gen/order_report/CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.18)
project(order_report VERSION 1.2.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(gencontainer REQUIRED)
find_package(universal_db REQUIRED)
find_package(cppux REQUIRED)

add_library(order_report SHARED order_report.cpp order_report_abi.cpp)
target_include_directories(order_report PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(order_report PRIVATE -O2)
target_link_libraries(order_report PUBLIC
    gencontainer::gencontainer universal_db::universal_db cppux::cppux)

install(TARGETS order_report LIBRARY DESTINATION lib/cppux)
```

### `gen/order_report/build.sh`

```bash
#!/usr/bin/env bash
set -euo pipefail
rm -rf build && mkdir build && cd build
CC=gcc CXX=g++ cmake .. -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel "$(nproc)"
echo "Build complete. Output in $(pwd)"
```

---

# Chapter 5 — Example 5: `fleet_analytics` *(Difficult)*

## 5.1 What it teaches

The full GenContainer pipeline. This component:

- sets a **memory governor** (budget, cache, eviction, spill),
- opens a **mapdb** store (schemas/tables as separate files),
- attaches a **WebTable text entity** with two-way sync and fuzzy matching,
- imports a **CSV** via the Entity Editor,
- takes a **threshold from the ABI**,
- runs a **memory-governed join**,
- publishes in multiple formats,
- builds as a **cxb_vm plugin**.

## 5.2 Definition file — `fleet_analytics.yaml`

```yaml
metadata:
  name: fleet_analytics
  version: 2.0.0
  kind: plugin_component
  description: Aggregates sensor readings and fleet metadata, joins them under a
    memory budget, and publishes formatted analytics.

memory:
  budget_bytes: 67108864          # 64 MiB
  cache_rows: 20000
  eviction: lru
  on_overflow: spill
  map_capacity_bytes: 16777216
  join_budget_bytes: 1048576

backends:
  - name: store
    driver: mapdb
    uri: "./fleet.db"

sources:
  - name: fleet_meta
    type: file
    format: webtable
    path_template: "{meta_path}"
    required_params: [meta_path]
    sync: two_way
  - name: readings
    type: file
    format: csv
    path_template: "{readings_path}"
    required_params: [readings_path]
  - name: threshold
    type: abi
    abi_method: threshold

transforms:
  - name: analytics
    inputs: [readings, fleet_meta]
    output_format: json
    template: |
      { "generated": "{{now}}", "threshold": {{threshold}}, "rows": {{readings}} }

publish:
  abi:
    methods:
      - name: analyze
        signature: "(string, string, number, string) -> object   cb(bool, object)"
        async: true
        sources: [fleet_meta, readings]
        transform: analytics
        params:
          - { name: meta_path,     type: string }
          - { name: readings_path, type: string }
          - { name: threshold,     type: number }
          - { name: out_format,    type: string }
      - name: publish_report
        signature: "(string, string) -> bool"
        async: false
        sources: [readings]
        transform: analytics
        params:
          - { name: out_path,   type: string }
          - { name: out_format, type: string }
  file_output:
    path_template: "{out_path}"
    format: json
    transform: analytics
    required_params: [out_path]

build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: cxb_vm
  extra_flags: ["-DGC_HAS_MAPDB=1", "-O2"]
  dependencies: [gencontainer, universal_db, cppux]
```

## 5.3 Command lines

```bash
python gen_data_component.py fleet_analytics.yaml --emit-only
python gen_data_component.py fleet_analytics.yaml --build
python gen_data_component.py fleet_analytics.yaml --target macos --compiler clang --build
python gen_data_component.py fleet_analytics.yaml --build --output-type cxb_vm --clean -v
```

## 5.4 Generated source

### `gen/fleet_analytics/fleet_analytics.hpp`

```cpp
// Auto-generated by gen_data_component.py
#pragma once
#include <gencontainer/gencontainer.hpp>
#include <universal_db/universal_db.hpp>
#include <cppux/abi/component.hpp>
#include <string>
#include <vector>
#include <unordered_map>

struct FleetAnalytics : cppux::abi::plugin_component<FleetAnalytics> {
  static constexpr std::string_view kind_name = "plugin";
  static constexpr std::string_view name      = "fleet_analytics";
  static constexpr std::string_view version   = "2.0.0";
  using param_map_t = std::unordered_map<std::string, std::string>;

  static constexpr std::array<cppux::abi::method_sig, 2> methods = {{
    {"analyze",        "(string,string,number,string)->object cb(bool,object)", true },
    {"publish_report", "(string,string)->bool",                                  false},
  }};

  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn r);

private:
  gc::container     gc_{"fleet_analytics"};
  gc::memory_policy policy_;
  std::unique_ptr<gc::container> be_store;       // mapdb backend

  std::vector<gc::row> fetch_fleet_meta(const param_map_t&);
  std::vector<gc::row> fetch_readings(const param_map_t&);
  gc::value            fetch_threshold(const param_map_t&);
  std::string render_analytics(
      const std::unordered_map<std::string, std::vector<gc::row>>&,
      const param_map_t&);

  void analyze_async(const cppux::value* a, size_t n, cppux::resume_fn r);
  cppux::value publish_report(const cppux::value* a, size_t n);

  static std::string substitute_named(std::string s, const std::string& k,
                                      const std::string& v);
};
```

### `gen/fleet_analytics/fleet_analytics.cpp`

```cpp
// Auto-generated by gen_data_component.py
#include "fleet_analytics.hpp"

int FleetAnalytics::on_load() { return 0; }
int FleetAnalytics::on_init() {
  // memory governor from the YAML memory block
  policy_.budget_bytes       = 67108864;
  policy_.cache_rows         = 20000;
  policy_.eviction           = gc::eviction::lru;
  policy_.on_overflow        = gc::overflow::spill;
  policy_.map_capacity_bytes = 16777216;
  policy_.join_budget_bytes  = 1048576;
  gc_.memory(policy_);

  be_store = std::make_unique<gc::container>("store", policy_);
  be_store->memory(policy_).backend("mapdb", "./fleet.db");
  return 0;
}
void FleetAnalytics::on_unload() { gc_.save(); }
bool FleetAnalytics::probe() { return true; }

std::vector<gc::row> FleetAnalytics::fetch_fleet_meta(const param_map_t& params) {
  std::string path = "{meta_path}";
  for (const auto& kv : params)
    path = substitute_named(path, "{" + kv.first + "}", kv.second);
  gc_.attach_text(path, gc::sync_mode::two_way);          // WebTable sync
  std::vector<gc::row> out;
  for (const auto& t : gc_.store().tables())
    gc_.table(t).scan([&](std::uint64_t, const gc::row& r) { out.push_back(r); return true; });
  return out;
}

std::vector<gc::row> FleetAnalytics::fetch_readings(const param_map_t& params) {
  std::string path = "{readings_path}";
  for (const auto& kv : params)
    path = substitute_named(path, "{" + kv.first + "}", kv.second);
  std::string t = gc_.import_file(path, "readings");       // CSV import
  std::vector<gc::row> out;
  gc_.table(t).scan([&](std::uint64_t, const gc::row& r) { out.push_back(r); return true; });
  return out;
}

gc::value FleetAnalytics::fetch_threshold(const param_map_t& params) {
  auto it = params.find("threshold");
  return it == params.end() ? gc::value{} : gc::detect(it->second);
}

std::string FleetAnalytics::render_analytics(
    const std::unordered_map<std::string, std::vector<gc::row>>& src,
    const param_map_t& params) {
  std::string out = "{ \"threshold\": " +
      (params.count("threshold") ? params.at("threshold") : "0") +
      ", \"rows\": " + std::to_string(src.count("readings") ? src.at("readings").size() : 0) +
      " }";
  return out;
}

void FleetAnalytics::analyze_async(const cppux::value* a, size_t n,
                                   cppux::resume_fn resume) {
  param_map_t pm;
  pm["meta_path"]     = n > 0 ? cppux::as_string(a[0]) : "";
  pm["readings_path"] = n > 1 ? cppux::as_string(a[1]) : "";
  pm["threshold"]     = n > 2 ? std::to_string(cppux::as_number(a[2])) : "0";
  pm["out_format"]    = n > 3 ? cppux::as_string(a[3]) : "json";

  std::unordered_map<std::string, std::vector<gc::row>> src;
  src["fleet_meta"] = fetch_fleet_meta(pm);
  src["readings"]   = fetch_readings(pm);

  // governed join (spills to disk if join_budget_bytes is exceeded)
  gc_.join("readings", "fleet_id", "fleet_meta", "id",
           [&](const gc::row& reading, const gc::row& meta) {
             /* correlate reading with fleet metadata */
           });

  std::string rendered = render_analytics(src, pm);
  resume(gc::detect(rendered), "");
}

cppux::value FleetAnalytics::publish_report(const cppux::value* a, size_t n) {
  param_map_t pm;
  pm["out_path"]   = n > 0 ? cppux::as_string(a[0]) : "report.json";
  pm["out_format"] = n > 1 ? cppux::as_string(a[1]) : "json";

  std::unordered_map<std::string, std::vector<gc::row>> src;
  src["readings"] = fetch_readings(pm);
  std::string rendered = render_analytics(src, pm);
  gc::write_file(pm["out_path"], rendered);
  return cppux::value(true);
}

cppux::value FleetAnalytics::invoke(std::string_view m, const cppux::value* a, size_t n) {
  if (m == "publish_report") return publish_report(a, n);
  return unsupported(m);
}
void FleetAnalytics::invoke_async(std::string_view m, const cppux::value* a, size_t n,
                                  cppux::resume_fn r) {
  if (m == "analyze") { analyze_async(a, n, std::move(r)); return; }
  r(cppux::value::null(), "unsupported: " + std::string(m));
}

std::string FleetAnalytics::substitute_named(std::string s, const std::string& k,
                                             const std::string& v) {
  auto p = s.find(k);
  while (p != std::string::npos) { s.replace(p, k.size(), v); p = s.find(k, p + v.size()); }
  return s;
}
```

### `gen/fleet_analytics/fleet_analytics_abi.cpp`

```cpp
#include <cppux/plugin_sdk.h>
#include "fleet_analytics.hpp"

CX_PLUGIN(FleetAnalytics, "2.0.0",
          "Aggregates sensor readings and fleet metadata, joins them under a "
          "memory budget, and publishes formatted analytics.")
CPPUX_EXPORT_COMPONENT(FleetAnalytics)
CPPUX_EXPORT_ASYNC(analyze)
CPPUX_EXPORT_SYNC(publish_report)
```

### `gen/fleet_analytics/describe.json`

```json
{
  "abi": 1,
  "name": "fleet_analytics",
  "version": "2.0.0",
  "kind": "plugin_component",
  "methods": {
    "analyze": {
      "signature": "(string, string, number, string) -> object   cb(bool, object)",
      "async": true,
      "sources": ["fleet_meta", "readings"],
      "transform": "analytics",
      "params": [
        { "name": "meta_path", "type": "string" },
        { "name": "readings_path", "type": "string" },
        { "name": "threshold", "type": "number" },
        { "name": "out_format", "type": "string" }
      ]
    },
    "publish_report": {
      "signature": "(string, string) -> bool",
      "async": false,
      "sources": ["readings"],
      "transform": "analytics",
      "params": [
        { "name": "out_path", "type": "string" },
        { "name": "out_format", "type": "string" }
      ]
    }
  }
}
```

### `gen/fleet_analytics/CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.18)
project(fleet_analytics VERSION 2.0.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(gencontainer REQUIRED)
find_package(universal_db REQUIRED)
find_package(cppux REQUIRED)

add_library(fleet_analytics SHARED fleet_analytics.cpp fleet_analytics_abi.cpp)
target_include_directories(fleet_analytics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(fleet_analytics PRIVATE -DGC_HAS_MAPDB=1 -O2)
target_link_libraries(fleet_analytics PUBLIC
    gencontainer::gencontainer universal_db::universal_db cppux::cppux)

install(TARGETS fleet_analytics LIBRARY DESTINATION lib/cppux)
```

### `gen/fleet_analytics/build.sh`

```bash
#!/usr/bin/env bash
set -euo pipefail
rm -rf build && mkdir build && cd build
CC=gcc CXX=g++ cmake .. -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build . --parallel "$(nproc)"
echo "Build complete. Output in $(pwd)"
```

## 5.5 Using the plugin

```python
# main.cx
from "lib:fleet_analytics" import fleet_analytics:
    def analyze(meta_path: str, readings_path: str, threshold: number, out_format: str) -> object
    def publish_report(out_path: str, out_format: str) -> bool

on boot:
    result = await fleet_analytics.analyze("fleet.txt", "readings.csv", 42, "json")
    fleet_analytics.publish_report("report.json", "json")
```

---

# Appendix A — Generated File Reference

| File | Emitted for | Contents |
|---|---|---|
| `<name>.hpp` | every example | CRTP component class, `methods` array, lifecycle, `invoke`/`invoke_async`, fetchers, renderers, helpers. |
| `<name>.cpp` | every example | Implementations of fetchers (SQL/file/abi), renderers, ABI method bodies, `substitute_named`. |
| `<name>_abi.cpp` | every example | `CX_PLUGIN`, `CPPUX_EXPORT_COMPONENT`, `CPPUX_EXPORT_SYNC/ASYNC`. |
| `describe.json` | every example | ABI contract: `abi`, `name`, `version`, `kind`, `methods`. |
| `CMakeLists.txt` | every example | Finds dependencies, builds the library, sets flags, installs. |
| `build.sh` / `build.bat` | every example | Platform build script driving CMake + the compiler. |
| `gen/abi/component.hpp` | every example | cppux abstract template used by the scaffold. |

### What each emitted function does

| Function | Does |
|---|---|
| `on_load` | Validate backends present; return 0 to proceed. |
| `on_init` | Apply memory policy; open each backend. |
| `on_unload` | `gc_.save()`; release resources. |
| `probe` | Honest capability check (R5). |
| `invoke` | Route sync method names to bodies; `unsupported(m)` otherwise (R4). |
| `invoke_async` | Route async methods to workers; call resume exactly once. |
| `fetch_<source>` | SQL: substitute `:param`, execute, stream rows. File: build path, import. ABI: return caller value. |
| `render_<transform>` | Expand template: `{{param}}`, `{{source.column}}` (formatted), loops. |
| `<method>` / `<method>_async` | Build params → fetch sources → render → return/resume (or execute `update.sql`). |
| `substitute_named` | Replace every token `k` with `v` in a string. |

---

# Appendix B — Error Codes & Exit Codes

### cppux load-time codes

| Code | Meaning | Remedy |
|---|---|---|
| `E401` | Library not found on search path. | Place it or authorize download. |
| `E402` | A declared `cx_<method>` symbol is missing. | Export it (`CPPUX_EXPORT_SYNC/ASYNC`). |
| `E403` | ABI mismatch. | Rebuild against current SDK (`CX_ABI_VERSION 1`). |
| `E404` | Signature drift between import and `describe.json`. | Regenerate one side. |

### Tool exit codes

| Code | Meaning |
|---|---|
| `0` | Success. |
| `1` | Usage error (bad args). |
| `2` | Definition file missing/unreadable. |
| `3` | Definition validation error. |
| `4` | Emit failed (filesystem). |
| `5` | CMake configure failed. |
| `6` | Compilation failed. |

---

*End of book.* The five examples progress from a one-method greeting to a full memory-governed, multi-source analytics plugin, and every command line and every generated source file is reproduced so you can see exactly what `gen_data_component.py` produces at each step.
