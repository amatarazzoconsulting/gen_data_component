# `gen_data_component` — GitHub Repository README

Below is the complete `README.md` for the root of `https://github.com/amatarazzoconsulting/gen_data_component/tree/main`. It reflects the actual `gen_data_component.py`, `gencontainer.hpp`, `mapdb_store.hpp`, `universal_db.hpp`, `entity_editor.hpp`, and `webtable_system.hpp` as built in our sessions.

---

```markdown
# gen_data_component 🧬

<div align="center">

![Python](https://img.shields.io/badge/Python-3.8+-green)
![C++](https://img.shields.io/badge/C%2B%2B-17-blue)
![cppux](https://img.shields.io/badge/cppux-ABI%201-orange)
![Platform](https://img.shields.io/badge/Platform-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey)
![Compiler](https://img.shields.io/badge/Compiler-gcc%20%7C%20clang%20%7C%20msvc-yellow)
![License](https://img.shields.io/badge/License-MIT-yellowgreen)

**Describe a component in YAML. Get a compiled C++ plugin.**

One definition file → complete C++ component → cppux ABI bridge → ready to link.

[Features](#features) · [Overview](#overview) · [Install](#installation) · [Quick Start](#quick-start) · [Reference](#reference) · [Examples](#examples) · [Architecture](#architecture)

</div>

---

## Features

- **YAML → C++ code generation.** Describe your component once; emit the `.hpp`, `.cpp`, `_abi.cpp`, `describe.json`, `CMakeLists.txt`, and platform build script.
- **Cross-platform build chain.** `gen_data_component.py` invokes **gcc**, **clang**, or **msvc** (vc) and targets **Linux**, **Windows**, or **macOS** — selectable per component or overridden on the command line.
- **Multiple output artifacts.** Emit a static `.o`/`.lib`, a shared `.so`/`.dll`/`.dylib`, or a `cxb_vm` plugin — controlled from the YAML.
- **Unified database facade.** Every emitted component embeds [`gencontainer.hpp`](include/gencontainer.hpp), which integrates:
  - **MapDB** native storage (schemas and tables as *separate files*)
  - **Universal DB** drivers (`memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`)
  - **Entity Editor** file import/export
  - **WebTableSystem** text entities, fuzzy text→ID resolution, and two-way sync
- **Hybrid data sources.** A single component can mix SQL queries against a server with file imports, ABI-injected values, literals, and environment variables — all declared in YAML.
- **Memory governor.** Every component exposes a configurable memory policy (budget, cache, eviction, spill, join budget) through `gc::container`.
- **cppux Plugin ABI 1.** Emitted components conform to the cppux contract: typed failures, honest capability probes, `describe.json` manifest, and generated marshalling.
- **Formatting layer.** Per-field numeric/text presentation: currency, hex/bin/oct, scientific, percent, bytes (SI/IEC), measure, date, picture, text with alignment and ellipsis.

---

## Overview

```
                 ┌─────────────────────────────────────┐
 definition.yaml │     gen_data_component.py           │   build chain
───────────────▶ │  parse → validate → emit → compile  │ ──────────────▶  lib<name>.so / .dll / .dylib
                 │                                     │                  (cppux plugin / static / cxb_vm)
                 └─────────────────────────────────────┘
```

The Python tool reads a YAML definition and writes:

| Emitted file | Purpose |
|---|---|
| `<name>.hpp` | Component class, fetchers, renderers, ABI bodies |
| `<name>.cpp` | Lifecycle, memory policy, backend initialization |
| `<name>_abi.cpp` | cppux C ABI bridge (`CPPUX_EXPORT_*`) |
| `describe.json` | ABI contract / manifest |
| `CMakeLists.txt` | Build configuration |
| `build.sh` / `build.bat` | Platform build script |

The generated C++ links against the five subsystem headers in `include/`:

| Header | Role |
|---|---|
| [`gencontainer.hpp`](include/gencontainer.hpp) | Unified facade: container, memory governor, formatting, publish, sync |
| [`mapdb_store.hpp`](include/mapdb_store.hpp) | MapDB native storage (schemas + tables as separate files) |
| [`universal_db.hpp`](include/universal_db.hpp) | Universal DB drivers (10 drivers behind one interface) |
| [`entity_editor.hpp`](include/entity_editor.hpp) | CSV / JSON / XML / YAML / INI import and export |
| [`webtable_system.hpp`](include/webtable_system.hpp) | WebTable text entities, visitor output, fuzzy matching, two-way sync |

---

## Installation

```bash
# 1. Clone
git clone https://github.com/amatarazzoconsulting/gen_data_component.git
cd gen_data_component

