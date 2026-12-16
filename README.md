# GenContainer · `gen_data_component.py`

<div align="center">

![C++](https://img.shields.io/badge/C%2B%2B-17-blue)
![Python](https://img.shields.io/badge/Python-3.8+-green)
![cppux-ABI](https://img.shields.io/badge/cppux-ABI%201-orange)
![Platform](https://img.shields.io/badge/Platform-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey)
![Compiler](https://img.shields.io/badge/Compiler-gcc%20%7C%20clang%20%7C%20msvc-yellow)
![License](https://img.shields.io/badge/License-MIT-yellowgreen)

**Describe it in YAML → get a compiled C++ data component.**

[Features](#features) · [Overview](#overview) · [Install](#installation) · [CLI](#command-line-reference) · [Definition File](#the-input-definition-file) · [Examples](#examples-easy--difficult) · [ABI](#how-the-plugin-abi-is-created) · [gencontainer.hpp](#gencontainerhpp--crafting-a-data-analysis-component-in-c)

</div>

---

## Features

`gen_data_component.py` is a console-based code emitter and build orchestrator. You give it one YAML definition file; it emits a complete C++ component and invokes the compiler for your platform.

- **Single-file definition** — one YAML describes the component's data sources, transforms, output, and build.
- **Full code emission** — generates the C++ component header, implementation, cppux ABI bridge, `describe.json` manifest, `CMakeLists.txt`, and a ready-to-run build script.
- **Cross-platform build chain** — issues real calls to **gcc**, **clang**, or **MSVC (vc)** and targets **Linux**, **Windows**, or **macOS**. Compiler, configuration, and generator are all set in the definition file or overridden on the command line.
- **Multiple output artifacts** — emit a **static `.o`/`.lib`**, a **shared `.so`/`.dll`/`.dylib`**, or a **cxb VM plugin**, selectable per component.
- **Hybrid data sources** — mix data that comes **from a database** (SQL) with data that comes **from the ABI caller**, **from files**, or **from literal/env values**, all in one component.
- **Server & embedded databases** — connect to MySQL, PostgreSQL, Oracle, SQLite via Universal DB, or to **mapdb** for the native GenContainer store. Username/password authentication supported via `credentials_env`.
- **SQL-driven pipeline** — gather with SQL (including multi-table joins), transform columns, and return published data in memory or to a file.
- **Data-component *or* pure transform** — the emitted component can be a full database object, or just a stateless input→output transform that takes several ABI parameters (format, paths, options).
- **Multi-format I/O** — read/write **CSV, JSON, YAML, XML, INI**, and **WebTable** text entities.
- **Template publishing** — output markup is declared as templates inside the definition file and bound to the exported ABI methods.
- **Memory governor** — emitted components expose GenContainer's memory policy (budget, cache, eviction, spill behaviour).
- **cppux plugin ABI 1** — generated components conform to `cppux_plugin_sdk.h`: typed `cx_pod` marshalling, honest capability probes, typed failures, and a verifiable `describe.json` contract.

---

## Overview

```
                 ┌────────────────────────────┐
 definition.yaml │   gen_data_component.py    │   build chain
───────────────▶ │  parse → emit → compile    │ ──────────────▶  libmycomp.so/.dll/.dylib
                 │                            │                  (cppux plugin / static lib)
                 └────────────────────────────┘
                              │
                              ▼ emits
        mycomp.hpp   mycomp.cpp   mycomp_abi.cpp   describe.json   CMakeLists.txt   build.sh|.bat
```

The generated component uses **`gencontainer.hpp`** as its engine, so it inherits:

- **MapDB** native storage (schemas and tables kept as *separate files*),
- **Universal DB** drivers (`memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`),
- **Entity Editor** file import/export,
- **WebTableSystem** text entities with seamless two-way sync and fuzzy text→ID resolution,
- a **memory governor** and a **field-formatting layer**.

---

## Installation

```bash
# 1. Get the repo (gencontainer.hpp + gen_data_component.py)
git clone https://github.com/amatarazzoconsulting/gencontainer.git
cd gencontainer

# 2. Python dependencies for the emitter
pip install pyyaml

# 3. A compiler for your target
#    Linux   : sudo apt-get install build-essential cmake   (gcc)  or clang
#    macOS   : xcode-select --install                        (clang)
#    Windows : Visual Studio 2022 "Desktop development with C++" (MSVC) + CMake
```

Verify:

```bash
python gen_data_component.py --help
```

---

## Command-Line Reference

```text
usage: gen_data_component.py DEFINITION.yaml [options]

positional arguments:
  DEFINITION.yaml          Component definition file (YAML).

options:
  -o, --out DIR            Output directory (default: ./gen/<name>).
  --emit-only              Emit sources only; do not compile.
  --build                  Emit sources, then invoke the build chain.
  --target {linux,windows,macos}
                           Override build.target.
  --compiler {gcc,clang,msvc}
                           Override build.compiler.
  --configuration {Debug,Release,RelWithDebInfo,MinSizeRel}
                           Override build.configuration.
  --output-type {static,shared,cxb_vm}
                           Override build.output_type.
  --generator GEN          CMake generator (Ninja, "Unix Makefiles",
                           "Visual Studio 17 2022", ...).
  --clean                  Remove the build directory before building.
  -v, --verbose            Show the emitted code and compiler commands.
```

Typical sessions:

```bash
# Just generate the code, inspect it by hand
python gen_data_component.py component.yaml --emit-only

# Generate and build for the current platform
python gen_data_component.py component.yaml --build

# Cross-target examples
python gen_data_component.py component.yaml --target windows --compiler msvc --build
python gen_data_component.py component.yaml --target macos  --compiler clang --build
python gen_data_component.py component.yaml --target linux  --compiler gcc   --build --output-type static
```

---

## The Input Definition File

A component is fully described by one YAML file with six top-level sections:

| Section | Purpose | Required |
|---|---|---|
| `metadata` | Name, version, kind, description of the component | ✅ |
| `backends` | Database connections (mapdb / Universal DB drivers) | only if a source uses one |
| `sources` | Where data comes from: `sql`, `abi`, `file`, `literal`, `env`, `transform` | ✅ (unless pure transform) |
| `transforms` | How sources are combined/templated into output | optional |
| `publish` | What the component exposes: ABI methods and/or file output | ✅ |
| `build` | Target platform, compiler, artifact type, flags, dependencies | ✅ |

### Full Syntax

```yaml
# ─────────────────────────────────────────────────────────────── metadata
metadata:
  name: my_component            # identifier; used for file & symbol names
  version: 1.0.0                # semantic version, embedded in the ABI
  kind: plugin_component        # plugin_component | service_component |
                                # widget_component | source_component | library_component
  description: >                # free text, embedded in describe.json
    What this component does.

# ─────────────────────────────────────────────────────────────── backends
backends:                       # database connections the component may open
  - name: local                 # logical name referenced by sources
    driver: mapdb               # mapdb | memory | sqlite | mysql |
                                # postgresql | oracle | csv | json | xml | yaml | ini
    uri: "./local.db"           # connection string / file path
  - name: server
    driver: mysql
    uri: "host=db.internal;db=app;user=${APP_USER}"
    credentials_env:            # auth via environment variables (never hardcode)
      APP_USER: app_user
      APP_PASS: s3cret

# ─────────────────────────────────────────────────────────────── sources
sources:
  - name: prefs                 # logical name referenced by transforms/publish
    type: sql                   # sql | abi | file | literal | env | transform
    backend: server             # (sql only) which backend to run against
    sql: |                      # (sql only) query; :name are named parameters
      SELECT pref_key, pref_value
      FROM user_preferences
      WHERE user_id = :user_id
    params:                     # (sql only) where each parameter comes from
      - { name: user_id, source: abi,     type: integer }
      - { name: tenant,  source: literal, value: "acme" }
      - { name: token,   source: env,     var: API_TOKEN }

  - name: profile
    type: file                  # read a file into a source
    format: json                # csv | json | yaml | xml | ini | webtable
    path_template: "/data/users/{user_id}/profile.json"   # {x} filled from params
    required_params: [user_id]

  - name: caller_hint
    type: abi                   # value supplied by the ABI caller at run time

  - name: region
    type: literal
    value: "eu-west"

  - name: api_token
    type: env
    var: API_TOKEN

# ─────────────────────────────────────────────────────────────── transforms
transforms:
  - name: bundle                # logical name referenced by publish
    inputs: [prefs, profile]    # sources to combine
    output_format: json         # json | csv | yaml | xml | html | text
    template: |                 # markup template; {{source.col}} / {{param}}
      {
        "user_id": {{user_id}},
        "prefs":   {{prefs}},
        "bio":     "{{profile.bio}}"
      }

# ─────────────────────────────────────────────────────────────── publish
publish:
  abi:                          # methods exported through the cppux ABI
    methods:
      - name: get_settings
        signature: "(integer) -> object   cb(bool, object)"  # cx signature
        async: true             # true → callback/async entry point
        sources: [prefs, profile]
        transform: bundle       # optional: run this transform
        params:                 # ABI argument list
          - { name: user_id, type: integer }
      - name: set_pref
        signature: "(integer, string, string) -> bool"
        async: false
        update:                 # write path (SQL)
          backend: server
          sql: "UPDATE user_preferences SET pref_value=:v WHERE user_id=:id AND pref_key=:k"
          params:
            - { name: id, source: abi }
            - { name: k,  source: abi }
            - { name: v,  source: abi }
  file_output:                  # optional: also write the result to a file
    path_template: "{output_dir}/{user_id}_settings.json"
    format: json
    transform: bundle
    required_params: [user_id, output_dir]

# ─────────────────────────────────────────────────────────────── build
build:
  target: linux                 # linux | windows | macos
  compiler: gcc                 # gcc | clang | msvc
  configuration: Release        # Debug | Release | RelWithDebInfo | MinSizeRel
  output_type: shared           # static (.o/.lib) | shared (.so/.dll) | cxb_vm
  cppux_version: 1              # plugin ABI version (CX_ABI_VERSION)
  generator: Ninja              # CMake generator (optional)
  extra_flags:                  # extra compiler defines/flags
    - "-DGC_HAS_MAPDB=1"
    - "-O2"
  cmake_args:                   # extra -D arguments passed to CMake
    - "-DUSE_SYSTEM_LIBS=OFF"
  include_paths:                # additional include directories
    - "../include"
  dependencies:                 # libraries to link
    - gencontainer
    - universal_db
    - cppux
```

### Section Reference

#### `metadata`

| Key | Type | Meaning |
|---|---|---|
| `name` | string | Component name. Becomes the C++ class, file names, and ABI `name`. |
| `version` | string | Component version, embedded in the ABI and manifest. |
| `kind` | enum | Component kind; selects the cppux CRTP base alias. One of `plugin_component`, `service_component`, `widget_component`, `source_component`, `library_component`. |
| `description` | string | Human-readable text stored in `describe_json`. |

#### `backends`

| Key | Type | Meaning |
|---|---|---|
| `name` | string | Logical handle used by `sources[].backend`. |
| `driver` | enum | `mapdb`, `memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`. |
| `uri` | string | Connection string or path. `${VAR}` is expanded from the environment. |
| `credentials_env` | map | Maps placeholder names to environment variables for username/password auth. Keeps secrets out of the file. |

#### `sources`

| Key | Applies to | Meaning |
|---|---|---|
| `name` | all | Logical name referenced by transforms and publish. |
| `type` | all | `sql`, `abi`, `file`, `literal`, `env`, `transform`. |
| `backend` | `sql` | Which backend runs the query. |
| `sql` | `sql` | Query text. `:name` tokens are named parameters. Multi-table `JOIN`s are allowed. |
| `params` | `sql` | List of `{name, source, type?, value?, var?}`. `source` ∈ `abi`/`literal`/`env`/`file`. |
| `format` | `file` | File format: `csv`, `json`, `yaml`, `xml`, `ini`, `webtable`. |
| `path_template` | `file` | Path with `{param}` placeholders filled at run time. |
| `required_params` | `file` | Params that must be present to build the path. |
| `abi_method` | `abi` | Name of the ABI value injected by the caller. |
| `value` | `literal` | Constant value. |
| `var` | `env` | Environment variable to read. |

#### `transforms`

| Key | Meaning |
|---|---|
| `name` | Logical name referenced by `publish`. |
| `inputs` | Source names to combine. |
| `output_format` | Target format of the rendered result. |
| `template` | Markup template. `{{param}}` inserts a parameter; `{{source.column}}` inserts a formatted source field. |

#### `publish`

| Key | Meaning |
|---|---|
| `abi.methods[].name` | Exported method name → becomes `cx_<name>`. |
| `abi.methods[].signature` | cppux signature string, e.g. `(integer) -> object   cb(bool, object)`. |
| `abi.methods[].async` | `true` emits a callback/async entry point; `false` emits sync. |
| `abi.methods[].sources` | Sources fetched before the method returns. |
| `abi.methods[].transform` | Optional transform to run on the fetched sources. |
| `abi.methods[].params` | ABI arguments: `{name, type}`. |
| `abi.methods[].update` | Write path: `{backend, sql, params}` for mutations. |
| `file_output.path_template` | Where to write the result, with `{param}` placeholders. |
| `file_output.format` | Output format. |
| `file_output.transform` | Transform that produces the body. |
| `file_output.required_params` | Params required to build the path. |

#### `build`

| Key | Values | Meaning |
|---|---|---|
| `target` | `linux` / `windows` / `macos` | Platform to build for. |
| `compiler` | `gcc` / `clang` / `msvc` | Toolchain to invoke. |
| `configuration` | `Debug` / `Release` / `RelWithDebInfo` / `MinSizeRel` | Build configuration. |
| `output_type` | `static` / `shared` / `cxb_vm` | Emit `.o`/`.lib`, shared library, or cxb VM plugin. |
| `cppux_version` | integer | Plugin ABI version (`CX_ABI_VERSION`). |
| `generator` | string | CMake generator override. |
| `extra_flags` | list | Extra compiler flags/defines. |
| `cmake_args` | list | Extra `-D` CMake arguments. |
| `include_paths` | list | Extra include directories. |
| `dependencies` | list | Libraries to link. |

---

## Examples (Easy → Difficult)

### Example 1 — Easy: `greet` (no database, one sync method)

The "hello world" of the ABI. No backends, no sources — just a synchronous string method.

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

```bash
python gen_data_component.py greet.yaml --build
```

### Example 2 — Easy: `csv_stats` (file source, pure transform component)

A component that is *not* a database object — it reads a CSV path given as an ABI parameter and returns a summary. Demonstrates the "transform-only" style with multiple parameters.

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

publish:
  abi:
    methods:
      - name: summarize
        signature: "(string, string) -> object"   # (path, delimiter)
        async: true
        sources: [rows]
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

### Example 3 — Intermediate: `settings_loader` (SQLite, SQL gather → in-memory publish)

Connects to a database, gathers user settings with SQL, transforms columns, and returns the published object **in memory** through the ABI.

```yaml
metadata:
  name: settings_loader
  version: 1.0.0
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
      {
        "user_id": {{user_id}},
        "theme":   "{{theme.theme_name}}",
        "color":   "{{theme.color}}",
        "prefs":   {{prefs}}
      }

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

### Example 4 — Intermediate: `order_report` (MySQL server + auth, multi-table SQL, file publish)

Connects to a **MySQL server** with username/password from the environment, runs a **multi-table SQL join**, and publishes an HTML report to a file. Some data comes from the database; the output path comes from the ABI caller.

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
          - { name: since,      type: string }   # from database query param
          - { name: output_dir, type: string }   # from ABI caller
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

### Example 5 — Difficult: `fleet_analytics` (mapdb + WebTable sync + entity import + governed join + multi-format I/O)

The full GenContainer pipeline. This component:

- opens a **mapdb** store (schemas and tables as separate files),
- attaches a **WebTable text entity** with two-way sync and fuzzy matching,
- imports a **CSV** via the Entity Editor,
- runs a **memory-governed join** (spills to disk if the budget is exceeded),
- publishes results in multiple formats,
- and exposes several ABI entry points that accept format/path parameters.

```yaml
metadata:
  name: fleet_analytics
  version: 2.0.0
  kind: plugin_component
  description: >
    Aggregates sensor readings and fleet metadata, joins them under a memory
    budget, and publishes formatted analytics.

memory:                         # GenContainer memory governor
  budget_bytes: 67108864        # 64 MiB
  cache_rows: 20000
  eviction: lru                 # none | lru | fifo
  on_overflow: spill            # evict | spill | stream | throw_error
  map_capacity_bytes: 16777216  # per-table mapdb capacity
  join_budget_bytes: 1048576    # join build-side budget

backends:
  - name: store
    driver: mapdb
    uri: "./fleet.db"

sources:
  - name: fleet_meta
    type: file                  # WebTable text entity, kept in sync
    format: webtable
    path_template: "{meta_path}"
    required_params: [meta_path]
    sync: two_way               # off | text_to_db | db_to_text | two_way

  - name: readings
    type: file                  # Entity Editor import
    format: csv
    path_template: "{readings_path}"
    required_params: [readings_path]

  - name: threshold
    type: abi                   # caller-supplied analysis parameter

transforms:
  - name: analytics
    inputs: [readings, fleet_meta]
    output_format: json
    template: |
      {
        "generated": "{{now}}",
        "threshold": {{threshold}},
        "rows": {{readings}}
      }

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
          - { name: out_format,    type: string }   # json | csv | html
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
  output_type: cxb_vm           # build as a cxb VM plugin
  extra_flags: ["-DGC_HAS_MAPDB=1", "-O2"]
  dependencies: [gencontainer, universal_db, cppux]
```

---

## How the Plugin ABI Is Created

Every generated component conforms to the **cppux C ABI** (`cppux_plugin_sdk.h`, `CX_ABI_VERSION 1`). The emitter turns your `publish.abi.methods` into three things: a manifest, a C++ component class, and a C ABI bridge.

### 1. `describe.json` — the contract

For `fleet_analytics`, the emitter writes:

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
      "transform": "analytics"
    },
    "publish_report": {
      "signature": "(string, string) -> bool",
      "async": false,
      "sources": ["readings"],
      "transform": "analytics"
    }
  }
}
```

Both the host and the plugin are verified against this manifest at load time: ABI version, symbol presence, and declared signatures must match.

### 2. Generated C++ component (CRTP base)

The emitter produces a component derived from the cppux template, with a `methods` array mirroring the manifest:

```cpp
struct FleetAnalytics
    : cppux::abi::plugin_component<FleetAnalytics> {
  static constexpr std::string_view kind_name = "plugin";
  static constexpr std::string_view name      = "fleet_analytics";
  static constexpr std::string_view version   = "2.0.0";
  static constexpr std::array<cppux::abi::method_sig, 2> methods = {{
    {"analyze",        "(string,string,number,string)->object cb(bool,object)", true },
    {"publish_report", "(string,string)->bool",                                  false},
  }};

  int on_load()  { return 0; }                       // lifecycle hooks
  int on_init()  { gc_.memory(policy_); return 0; }
  bool probe()   { return true; }                    // R5 honest capability probe

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n) {
    if (m == "publish_report") return publish_report(a, n);
    return unsupported(m);                           // R4 typed failure
  }
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn r) {
    if (m == "analyze") { worker_analyze(a, n, std::move(r)); return; }
    r(cppux::value::null(), "unsupported: " + std::string(m));
  }

private:
  gc::container     gc_{"fleet_analytics"};          // GenContainer engine
  gc::memory_policy policy_;
};
```

### 3. Generated ABI bridge (`*_abi.cpp`) — the exported symbols

```cpp
#include <cppux/plugin_sdk.h>
#include "fleet_analytics.hpp"

CX_PLUGIN(FleetAnalytics, "2.0.0", "Aggregates sensor readings and fleet metadata...")

CPPUX_EXPORT_COMPONENT(FleetAnalytics)
CPPUX_EXPORT_ASYNC(analyze)          // cx_analyze(args, n, cb, ctx)
CPPUX_EXPORT_SYNC(publish_report)    // cx_publish_report(args, n)
```

This expands to the full set of symbols every cppux plugin must export:

| Symbol | Purpose |
|---|---|
| `cppux_plugin_abi()` | Returns `cx_plugin_info{abi, name, version, describe_json}`. |
| `cx_component_load / init / start / stop` | Lifecycle entry points. |
| `cx_available(args, n)` / `cx_caps(args, n)` | Capability probe and feature record. |
| `cx_<method>(const cx_pod* a, size_t n)` | Synchronous entry point. |
| `cx_<method>(const cx_pod* a, size_t n, cx_callback cb, void* ctx)` | Asynchronous entry point (callback form). |

### 4. Value marshalling (`cx_pod`)

Arguments and results cross the boundary as `cx_pod` tagged unions:

| Tag | Meaning |
|---|---|
| `CX_NULL` | null |
| `CX_BOOL` | boolean |
| `CX_NUM` | number |
| `CX_STR` | string |
| `CX_ARR` | array |
| `CX_OBJ` | object |
| `CX_HANDLE` | opaque box `{void* ptr; dtor}` released when the script value dies |

The emitter generates the marshalling between GenContainer `gc::value` and `cx_pod` (via `cx_null/bool/num/str/arr/obj/handle`, `cx_as_*`, `cx_fail`, `cx_unsupported`). Returned strings/composites are `cx_alloc`'d and freed by the bridge with `cx_free_pod` — you never hand-write marshalling.

### 5. Sync vs async call paths

```
Sync :  script call → generated bridge → host::call_sync → cx_publish_report(args, n)
Async:  script call → generated bridge → cx_analyze(args, n, cb, ctx)
            → worker thread → cb(ctx, result, err) → trampoline → resumes caller
```

Async methods must complete on a worker and invoke the callback **exactly once**; the emitter scaffolds this correctly for every `async: true` method.

### 6. Load-time conformance

When the host loads the produced library it checks, in order:

1. library opens (`E401`),
2. `cppux_plugin_abi` present,
3. `abi == 1` (`E403`),
4. `describe_json` matches the declared signatures (`E404`),
5. every `cx_<method>` symbol present (`E402`),
6. `cx_available` / `cx_caps` present,
7. optional `cx_component_init`.

Anything missing is a **typed failure** — never a silent no-op.

---

## `gencontainer.hpp` — Crafting a Data-Analysis Component in C++

The emitted component is a thin ABI shell around **`gencontainer.hpp`**, a header-only C++17 engine. Understanding it lets you write (or extend) a data-analysis component directly.

### Core ideas

| Concept | What it gives you |
|---|---|
| `gc::container` | The single entry point. Holds backends, tables, sync state, and the memory governor. |
| `gc::memory_policy` | Explicit memory budget and behaviour: cache size, eviction (`lru`/`fifo`/`none`), overflow (`evict`/`spill`/`stream`/`throw_error`), per-table capacity, join budget. |
| `gc::backend(...)` | Choose storage: `mapdb`, `memory`, or any Universal DB driver (`sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`). |
| `gc::table(...)` | Fluent schema/row access: `create`, `insert`, `update`, `remove`, `get`, `find`, `select`, `scan`, `count`, `fmt`. |
| `attach_text(...)` | Ingest a **WebTable** text entity, with `sync_mode::two_way` to keep the text file and database matched, and fuzzy text→ID resolution. |
| `import_file(...)` | Entity-Editor import of CSV/JSON/YAML/XML/INI/HTML into a table. |
| `join(...)` | Memory-governed join: builds a hash side, and **spills/streams/throws** according to the policy when the budget is exceeded. |
| `publish(...)` | Render a table to `html`/`csv`/`json`/`xml`/`yaml`/`text` using the formatting layer. |
| `gc::field_format` | Per-field numeric/text formatting: currency, hex/bin/oct, percent, bytes (SI/IEC), scientific, date, picture, width/ellipsis. |
| `gc::value` / `gc::row` | Type-safe value (`monostate, bool, int64, double, string, blob`) and ordered row (`vector<pair<string,value>>`). |

### The C++ sample — an analysis component from scratch

This is the shape of the code the emitter produces, and what you'd write by hand to craft a data-analysis component:

```cpp
#include <gencontainer/gencontainer.hpp>
#include <iostream>

using namespace gc;

int main() {
    // 1) Declare memory usage & behaviour up front.
    memory_policy pol;
    pol.budget_bytes       = 64ull << 20;      // 64 MiB RAM budget
    pol.cache_rows         = 20000;            // LRU row cache
    pol.eviction           = eviction::lru;
    pol.on_overflow        = overflow::spill;  // spill joins to disk over budget
    pol.map_capacity_bytes = 16ull << 20;      // per-table mapdb capacity
    pol.join_budget_bytes  = 1ull << 20;       // join build-side budget

    // 2) Open the container (the entry point) and pick a backend.
    container lab("analysis");
    lab.memory(pol).backend("mapdb", "lab.db");   // schemas/tables as separate files

    // 3) Bring data in from anywhere.
    lab.attach_text("sensors.txt", sync_mode::two_way); // WebTable text entity
    lab.import_file("readings.csv", "readings");        // Entity Editor import

    // 4) Define an analysis table with formatting for publishing.
    lab.table("summary").create({
        column("region",  col_type::text).as_key().set_width(24),
        column("units",   col_type::integer).fmt("int:group"),
        column("revenue", col_type::decimal).set_precision(2)
                                            .fmt("cur:USD:2:group"),
        column("flags",   col_type::integer).fmt("hex:4:pad0:0x"),
        column("chart",   col_type::picture).fmt("img:<img src='%s'/>"),
    });

    // 5) Aggregate: scan a source table and fill the summary.
    lab.table("readings").scan([&](std::uint64_t, const row& r) {
        // ... compute per-region aggregates ...
        lab.table("summary").insert({
            {"region", rstr(r, "region")},
            {"units",  (std::int64_t)1},
            {"revenue", vnum(*rget(r, "amount"))},
        });
        return true;
    });

    // 6) Governed join — honours the memory budget, spills if needed.
    lab.join("readings", "region", "summary", "region",
             [&](const row& reading, const row& agg) {
                 // correlate each reading with its region aggregate
             });

    // 7) Publish formatted results in several formats.
    lab.publish("summary", "html", "report.html");
    lab.publish("summary", "csv",  "summary.csv");
    lab.publish("summary", "json", "summary.json");

    // 8) Persist (mapdb tables + schema files + text-entity sync).
    lab.save();

    // 9) Inspect the memory behaviour.
    auto st = lab.mem_stats();
    std::cout << "peak=" << st.peak << " spills=" << st.spills
              << " joins_spilled=" << st.joins_spilled << "\n";
    return 0;
}
```

### How an emitted component wraps this

Each ABI method the generator emits maps onto a small sequence of GenContainer calls. For `fleet_analytics.analyze(meta_path, readings_path, threshold, out_format)`:

```cpp
cppux::value FleetAnalytics::analyze(const cppux::value* a, size_t n) {
    auto meta_path     = cx_as_str(a[0]);
    auto readings_path = cx_as_str(a[1]);
    auto threshold     = cx_as_num(a[2]);
    auto out_format    = cx_as_str(a[3]);

    gc_.attach_text(meta_path, gc::sync_mode::two_way);   // WebTable source
    gc_.import_file(readings_path, "readings");           // CSV source
    gc_.join("readings", "fleet_id", "fleet_meta", "id",  // governed join
             [&](const row& r, const row& m){ /* accumulate */ });
    std::string body = render_analytics(threshold);        // transform template
    return to_cx_object(body, out_format);                 // publish in memory
}
```

So to **craft a new data-analysis component**, you either:

1. **Describe it** in a YAML definition and let `gen_data_component.py` emit + compile it, or
2. **Write it directly** against `gencontainer.hpp` using the sample above, then wrap it in the cppux ABI if you need it as a plugin.

Both routes produce the same thing: a memory-governed, multi-source, format-aware component that can gather, transform, join, and publish data — callable from any cppux host.

---

## License

MIT — see [LICENSE](LICENSE).

---

<div align="center">

Part of the [GenContainer](https://github.com/amatarazzoconsulting/gencontainer) family ·
[Universal DB](https://github.com/amatarazzoconsulting/universal-db) ·
[MapDB](https://github.com/amatarazzoconsulting/mapdb) ·
[Entity Editor](https://github.com/amatarazzoconsulting/entityeditor) ·
[WebTableSystem](https://github.com/amatarazzoconsulting/webtable) ·
[cppux](https://github.com/amatarazzoconsulting/cppux)

</div>