# 2. Python emitter dependency
pip install pyyaml

# 3. A C++ toolchain for your platform
#    Linux (gcc)
sudo apt-get install build-essential cmake
#    Linux (clang)
sudo apt-get install clang cmake
#    macOS
xcode-select --install
brew install cmake
#    Windows: Visual Studio 2022 "Desktop development with C++" + CMake

# 4. cppux SDK (for plugin ABI bridge)
#    Place cppux/plugin_sdk.h and cppux/abi/component.hpp on your include path.
```

Verify:

```bash
python gen_data_component.py --help
```

---

## Quick Start

### 1. Write a definition

`greet.yaml`:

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

### 2. Emit

```bash
python gen_data_component.py greet.yaml --emit-only
# writes gen/greet/{greet.hpp, greet.cpp, greet_abi.cpp, describe.json,
#                   CMakeLists.txt, build.sh}
```

### 3. Build

```bash
python gen_data_component.py greet.yaml --build
# emits sources, then runs cmake + gcc
```

### 4. Use

```python
# main.cx
from "lib:greet" import greet:
    def hello(name: str) -> str

on boot:
    print(greet.hello("world"))   # -> "Hello, world!"
```

---

## Command-Line Reference

```text
usage: gen_data_component.py DEFINITION.yaml [options]

positional arguments:
  DEFINITION.yaml              YAML component definition

options:
  -o, --out DIR                Output directory (default: ./gen/<name>)
  --emit-only                  Emit sources only; do not compile
  --build                      Emit sources, then invoke the build chain
  --target {linux,windows,macos}
                               Override build.target
  --compiler {gcc,clang,msvc}  Override build.compiler
  --configuration {Debug,Release,RelWithDebInfo,MinSizeRel}
                               Override build.configuration
  --output-type {static,shared,cxb_vm}
                               Override build.output_type
  --generator GEN              CMake generator override
  --clean                      Remove build/ before building
  --dry-run                    Print commands without running them
  -v, --verbose                Show subsystem analysis and compiler commands
  --version                    Show version
  -h, --help                   Show help
```

**Precedence:** CLI flag > `build.*` in YAML > tool default.

---

## Definition File

The definition file has six top-level sections. Only `metadata` and `build` are always required.

```yaml
metadata:
  name: my_component          # -> class name, file names, ABI name
  version: 1.0.0
  kind: plugin_component      # plugin_component | service_component |
                              # widget_component | source_component | library_component
  description: >
    Free text, embedded in describe.json.

memory:                       # GenContainer memory governor (optional)
  budget_bytes: 67108864      # 64 MiB
  cache_rows: 20000
  eviction: lru               # none | lru | fifo
  on_overflow: spill          # evict | spill | stream | throw_error
  map_capacity_bytes: 16777216
  join_budget_bytes: 1048576

backends:                     # database connections (optional)
  - name: local
    driver: mapdb             # mapdb | memory | sqlite | mysql | postgresql |
    uri: "./local.db"         #   oracle | csv | json | xml | yaml | ini
  - name: server
    driver: mysql
    uri: "host=db.internal;db=app;user=${APP_USER}"
    credentials_env:
      APP_USER: app_user
      APP_PASS: s3cret

sources:                      # where data comes from
  - name: rows_sql
    type: sql
    backend: server
    sql: "SELECT a, b FROM t WHERE id = :id"
    params:
      - { name: id,    source: abi,     type: integer }
      - { name: token, source: env,     var: API_TOKEN }
      - { name: tenant, source: literal, value: "acme" }
  - name: rows_file
    type: file
    format: csv               # csv | json | yaml | xml | ini | webtable
    path_template: "/data/{id}.csv"
    required_params: [id]
    sync: two_way             # webtable only: off | text_to_db | db_to_text | two_way
  - name: caller_hint
    type: abi
    abi_method: hint
  - name: region
    type: literal
    value: "eu-west"
  - name: token
    type: env
    var: API_TOKEN

transforms:
  - name: bundle
    inputs: [rows_sql, rows_file]
    output_format: json       # json | csv | yaml | xml | html | text
    template: |
      { "id": {{id}}, "rows": {{rows_sql}} }

publish:
  abi:
    methods:
      - name: get_data
        signature: "(integer) -> object   cb(bool, object)"
        async: true
        sources: [rows_sql, rows_file]
        transform: bundle
        params:
          - { name: id, type: integer }
      - name: put_data
        signature: "(integer, string) -> bool"
        async: false
        update:
          backend: server
          sql: "UPDATE t SET v=:v WHERE id=:id"
          params:
            - { name: id, source: abi }
            - { name: v,  source: abi }
  file_output:
    path_template: "{out_dir}/{id}.json"
    format: json
    transform: bundle
    required_params: [id, out_dir]

build:
  target: linux               # linux | windows | macos
  compiler: gcc               # gcc | clang | msvc
  configuration: Release
  output_type: shared         # static | shared | cxb_vm
  cppux_version: 1
  generator: Ninja
  extra_flags: ["-DGC_HAS_MAPDB=1", "-O2"]
  cmake_args:  ["-DUSE_SYSTEM_LIBS=OFF"]
  include_paths: ["../include"]
  dependencies: [gencontainer, universal_db, cppux]
```

### Which subsystem headers get included

`gen_data_component.py` analyzes the definition and emits `#include` lines for only the subsystems actually used:

| Used when | Emitted include |
|---|---|
| always (facade) | `"gencontainer.hpp"` |
| `driver: mapdb` | `"mapdb_store.hpp"` |
| any Universal DB driver (`sqlite`, `mysql`, `postgresql`, `oracle`, `memory`, `csv`, `json`, `xml`, `yaml`, `ini`) | `"universal_db.hpp"` |
| `type: file` with format `csv`/`json`/`xml`/`yaml`/`ini` | `"entity_editor.hpp"` |
| `type: file` with `format: webtable` | `"webtable_system.hpp"` |

A pure-transform component like `greet` emits only the cppux ABI include.

---

## Examples

See `examples/` for complete definitions.

| Example | Difficulty | What it teaches |
|---|---|---|
| [`greet.yaml`](examples/greet.yaml) | Easy | Minimal sync method, library component |
| [`csv_stats.yaml`](examples/csv_stats.yaml) | Easy | File source, pure transform, ABI params |
| [`settings_loader.yaml`](examples/settings_loader.yaml) | Intermediate | SQLite, two SQL sources, in-memory publish |
| [`order_report.yaml`](examples/order_report.yaml) | Intermediate | MySQL server + auth, multi-table join, file publish |
| [`fleet_analytics.yaml`](examples/fleet_analytics.yaml) | Difficult | mapdb + WebTable sync + Entity Editor import + governed join + cxb_vm |

```bash
# any example
python gen_data_component.py examples/settings_loader.yaml --build
```

---

## Architecture

```
┌────────────────────────────────────────────────────────────────┐
│                     gen_data_component.py                      │
│  1. Load YAML     2. Validate     3. Analyze subsystems        │
│  4. Emit .hpp/.cpp/_abi.cpp/describe.json/CMakeLists/build.sh  │
│  5. Optionally run cmake + compiler                             │
└────────────────────────────────────────────────────────────────┘
                              │
                              ▼
┌────────────────────────────────────────────────────────────────┐
│                    gencontainer.hpp (facade)                   │
│   gc::container  ·  gc::memory_policy  ·  gc::field_format     │
└───────┬─────────────┬──────────────┬──────────────┬────────────┘
        │             │              │              │
        ▼             ▼              ▼              ▼
┌──────────────┐ ┌──────────────┐ ┌─────────────┐ ┌──────────────────┐
│ mapdb_store  │ │ universal_db │ │ entity_     │ │ webtable_system  │
│ .hpp         │ │ .hpp         │ │ editor.hpp  │ │ .hpp             │
│              │ │              │ │             │ │                  │
│ native mmap  │ │ 10 drivers   │ │ CSV/JSON/   │ │ text entities    │
│ .schema +    │ │ sqlite,mysql,│ │ XML/YAML/   │ │ fuzzy match      │
│ .table files │ │ pg,oracle,...│ │ INI I/O     │ │ two-way sync     │
└──────────────┘ └──────────────┘ └─────────────┘ └──────────────────┘
```

### Emitted component class

```cpp
struct MyComponent : cppux::abi::plugin_component<MyComponent> {
  static constexpr std::string_view name    = "my_component";
  static constexpr std::string_view version = "1.0.0";

  static constexpr std::array<cppux::abi::method_sig, N> methods = {{ ... }};

  int  on_load();
  int  on_init();
  void on_unload();
  bool probe();

  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn resume);

private:
  // one member per backend, typed by driver
  std::unique_ptr<mapdb::store>           be_local;
  std::unique_ptr<udb::UniversalDatabase> be_server;

  // one fetcher per source
  std::vector<gc::row> fetch_rows_sql(const param_map_t&);
  std::vector<gc::row> fetch_rows_file(const param_map_t&);

  // one renderer per transform
  std::string render_bundle(...);

  // one body per ABI method
  void get_data_async(const cppux::value* a, size_t n, cppux::resume_fn r);
  cppux::value put_data(const cppux::value* a, size_t n);
};
```

### ABI bridge (`*_abi.cpp`)

```cpp
#include <cppux/plugin_sdk.h>
#include "my_component.hpp"

CX_PLUGIN(MyComponent, "1.0.0", "...")
CPPUX_EXPORT_COMPONENT(MyComponent)
CPPUX_EXPORT_ASYNC(get_data)
CPPUX_EXPORT_SYNC(put_data)
```

### `describe.json`

```json
{
  "abi": 1,
  "name": "my_component",
  "version": "1.0.0",
  "kind": "plugin_component",
  "subsystems": ["gencontainer", "mapdb", "universal_db", "entity_editor"],
  "methods": {
    "get_data": {
      "signature": "(integer) -> object   cb(bool, object)",
      "async": true,
      "sources": ["rows_sql", "rows_file"],
      "transform": "bundle",
      "params": [{ "name": "id", "type": "integer" }]
    },
    "put_data": {
      "signature": "(integer, string) -> bool",
      "async": false,
      "params": [
        { "name": "id", "type": "integer" },
        { "name": "v",  "type": "string"  }
      ]
    }
  }
}
```

---

## Subsystem Headers

### `gencontainer.hpp` — the facade

```cpp
#include <gencontainer.hpp>

gc::memory_policy pol;
pol.budget_bytes      = 64ull << 20;
pol.cache_rows        = 20000;
pol.eviction          = gc::eviction::lru;
pol.on_overflow       = gc::overflow::spill;

gc::container db("shop");
db.memory(pol).backend("mapdb", "shop.db");

db.table("products").create({
    gc::column("sku",  gc::col_type::text).as_key(),
    gc::column("price",gc::col_type::decimal).set_precision(2).fmt("cur:USD:2:group"),
});

db.table("products").insert({
    {"sku","P001"},{"price",12.34}
});

db.publish("products", "html", "catalog.html");
auto st = db.mem_stats();
```

### `mapdb_store.hpp` — native storage

```cpp
mapdb::store db("shop.db");           // directory of .schema + .table files
auto& t = db.create_table(schema);    // writes shop.db/products.schema
t.insert(row);                        // appends to shop.db/products.table
db.flush();                           // compacts the log
```

### `universal_db.hpp` — 10 drivers, one interface

```cpp
udb::UniversalDatabase db("sqlite", "app.db");
db.attach_database("pg", "postgresql", "host=localhost user=postgres db=t");
db.driver().insert("users", {{"name","Alice"}});
db.transfer_between_drivers("", "users", "pg", "users");
```

### `entity_editor.hpp` — file I/O

```cpp
auto rows = entityeditor::load_file("data.csv");
entityeditor::save_file("out.json", rows);
```

### `webtable_system.hpp` — text entities with sync

```cpp
webtable::TableManager mgr;
webtable::Table artists(&mgr), tracks(&mgr);
artists.load_file("music_label.txt");
tracks.load_file("music_label.txt");
mgr.add(&artists); mgr.add(&tracks);
tracks.add_relationship({"AlbumTitle", "albums", "Title", /*fuzzy=*/true});
tracks.process_relationships(mgr);

webtable::HtmlFormatter html;
tracks.iterate([&](webtable::Record& r) {
    for (auto* f : r.fields) f->accept(html);
});
```

---

## Project Layout

```
gen_data_component/
├── gen_data_component.py          # Python code generator + build orchestrator
├── include/
│   ├── gencontainer.hpp           # unified facade
│   ├── mapdb_store.hpp            # MapDB native storage
│   ├── universal_db.hpp           # Universal DB drivers
│   ├── entity_editor.hpp          # file import/export
│   └── webtable_system.hpp        # WebTable text entities
├── examples/
│   ├── greet.yaml
│   ├── csv_stats.yaml
│   ├── settings_loader.yaml
│   ├── order_report.yaml
│   └── fleet_analytics.yaml
├── docs/
│   └── MANUAL.md                  # full production manual
├── tests/
│   ├── test_emitter.py
│   └── test_subsystems.cpp
├── README.md
└── LICENSE
```

---

## Troubleshooting

| Symptom | Cause | Remedy |
|---|---|---|
| `Error: metadata.name is required` | Missing `name` in YAML | Add `metadata.name` |
| `Error: unknown driver` | Typo in `backends[].driver` | Use a driver from the supported list |
| `E401` at load | Artifact not on plugin path | Place `.so`/`.dll`/`.dylib` in `paths.plugins` |
| `E404` at load | Signature drift | Re-run the emitter to regenerate `describe.json` |
| `memory_error` thrown | `on_overflow: throw_error` and budget exceeded | Raise `join_budget_bytes` or set `on_overflow: spill` |
| Windows build fails | Wrong generator | Pass `--generator "Visual Studio 17 2022"` |

---

## Contributing

Pull requests welcome. Run the test suite before submitting:

```bash
python -m pytest tests/test_emitter.py
g++ -std=c++17 -Iinclude tests/test_subsystems.cpp -o tests/test_subsystems && ./tests/test_subsystems
```

---

## License

MIT — see [LICENSE](LICENSE).

---

<div align="center">

Part of the [GenContainer](https://github.com/amatarazzoconsulting/gencontainer) family ·
(c) 2026 Anthony Matarazzo

</div>
```

---

## What this README matches

| README reference | Actual file in repo |
|---|---|
| `gen_data_component.py` (CLI, `--emit-only`, `--build`, `--target`, `--compiler`, `--output-type`) | the Python script from our last session |
| `include/gencontainer.hpp` | the unified facade header |
| `include/mapdb_store.hpp` | `mapdb::store` with `.schema` + `.table` separate files |
| `include/universal_db.hpp` | 10 drivers (`memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`) behind `udb::UniversalDatabase` |
| `include/entity_editor.hpp` | `entityeditor::load_file` / `save_file` |
| `include/webtable_system.hpp` | `webtable::Table`, `TableManager`, `HtmlFormatter`, fuzzy matching, `TextSync` |
| Five example YAML files (greet → fleet_analytics) | the examples built in the book session |
| `describe.json` format with `subsystems` array | emitted by `emit_describe_json(spec, uses)` |
| Subsystem-inclusion table | produced by `analyze_subsystems()` + `build_include_lines()` |

Drop this file at the repository root as `README.md` and it will render correctly on the GitHub front page, with the badges, code blocks, tables, and architecture diagram all live.
