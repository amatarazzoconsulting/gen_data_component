# GenContainer Component Builder
## Production Manual — `gen_data_component.py`

**Version 2.0.0** · **(c) Anthony Matarazzo 2026** · MIT License
**Applies to:** `gen_data_component.py`, `gencontainer.hpp`, cppux Plugin ABI 1

> Save this document as `MANUAL.md`. It is the normative production reference for the component builder, the input definition file, the emitted C++ component, and the plugin ABI.

---

## Table of Contents

- **Part I — Overview**
  - 1. Introduction
  - 2. Architecture
  - 3. Installation
- **Part II — The Command-Line Tool**
  - 4. Command-Line Reference
  - 5. Invocation Workflow
- **Part III — The Input Definition File**
  - 6. Definition File Format
  - 7. `metadata`
  - 8. `memory`
  - 9. `backends`
  - 10. `sources`
  - 11. `transforms`
  - 12. `publish`
  - 13. `build`
  - 14. Complete Annotated Reference
- **Part IV — The Emitted Code**
  - 15. Generated Files
  - 16. The C++ Component Class
  - 17. Emitted Function Reference
  - 18. The ABI Bridge
  - 19. `describe.json`
- **Part V — The Plugin ABI**
  - 20. cppux ABI 1
  - 21. Value Marshalling
  - 22. Sync and Async Paths
  - 23. Load-Time Validation and Error Codes
- **Part VI — The Engine**
  - 24. `gencontainer.hpp` Runtime API
  - 25. Memory Governor
  - 26. Formatting Layer
  - 27. WebTable and Dual-Entity Sync
  - 28. Transfer and Bulk Operations
- **Part VII — Examples**
  - 29. Five Worked Examples (Easy → Difficult)
- **Part VIII — Operations**
  - 30. Runtime Behavior and Parameter Resolution
  - 31. Error Handling
  - 32. Security
  - 33. Troubleshooting
- **Appendices**
  - A. Driver Support Matrix
  - B. Connection String Formats
  - C. Format Spec Grammar
  - D. Exit Codes
  - E. Glossary

---

# Part I — Overview

## 1. Introduction

`gen_data_component.py` is a **console-based code emitter and build orchestrator**. You describe a component in a single YAML definition file; the tool emits a complete, compilable C++ component and then invokes the platform compiler to produce a binary artifact.

The emitted component is powered by **`gencontainer.hpp`**, the unified database facade that integrates:

| Subsystem | Role |
|---|---|
| **MapDB** | Native memory-mapped backend; schemas and tables kept as *separate files*. |
| **Universal DB** | Drivers for `memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, plus file formats `csv`, `json`, `xml`, `yaml`, `ini`. |
| **Entity Editor** | Import/export of structured files with type detection. |
| **WebTableSystem** | Text-based relational entities with visitor formatting, fuzzy text→ID resolution, and two-way sync. |

### 1.1 What the tool is

- A **code emitter**: turns YAML into C++ source, ABI bridge, manifest, CMake project, and build script.
- A **build orchestrator**: shells out to `gcc`, `clang`, or MSVC (`vc`) via CMake to compile for Linux, Windows, or macOS.
- A **contract generator**: emits `describe.json`, the cppux ABI manifest that the host verifies at load time.

### 1.2 What the tool is not

- It is not a database server, a runtime, or a GUI. It produces code; the produced code runs under a cppux host or standalone.
- It does not execute queries at build time. All data access happens at component runtime.

### 1.3 Design philosophy

1. **One file in, one artifact out.** A single YAML definition fully determines the component.
2. **Hybrid data sources.** A component may pull some data from a database and other data from the ABI caller, files, literals, or the environment — mixed freely.
3. **Data component or pure transform.** The emitted component can be a full database object, or a stateless input→output transform driven entirely by ABI parameters.
4. **Memory-governed.** Every emitted component exposes GenContainer's memory policy (budget, cache, eviction, spill).
5. **Honest ABI.** Unsupported operations return typed failures; capability is probed, never faked (cppux mandates R1–R5).

---

## 2. Architecture

```
                       ┌─────────────────────────────┐
  definition.yaml ───▶ │   gen_data_component.py      │
                       │  parse → validate → emit     │
                       └───────────────┬─────────────┘
                                       │ writes
            ┌──────────────────────────┼───────────────────────────┐
            ▼                          ▼                           ▼
    <name>.hpp / .cpp          <name>_abi.cpp              describe.json
    (component class)          (cppux C ABI bridge)        (contract)
            │                          │                           │
            └────────────┬─────────────┘                           │
                         ▼                                         │
                 CMakeLists.txt  +  build.sh/.bat                  │
                         │                                         │
                         ▼  invokes compiler                       │
              lib<name>.so / .dll / .dylib  ◀──── verified ───────┘
                    (or static .o/.lib, or cxb_vm plugin)
```

At runtime the compiled component is a thin shell over `gencontainer.hpp`:

```
cppux host  ──cx_<method>──▶  ABI bridge  ──▶  component::invoke
                                                   │
                                                   ├─ fetch_<source>()   (SQL / file / abi)
                                                   ├─ render_<transform>()
                                                   └─ gc::container engine
                                                        (mapdb / udb / webtable)
```

---

## 3. Installation

### 3.1 Prerequisites

```bash
# Python (the emitter)
python3 --version          # 3.8+
pip install pyyaml

# Compiler — pick your platform
# Linux (gcc)
sudo apt-get install build-essential cmake
# Linux (clang)
sudo apt-get install clang cmake
# macOS
xcode-select --install     # provides clang
brew install cmake
# Windows
# Visual Studio 2022 → "Desktop development with C++"  +  CMake
```

### 3.2 Engine dependencies

The emitted component links against the GenContainer family. Place these headers/libraries on your include/link paths:

| Dependency | Needed when |
|---|---|
| `gencontainer.hpp` | Always. |
| `universal_db/universal_db.hpp` | Any SQL/file driver backend. |
| `mapdb.hpp` | `driver: mapdb`. |
| `document_parser.hpp` | Entity Editor import (XML/YAML/CSS). |
| `cppux/plugin_sdk.h`, `cppux/abi/component.hpp` | Any plugin output. |

### 3.3 Verifying the install

```bash
python gen_data_component.py --version
python gen_data_component.py --help
```

---

# Part II — The Command-Line Tool

## 4. Command-Line Reference

```text
usage: gen_data_component.py DEFINITION.yaml [options]

positional arguments:
  DEFINITION.yaml              Component definition file (YAML).

options:
  -o, --out DIR                Output directory.
                               Default: ./gen/<metadata.name lowercase>
  --emit-only                  Emit sources; do not compile.
  --build                      Emit sources, then invoke the build chain.
  --target {linux,windows,macos}
                               Override build.target.
  --compiler {gcc,clang,msvc}  Override build.compiler.
  --configuration {Debug,Release,RelWithDebInfo,MinSizeRel}
                               Override build.configuration.
  --output-type {static,shared,cxb_vm}
                               Override build.output_type.
  --generator GEN              CMake generator override
                               (e.g. Ninja, "Unix Makefiles",
                                "Visual Studio 17 2022").
  --clean                      Remove the build directory before building.
  --dry-run                    Print the compiler/CMake commands without running them.
  -v, --verbose                Show emitted code paths and compiler commands.
  --version                    Show tool version and exit.
  -h, --help                   Show help and exit.
```

### 4.1 Option semantics

| Option | Effect | Notes |
|---|---|---|
| `-o/--out` | Sets the emit directory. Created if missing. | The build happens inside `<out>/build`. |
| `--emit-only` | Stops after writing source files. | Use to inspect generated code. |
| `--build` | Continues to compilation. | Requires a working toolchain. |
| `--target` | Chooses platform. | Selects build script flavour and path conventions. |
| `--compiler` | Chooses toolchain. | `msvc` implies Windows + Visual Studio generator. |
| `--configuration` | CMake build type. | `Release` enables `-O2`/`/O2`. |
| `--output-type` | Artifact kind. | `static`→archive/object; `shared`→dynamic lib; `cxb_vm`→VM plugin. |
| `--generator` | Forces a CMake generator. | Overrides the auto-selected default. |
| `--clean` | Deletes `build/` first. | Guarantees a fresh build. |
| `--dry-run` | Echoes commands only. | Safe for CI validation. |

### 4.2 Precedence

Command-line overrides **win over** the definition file. Order of resolution:

```
CLI flag  >  build.* in YAML  >  tool default
```

Defaults when nothing is specified: `target=linux`, `compiler=gcc`, `configuration=Release`, `output_type=shared`, `cppux_version=1`.

---

## 5. Invocation Workflow

```bash
# 1) Emit only — inspect the generated code
python gen_data_component.py component.yaml --emit-only

# 2) Emit + build for the current platform
python gen_data_component.py component.yaml --build

# 3) Cross-target / cross-compiler
python gen_data_component.py component.yaml --target windows --compiler msvc --build
python gen_data_component.py component.yaml --target macos  --compiler clang --build
python gen_data_component.py component.yaml --target linux  --compiler gcc   --build

# 4) Static library, clean build, verbose
python gen_data_component.py component.yaml --build --output-type static --clean -v

# 5) Preview commands without compiling (CI lint)
python gen_data_component.py component.yaml --build --dry-run
```

### 5.1 What happens on `--build`

1. Sources are emitted into `--out`.
2. A `build/` directory is created (wiped if `--clean`).
3. The tool runs CMake configure with the chosen generator and `-D` args from `build.cmake_args`.
4. The tool runs `cmake --build` with parallel jobs (`nproc` / `sysctl hw.ncpu` / `%NUMBER_OF_PROCESSORS%`).
5. The artifact lands in `build/` (or `build/<Configuration>/` for MSVC multi-config).
6. Exit code `0` on success; non-zero on compiler or CMake failure (see Appendix D).

---

# Part III — The Input Definition File

## 6. Definition File Format

The definition file is **YAML 1.1/1.2**. It has six top-level sections. Only `metadata` and `build` are always required; `backends` is required only if a `sql` source uses one.

### 6.1 YAML conventions used

| Convention | Meaning | Example |
|---|---|---|
| `key: value` | Scalar assignment. | `name: greet` |
| `- item` | List element. | `- gencontainer` |
| `key: {a: 1}` | Inline map. | `- { name: id, type: integer }` |
| `|` block scalar | Preserves newlines; used for SQL/templates. | `sql: |` |
| `>` folded scalar | Folds newlines into spaces; used for descriptions. | `description: >` |
| `"..."` | Quote when a value contains `:` `{}` or leading/trailing space. | `uri: "host=x;db=y"` |
| `${VAR}` | Expanded from the process environment at emit time (in `uri`). | `user=${APP_USER}` |

### 6.2 Comments

Lines beginning with `#` are ignored. Use them liberally — the file is meant to be read by humans.

### 6.3 Validation rules

The emitter validates before emitting and exits with a clear message on:

- Missing `metadata.name` or `metadata.version`.
- Unknown `metadata.kind` or `build.target`/`compiler`/`output_type`.
- A `sql` source referencing an undefined `backend`.
- A `transform` referencing an undefined source.
- A `publish.abi.methods[].transform` referencing an undefined transform.
- A `file` source with `required_params` not producible from `abi`/`literal`/`env`.
- Duplicate source/transform/method names.

---

## 7. `metadata`

Identifies the component. Drives file names, the C++ class name, and the ABI identity.

| Key | Type | Required | Meaning |
|---|---|---|---|
| `name` | string | ✅ | Component identifier. Becomes the C++ class, file base names, and ABI `name`. Must be a valid identifier (letters, digits, `_`). |
| `version` | string | ✅ | Semantic version, embedded in the ABI and manifest. |
| `kind` | enum | ✅ | Selects the cppux CRTP base alias. One of: `plugin_component`, `service_component`, `widget_component`, `source_component`, `library_component`. |
| `description` | string | — | Free text stored in `describe_json`. Use a `>` block for multi-line. |

**`kind` guidance**

| Kind | Use when |
|---|---|
| `plugin_component` | General capability plugin (default choice). |
| `service_component` | Long-lived background service. |
| `widget_component` | UI-bound component. |
| `source_component` | Primarily produces data (feeds others). |
| `library_component` | Pure functions/utilities (e.g. `greet`). |

```yaml
metadata:
  name: settings_loader
  version: 1.3.0
  kind: service_component
  description: >
    Loads a user's settings from SQLite and returns them as an object.
```

---

## 8. `memory` *(optional)*

Configures the GenContainer memory governor baked into the emitted component. If omitted, engine defaults apply (64 MiB budget).

| Key | Type | Default | Meaning |
|---|---|---|---|
| `budget_bytes` | int | `67108864` (64 MiB) | Total RAM the component may hold (cache + joins). |
| `cache_rows` | int | `50000` | Max rows kept in the LRU read cache. |
| `eviction` | enum | `lru` | `none` \| `lru` \| `fifo`. |
| `on_overflow` | enum | `spill` | `evict` \| `spill` \| `stream` \| `throw_error`. Behaviour when a join/index exceeds budget. |
| `map_capacity_bytes` | int | auto | Per-table mapdb file capacity. `0` → `min(budget, 64 MiB)`. |
| `join_budget_bytes` | int | `budget/4` | Build-side budget for governed joins. |
| `scan_block_rows` | int | `4096` | Streaming / block-nested-loop block size. |
| `spill_dir` | string | `<store>/.spill` | Where spill files are written. |

```yaml
memory:
  budget_bytes: 67108864
  cache_rows: 20000
  eviction: lru
  on_overflow: spill
  map_capacity_bytes: 16777216
  join_budget_bytes: 1048576
```

---

## 9. `backends` *(list, optional)*

Database connections the component may open. Each backend is referenced by `sources[].backend`.

| Key | Type | Required | Meaning |
|---|---|---|---|
| `name` | string | ✅ | Logical handle referenced by sources. |
| `driver` | enum | ✅ | `mapdb`, `memory`, `sqlite`, `mysql`, `postgresql`, `oracle`, `csv`, `json`, `xml`, `yaml`, `ini`. |
| `uri` | string | ✅ | Connection string or path. `${VAR}` is expanded from the environment. |
| `credentials_env` | map | — | Maps placeholder names to environment variables for username/password. Keeps secrets out of the file. |

### 9.1 Driver → connection string

| Driver | `uri` format | Example |
|---|---|---|
| `mapdb` | directory path | `./fleet.db` |
| `memory` | empty | `""` |
| `sqlite` | file path or `:memory:` | `app.db` |
| `mysql` | `host= user= password= db= port=` | `host=localhost user=root password=p db=test port=3306` |
| `postgresql` | `host= port= dbname= user= password=` | `host=localhost port=5432 dbname=test user=postgres` |
| `oracle` | `user= password= db= host= port=` | `user=scott password=tiger db=orcl host=localhost port=1521` |
| `csv`/`json`/`xml`/`yaml`/`ini` | file path | `data.csv` |

(Full formats in Appendix B.)

```yaml
backends:
  - name: local
    driver: mapdb
    uri: "./local.db"

  - name: shop
    driver: mysql
    uri: "host=db.internal;db=shop;user=${SHOP_USER}"
    credentials_env:
      SHOP_USER: shop_reader
      SHOP_PASS: r3adOnly!
```

> **Security:** never hard-code passwords in `uri`. Use `${VAR}` plus `credentials_env` and set the variables in the environment. (See Chapter 32.)

---

## 10. `sources` *(list)*

Where data comes from. Each source has a `name` referenced by transforms and publish, and a `type` that determines the remaining keys.

### 10.1 Common keys

| Key | Type | Meaning |
|---|---|---|
| `name` | string | Logical name referenced elsewhere. |
| `type` | enum | `sql` \| `abi` \| `file` \| `literal` \| `env` \| `transform`. |

### 10.2 `type: sql`

Run a query against a backend. Supports multi-table `JOIN`s.

| Key | Meaning |
|---|---|
| `backend` | Which `backends[].name` runs it. |
| `sql` | Query text (block scalar). Named parameters use `:name`. |
| `params` | List of parameter bindings (see 10.6). |

```yaml
- name: prefs
  type: sql
  backend: shop
  sql: |
    SELECT pref_key, pref_value
    FROM user_preferences
    WHERE user_id = :user_id
  params:
    - { name: user_id, source: abi, type: integer }
```

### 10.3 `type: file`

Read a file into a source.

| Key | Meaning |
|---|---|
| `format` | `csv` \| `json` \| `yaml` \| `xml` \| `ini` \| `webtable`. |
| `path_template` | Path with `{param}` placeholders filled at run time. |
| `required_params` | Params that must be present to build the path. |
| `sync` | *(webtable only)* `off` \| `text_to_db` \| `db_to_text` \| `two_way`. |

```yaml
- name: profile
  type: file
  format: json
  path_template: "/data/users/{user_id}/profile.json"
  required_params: [user_id]
```

### 10.4 `type: abi`

A value supplied by the ABI caller at run time.

| Key | Meaning |
|---|---|
| `abi_method` | Name of the injected value. |

```yaml
- name: caller_hint
  type: abi
  abi_method: last_cache_hit
```

### 10.5 `type: literal` / `type: env`

| Type | Key | Meaning |
|---|---|---|
| `literal` | `value` | Constant. |
| `env` | `var` | Environment variable to read at run time. |

```yaml
- name: region
  type: literal
  value: "eu-west"
- name: api_token
  type: env
  var: API_TOKEN
```

### 10.6 Parameter bindings (`params`)

Used by `sql` sources. Each binding says **where a `:name` value comes from**.

| Key | Meaning |
|---|---|
| `name` | Matches a `:name` token in the SQL. |
| `source` | `abi` \| `literal` \| `env` \| `file`. |
| `type` | `integer` \| `number` \| `string` \| `boolean` (for `abi`). |
| `value` | Constant (when `source: literal`). |
| `var` | Environment variable (when `source: env`). |

This is how you express *"some information comes from a database, other information comes from the ABI"* — SQL gathers DB data, while `:name` params are satisfied from the caller, literals, or the environment.

---

## 11. `transforms` *(list, optional)*

Combine sources and render output markup. Templates are declared **here** and referenced by `publish`.

| Key | Meaning |
|---|---|
| `name` | Logical name referenced by `publish`. |
| `inputs` | Source names to combine. |
| `output_format` | `json` \| `csv` \| `yaml` \| `xml` \| `html` \| `text`. |
| `template` | Markup template (block scalar). |

### 11.1 Template syntax

| Token | Meaning |
|---|---|
| `{{param}}` | Insert a resolved parameter (e.g. `{{user_id}}`, `{{now}}`). |
| `{{source.column}}` | Insert a formatted field from a single-row source. |
| `{{source}}` | Insert the whole source (serialized per `output_format`). |
| `{{#source}} … {{/source}}` | Loop over a multi-row source; inside, `{{column}}` refers to the current row. |

Values inserted through `{{source.column}}` pass through the **formatting layer**, so schema format specs (currency, hex, dates, etc.) are applied automatically.

```yaml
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
```

---

## 12. `publish`

What the component exposes. Two sub-sections: `abi` and `file_output`.

### 12.1 `publish.abi.methods` *(list)*

Each entry becomes an exported ABI method.

| Key | Type | Meaning |
|---|---|---|
| `name` | string | Exported name → becomes `cx_<name>`. |
| `signature` | string | cppux signature, e.g. `(integer) -> object   cb(bool, object)`. |
| `async` | bool | `true` → callback/async entry point; `false` → sync. |
| `sources` | list | Sources fetched before returning. |
| `transform` | string | Optional transform to run on fetched sources. |
| `params` | list | ABI arguments `{name, type}`. |
| `update` | map | Write path for mutations: `{backend, sql, params}`. |

**Read method** (gather → transform → return in memory):

```yaml
- name: get_settings
  signature: "(integer, integer) -> object   cb(bool, object)"
  async: true
  sources: [prefs, theme]
  transform: settings
  params:
    - { name: user_id,  type: integer }
    - { name: theme_id, type: integer }
```

**Write method** (mutation via SQL):

```yaml
- name: set_pref
  signature: "(integer, string, string) -> bool"
  async: false
  update:
    backend: shop
    sql: "UPDATE user_preferences SET pref_value=:v WHERE user_id=:id AND pref_key=:k"
    params:
      - { name: id, source: abi }
      - { name: k,  source: abi }
      - { name: v,  source: abi }
```

### 12.2 `publish.file_output` *(optional)*

Also write the result to a file.

| Key | Meaning |
|---|---|
| `path_template` | Output path with `{param}` placeholders. |
| `format` | Output format. |
| `transform` | Transform that produces the body. |
| `required_params` | Params required to build the path. |

```yaml
file_output:
  path_template: "{output_dir}/{user_id}_settings.json"
  format: json
  transform: settings
  required_params: [user_id, output_dir]
```

---

## 13. `build`

Controls the emitted build chain.

| Key | Values | Meaning |
|---|---|---|
| `target` | `linux` \| `windows` \| `macos` | Platform. |
| `compiler` | `gcc` \| `clang` \| `msvc` | Toolchain invoked. |
| `configuration` | `Debug` \| `Release` \| `RelWithDebInfo` \| `MinSizeRel` | CMake build type. |
| `output_type` | `static` \| `shared` \| `cxb_vm` | Artifact kind. |
| `cppux_version` | int | Plugin ABI version (`CX_ABI_VERSION`). |
| `generator` | string | CMake generator override. |
| `extra_flags` | list | Extra compiler flags/defines. |
| `cmake_args` | list | Extra `-D` CMake arguments. |
| `include_paths` | list | Extra include directories. |
| `link_libraries` | list | Extra libraries to link by name/path. |
| `dependencies` | list | Named libraries to find & link (`gencontainer`, `universal_db`, `cppux`, …). |

**`output_type` mapping**

| Value | Linux | Windows | macOS |
|---|---|---|---|
| `static` | `.a` / `.o` | `.lib` / `.obj` | `.a` / `.o` |
| `shared` | `.so` | `.dll` | `.dylib` |
| `cxb_vm` | `.so` (VM plugin) | `.dll` (VM plugin) | `.dylib` (VM plugin) |

```yaml
build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: cxb_vm
  cppux_version: 1
  generator: Ninja
  extra_flags: ["-DGC_HAS_MAPDB=1", "-O2"]
  cmake_args:  ["-DUSE_SYSTEM_LIBS=OFF"]
  include_paths: ["../include"]
  dependencies: [gencontainer, universal_db, cppux]
```

---

## 14. Complete Annotated Reference

The full skeleton with every key:

```yaml
metadata:
  name: my_component          # → class name, file names, ABI name
  version: 1.0.0              # → ABI + manifest version
  kind: plugin_component      # plugin|service|widget|source|library
  description: >              # free text → describe_json
    What this component does.

memory:                       # GenContainer memory governor
  budget_bytes: 67108864
  cache_rows: 50000
  eviction: lru               # none|lru|fifo
  on_overflow: spill          # evict|spill|stream|throw_error
  map_capacity_bytes: 0       # 0 = auto
  join_budget_bytes: 0        # 0 = budget/4
  scan_block_rows: 4096
  spill_dir: ""               # default <store>/.spill

backends:
  - name: server
    driver: mysql             # mapdb|memory|sqlite|mysql|postgresql|oracle|csv|json|xml|yaml|ini
    uri: "host=db;db=app;user=${APP_USER}"
    credentials_env:
      APP_USER: app_user
      APP_PASS: s3cret

sources:
  - name: rows_sql
    type: sql
    backend: server
    sql: "SELECT a, b FROM t WHERE id = :id"
    params:
      - { name: id, source: abi, type: integer }
      - { name: k,  source: literal, value: "x" }
      - { name: t,  source: env, var: TOKEN }
  - name: rows_file
    type: file
    format: csv               # csv|json|yaml|xml|ini|webtable
    path_template: "/data/{id}.csv"
    required_params: [id]
    sync: two_way             # webtable only
  - name: caller_val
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
    output_format: json       # json|csv|yaml|xml|html|text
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
  target: linux               # linux|windows|macos
  compiler: gcc               # gcc|clang|msvc
  configuration: Release
  output_type: shared         # static|shared|cxb_vm
  cppux_version: 1
  generator: Ninja
  extra_flags: ["-DGC_HAS_MAPDB=1", "-O2"]
  cmake_args:  ["-DUSE_SYSTEM_LIBS=OFF"]
  include_paths: ["../include"]
  link_libraries: []
  dependencies: [gencontainer, universal_db, cppux]
```

---

# Part IV — The Emitted Code

## 15. Generated Files

For a component named `settings_loader`, the emitter writes into the output directory:

| File | Purpose |
|---|---|
| `settings_loader.hpp` | Component class declaration + inline engine wiring. |
| `settings_loader.cpp` | Method implementations. |
| `settings_loader_abi.cpp` | cppux C ABI bridge (exported symbols). |
| `describe.json` | ABI contract/manifest. |
| `CMakeLists.txt` | Build configuration. |
| `build.sh` *or* `build.bat` | Platform build script. |
| `gen/abi/component.hpp` | cppux abstract template (emitted into every build). |

---

## 16. The C++ Component Class

The emitter produces a CRTP component derived from the cppux abstract base. For `settings_loader`:

```cpp
// settings_loader.hpp  (emitted)
#pragma once
#include <gencontainer/gencontainer.hpp>
#include <universal_db/universal_db.hpp>
#include <cppux/abi/component.hpp>
#include <string>
#include <vector>
#include <unordered_map>

struct SettingsLoader
    : cppux::abi::service_component<SettingsLoader> {
  static constexpr std::string_view kind_name = "service";
  static constexpr std::string_view name      = "settings_loader";
  static constexpr std::string_view version   = "1.3.0";

  using param_map_t = std::unordered_map<std::string, std::string>;

  // Method signatures mirror describe.json
  static constexpr std::array<cppux::abi::method_sig, 1> methods = {{
    {"get_settings", "(integer,integer)->object cb(bool,object)", true},
  }};

  // Lifecycle hooks
  int  on_load();
  int  on_init();
  int  on_start();
  void on_stop();
  void on_unload();
  bool probe();                       // R5 honest capability probe

  // Sync / async dispatch
  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n,
                    cppux::resume_fn r);

private:
  gc::container     gc_{"settings_loader"};   // the engine
  gc::memory_policy policy_;

  // Source fetchers (one per source)
  std::vector<gc::row> fetch_prefs(const param_map_t&);
  std::vector<gc::row> fetch_theme(const param_map_t&);

  // Transform renderers (one per transform)
  std::string render_settings(
      const std::unordered_map<std::string, std::vector<gc::row>>& src,
      const param_map_t& params);

  // ABI method bodies
  void get_settings_async(const cppux::value* a, size_t n, cppux::resume_fn r);

  // Helpers
  static std::string substitute_named(std::string s, const std::string& k,
                                      const std::string& v);
};
```

---

## 17. Emitted Function Reference

This chapter is the heart of the manual: **what each output function does in C++.**

### 17.1 Lifecycle

| Function | Signature | What it does |
|---|---|---|
| `on_load` | `int on_load()` | Runs when the library is loaded. Validates presence of required backends. Returns `0` on success, non-zero to abort load. |
| `on_init` | `int on_init()` | Applies `memory_policy` to `gc_`, opens each backend via `gc_.backend(driver, uri)`. Returns `0` on success. |
| `on_start` | `int on_start()` | Optional warm-up (e.g. pre-warm caches, load webtable entities). |
| `on_stop` | `void on_stop()` | Quiesces background work before unload. |
| `on_unload` | `void on_unload()` | Calls `gc_.save()` to flush mapdb tables and sync text entities; releases resources. |
| `probe` | `bool probe()` | Returns whether the component can actually operate (e.g. backends reachable). Must be honest (R5). |

### 17.2 Dispatch

| Function | Signature | What it does |
|---|---|---|
| `invoke` | `cppux::value invoke(string_view m, const cppux::value* a, size_t n)` | Routes a synchronous method name to its body. Returns `unsupported(m)` (typed failure) for unknown names (R4). |
| `invoke_async` | `void invoke_async(string_view m, const cppux::value* a, size_t n, cppux::resume_fn r)` | Routes an async method to its worker; must call `r(value, err)` exactly once. |

### 17.3 Source fetchers

One `fetch_<name>` per source.

| Source type | Emitted signature | What it does |
|---|---|---|
| `sql` | `std::vector<gc::row> fetch_<name>(const param_map_t&)` | Substitutes `:param` tokens from the param map, executes against the bound backend, streams the result set into a vector of rows. |
| `file` | `std::vector<gc::row> fetch_<name>(const param_map_t&)` | Builds the path from `path_template`, imports the file (CSV/JSON/YAML/XML/INI/webtable) into rows. For `webtable`, also attaches with the configured `sync` mode. |
| `abi` | `gc::value fetch_<name>(const param_map_t&)` | Returns the caller-injected value passed through the param map. |
| `literal`/`env` | *(inlined)* | Resolved during parameter building, not emitted as a function. |

**Example emitted body for a `sql` source:**

```cpp
std::vector<gc::row> SettingsLoader::fetch_prefs(const param_map_t& params) {
    std::string sql = R"SQL(
      SELECT pref_key, pref_value
      FROM user_preferences
      WHERE user_id = :user_id
    )SQL";
    for (const auto& kv : params)
        sql = substitute_named(sql, ":" + kv.first, kv.second);
    return gc_.query_rows("server", sql);   // engine executes + streams
}
```

### 17.4 Transform renderers

One `render_<name>` per transform.

| Function | Signature | What it does |
|---|---|---|
| `render_<name>` | `std::string render_<name>(const std::unordered_map<std::string, std::vector<gc::row>>&, const param_map_t&)` | Expands the template: replaces `{{param}}` with resolved params, `{{source.column}}` with the *formatted* field value, `{{source}}` with the serialized source, and loops `{{#source}}…{{/source}}` over multi-row sources. Returns the final string in `output_format`. |

### 17.5 ABI method bodies

One body per `publish.abi.methods[]` entry.

| Method kind | Emitted function | What it does |
|---|---|---|
| Read + transform (async) | `void <name>_async(args, n, resume)` | Builds `param_map_t` from ABI args → calls each `fetch_<source>` → calls `render_<transform>` → parses result to a value → `resume(value, "")`. On error → `resume(null, err)`. |
| Read + transform (sync) | `cppux::value <name>(args, n)` | Same pipeline, returns the value directly. |
| Write/update | `cppux::value <name>(args, n)` | Builds params, substitutes into `update.sql`, executes on `update.backend`, returns `true`/`false`. |

**Example emitted async body:**

```cpp
void SettingsLoader::get_settings_async(const cppux::value* a, size_t n,
                                        cppux::resume_fn resume) {
    param_map_t pm;
    pm["user_id"]  = gc::vstr(a[0]);
    pm["theme_id"] = gc::vstr(a[1]);

    std::unordered_map<std::string, std::vector<gc::row>> src;
    src["prefs"] = fetch_prefs(pm);
    src["theme"] = fetch_theme(pm);

    std::string rendered = render_settings(src, pm);
    resume(gc::detect(rendered), "");   // publish in memory
}
```

### 17.6 Helpers

| Function | Signature | What it does |
|---|---|---|
| `substitute_named` | `static std::string substitute_named(std::string s, const std::string& k, const std::string& v)` | Replaces every occurrence of token `k` with `v` in `s`. Used for SQL `:param` and template `{param}` substitution. |
| `build_params` | `param_map_t build_params(const cppux::value* a, size_t n)` | Maps ABI positional args onto named params from `methods[].params`; merges `literal`/`env` sources. |

### 17.7 Engine calls available to hand-written logic

Because the component embeds a `gc::container`, any emitted or hand-edited body may call the full engine API (Chapter 24): `attach_text`, `import_file`, `table(...).insert/select/...`, `join`, `publish`, `transform`, `pipeline`, `save`, `mem_stats`.

---

## 18. The ABI Bridge

`<name>_abi.cpp` exports the C symbols required by cppux ABI 1.

```cpp
// settings_loader_abi.cpp  (emitted)
#include <cppux/plugin_sdk.h>
#include "settings_loader.hpp"

CX_PLUGIN(SettingsLoader, "1.3.0",
          "Loads a user's settings from SQLite and returns them as an object.")

CPPUX_EXPORT_COMPONENT(SettingsLoader)     // abi/load/init/start/stop/available/caps
CPPUX_EXPORT_ASYNC(get_settings)           // cx_get_settings(args, n, cb, ctx)
```

| Macro | Emits |
|---|---|
| `CX_PLUGIN(NAME, VER, DESC)` | `cppux_plugin_abi()` returning `cx_plugin_info{abi, name, version, describe_json}`. |
| `CPPUX_EXPORT_COMPONENT(NAME)` | `cx_component_load/init/start/stop`, `cx_available`, `cx_caps`. |
| `CPPUX_EXPORT_SYNC(method)` | `cx_<method>(const cx_pod* a, size_t n)` — sync entry. |
| `CPPUX_EXPORT_ASYNC(method)` | `cx_<method>(const cx_pod* a, size_t n, cx_callback cb, void* ctx)` — async entry. |

The bridge performs **generated marshalling** between `cx_pod` and `gc::value`/`cppux::value` — never hand-written.

---

## 19. `describe.json`

The manifest both sides verify at load. For `settings_loader`:

```json
{
  "abi": 1,
  "name": "settings_loader",
  "version": "1.3.0",
  "kind": "service_component",
  "methods": {
    "get_settings": {
      "signature": "(integer,integer)->object cb(bool,object)",
      "async": true,
      "sources": ["prefs", "theme"],
      "transform": "settings",
      "params": [
        {"name": "user_id", "type": "integer"},
        {"name": "theme_id", "type": "integer"}
      ]
    }
  }
}
```

| Field | Purpose |
|---|---|
| `abi` | Must equal `CX_ABI_VERSION` (1). |
| `name` / `version` | Identity. |
| `methods.<m>.signature` | Checked against the import declaration (`E404` on drift). |
| `methods.<m>.async` | Selects sync vs callback export. |
| `methods.<m>.sources` / `transform` | Documents the data pipeline. |

---

# Part V — The Plugin ABI

## 20. cppux ABI 1

Every emitted plugin conforms to `cppux_plugin_sdk.h` (`CX_ABI_VERSION 1`) and the five mandates:

- **R1** Every library/component is a plugin; no privileged code path.
- **R2** Identical script-facing API on every platform.
- **R3** OS-independent facade over registered backends.
- **R4** Unsupported operations return a typed failure `{ok:false, err:"unsupported: …"}` — never a silent no-op.
- **R5** Capability is negotiable: `available()`/`caps()` probe honestly.

### 20.1 Exported symbol table

| Symbol | Purpose |
|---|---|
| `cppux_plugin_abi()` | Returns `cx_plugin_info{abi, name, version, describe_json}`. |
| `cx_component_load / init / start / stop` | Lifecycle (`load`/`init` return int status). |
| `cx_available(args, n)` / `cx_caps(args, n)` | R5 probe + feature record. |
| `cx_<method>(const cx_pod* a, size_t n)` | Sync entry point. |
| `cx_<method>(const cx_pod* a, size_t n, cx_callback cb, void* ctx)` | Async entry point. |

---

## 21. Value Marshalling

Values cross the boundary as `cx_pod` tagged unions.

| Tag | Meaning | Marshals to |
|---|---|---|
| `CX_NULL` | null | `std::monostate` |
| `CX_BOOL` | boolean | `bool` |
| `CX_NUM` | number | `int64_t` / `double` |
| `CX_STR` | string | `std::string` |
| `CX_ARR` | array | `std::vector` / repeated rows |
| `CX_OBJ` | object | row / map |
| `CX_HANDLE` | opaque box `{void* ptr; dtor}` | owned resource, released when the script value dies |

Helpers: `cx_null/bool/num/str/arr/obj/handle`, `cx_as_*`, `cx_fail(err)`, `cx_unsupported(method)`. Returned strings/composites are `cx_alloc`'d and freed by the bridge with `cx_free_pod`. **Ownership rules:** never free caller memory; handles need destructors.

---

## 22. Sync and Async Paths

```
Sync :  script call → generated bridge → host::call_sync → cx_<method>(args, n)
Async:  script call → generated bridge → cx_<method>(args, n, cb, ctx)
            → worker thread → cb(ctx, result, err) → trampoline → resumes caller
```

Async rules (enforced by the emitter):
- Complete on a worker thread, **never** block the UI loop.
- Call the callback **exactly once**.
- Copy arguments before threading.
- No allocation/locking/I/O in real-time callbacks.

---

## 23. Load-Time Validation and Error Codes

At load, the host checks in order:

1. Library opens (`E401`).
2. `cppux_plugin_abi` present.
3. `abi == 1` (`E403`).
4. `describe_json` matches declared signatures (`E404`).
5. Every `cx_<method>` symbol present (`E402`).
6. `cx_available`/`cx_caps` present.
7. Optional `cx_component_init`.

| Code | Meaning | Remedy |
|---|---|---|
| `E401` | Library not found on search path. | Place it or authorize download. |
| `E402` | A declared `cx_<method>` symbol is missing. | Export it (`CPPUX_EXPORT_SYNC/ASYNC`). |
| `E403` | ABI mismatch. | Rebuild against current SDK (`CX_ABI_VERSION 1`). |
| `E404` | Signature drift between import and `describe_json`. | Regenerate one side from the other. |
| Crash on free | Ownership violation. | Return `cx_alloc`'d composites; give handles destructors. |
| Hang on async | Blocked loop or callback never fired. | Complete on worker; call `cb` exactly once. |

---

# Part VI — The Engine

## 24. `gencontainer.hpp` Runtime API

The emitted component embeds a `gc::container`. This is the API it (and any hand-edited logic) can call.

### 24.1 Container

```cpp
gc::container c("name", gc::memory_policy{});
c.memory(policy);                     // set memory usage & behaviour (before backend)
c.backend(kind, uri);                 // mapdb|memory|sqlite|mysql|postgresql|oracle|csv|json|xml|yaml|ini
c.attach_text(path, sync_mode);       // WebTable text entity input + sync
c.import_file(path, table_name);      // Entity Editor import
auto t = c.table(name);               // fluent table handle
c.fmt(table, col, spec);              // set a column's format spec
c.join(lt, lc, rt, rc, cb);           // governed join
c.publish(table, format, path, visitor);  // html|csv|json|xml|yaml|text
c.transform(table, tpl, out_path);    // string-template transform
c.pipeline(in, tpl, out, table);      // read→transform→write
c.save();                             // flush + sync text entities + write state
c.load();                             // pick up external text edits
auto st = c.mem_stats();              // memory_stats
```

### 24.2 Table handle

```cpp
c.table("t").create(columns, sep);    // or .create(schema) / .schema_from_file(path)
c.table("t").insert(row);             // or .insert(vector<row>)
c.table("t").update(id, row);
c.table("t").remove(id);
c.table("t").get(id);                 // -> std::optional<row>
c.table("t").find(col, value);        // -> std::vector<row>
c.table("t").select(pred);            // -> std::vector<row>
c.table("t").scan(cb);                // streaming scan
c.table("t").count();
c.table("t").fmt(col, spec);
c.table("t").schema();
```

### 24.3 Value & row

```cpp
using gc::value = std::variant<std::monostate, bool, int64_t, double,
                               std::string, std::vector<uint8_t>>;
using gc::row = std::vector<std::pair<std::string, value>>;
gc::vstr(v); gc::vnum(v); gc::vint(v); gc::vbool(v);   // accessors
gc::rget(r, key); gc::rset(r, key, v); gc::rstr(r, key);
gc::detect(text);                                      // type detection
```

### 24.4 Column builder

```cpp
gc::column("price", gc::col_type::decimal)
    .as_key()                 // mark as key
    .set_width(100)
    .set_precision(2)
    .set_rounding(gc::round_mode::up)
    .fmt("cur:USD:2:group")
    .references("albums", "Title", /*fuzzy=*/true);
```

`gc::col_type`: `text`, `integer`, `unsigned_`, `decimal`, `boolean`, `date`, `time`, `picture`, `blob`.

---

## 25. Memory Governor

The `memory_policy` (Chapter 8) drives a governor that:

- Enforces `budget_bytes` across the read cache and join build sides.
- Evicts cache rows per `eviction` (`lru`/`fifo`) when over budget.
- On join overflow, follows `on_overflow`:
  - `evict` — free cache, retry.
  - `spill` — partition the join to disk and re-join per partition.
  - `stream` — block nested-loop with bounded memory.
  - `throw_error` — raise `gc::memory_error`.
- Sizes mapdb table capacity from `map_capacity_bytes`.
- Reports via `mem_stats()`: `resident`, `peak`, `evictions`, `spills`, `spill_reads`, `cache_hits`, `cache_misses`, `joins_spilled`, `joins_streamed`.

---

## 26. Formatting Layer

Per-field numeric/text presentation, applied automatically when publishing or templating. Spec grammar (full in Appendix C):

```
plain | int[:group] | dec:P[:nearest|up|down][:group] | sci:P
hex[:W][:pad0][:0x][:upper] | oct[:W] | bin[:W]
pct:P | cur:CODE[:P][:group] | bytes[:P][:iec|si] | measure:UNIT[:P]
dur | text:W[:left|right|center][:ellipsis] | date:<strftime> | img:<tpl %s>
```

```cpp
gc::field_format::parse("cur:USD:2:group").apply(gc::value{1234567.89});
// -> "$1,234,567.89"
gc::field_format::parse("hex:4:pad0:0x").apply(gc::value{(int64_t)255});
// -> "0x00ff"
gc::field_format::parse("bytes:1:iec").apply(gc::value{(int64_t)1048576});
// -> "1.0 MiB"
```

---

## 27. WebTable and Dual-Entity Sync

`attach_text` ingests a WebTable text entity. Schema syntax (from the WebTable system):

```text
# comment
Table Product
Columns
ProductID Integer Key
Name Text Width=100
Price Decimal Precision=2 Rounding=Nearest
***
P001,Widget,12.34
```

Keywords: `Table`, `Columns`, `***`, `#`, `Separator`, `Key`, `Width=`, `Precision=`, `Rounding=`, `Relationship Col -> Table.Col [Fuzzy]`.

Sync modes (`gc::sync_mode`): `off`, `text_to_db`, `db_to_text`, `two_way`. With `two_way`, external edits to the text file are picked up on `load()`, and database changes are written back on `save()`. Key columns auto-generate internal indexes; text→ID resolution supports exact and **fuzzy** (Levenshtein) matching.

---

## 28. Transfer and Bulk Operations

The engine (via Universal DB) supports moving data between backends — the basis for the *"database object that transfers tables from one to another"* capability.

```cpp
// Bulk create
gc_.create_tables(schemas);                          // vector<table_schema>

// Bulk insert / update
gc_.table("t").insert(rows);                         // batch insert
gc_.bulk_update("t", rows);                          // batch update by key

// Transfer one table between two containers/backends
gc::transfer(source_gc, target_gc, "products");      // streamed, batched

// Transfer many
gc::bulk_transfer(source_gc, target_gc, {"a","b","c"});
```

Internally these map to Universal DB `insert_batch`, streaming `RecordStream`, and `transfer_between_drivers`, so a MySQL→PostgreSQL or CSV→SQLite migration is a single call.

---

# Part VII — Examples

## 29. Five Worked Examples (Easy → Difficult)

### Example 1 — Easy: `greet` (no database, sync scalar)

```yaml
metadata: { name: greet, version: 1.0.0, kind: library_component, description: Greets. }
publish:
  abi:
    methods:
      - name: hello
        signature: "(string) -> string"
        async: false
        params: [{ name: who, type: string }]
build: { target: linux, compiler: gcc, configuration: Release, output_type: shared, dependencies: [cppux] }
```

### Example 2 — Easy: `csv_stats` (file source, pure transform)

```yaml
metadata: { name: csv_stats, version: 1.0.0, kind: source_component, description: Summarizes a CSV. }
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
        signature: "(string, string) -> object"
        async: true
        sources: [rows]
        params: [{ name: path, type: string }, { name: delimiter, type: string }]
build: { target: linux, compiler: gcc, configuration: Release, output_type: shared, dependencies: [gencontainer, cppux] }
```

### Example 3 — Intermediate: `settings_loader` (SQLite, SQL → in-memory publish)

```yaml
metadata: { name: settings_loader, version: 1.3.0, kind: service_component, description: Loads settings from SQLite. }
backends:
  - { name: app, driver: sqlite, uri: "./app.db" }
sources:
  - name: prefs
    type: sql
    backend: app
    sql: |
      SELECT pref_key, pref_value FROM user_preferences WHERE user_id = :user_id
    params: [{ name: user_id, source: abi, type: integer }]
  - name: theme
    type: sql
    backend: app
    sql: "SELECT theme_name, color FROM themes WHERE id = :theme_id"
    params: [{ name: theme_id, source: abi, type: integer }]
transforms:
  - name: settings
    inputs: [prefs, theme]
    output_format: json
    template: |
      { "user_id": {{user_id}}, "theme": "{{theme.theme_name}}",
        "color": "{{theme.color}}", "prefs": {{prefs}} }
publish:
  abi:
    methods:
      - name: get_settings
        signature: "(integer, integer) -> object   cb(bool, object)"
        async: true
        sources: [prefs, theme]
        transform: settings
        params: [{ name: user_id, type: integer }, { name: theme_id, type: integer }]
build: { target: linux, compiler: gcc, configuration: Release, output_type: shared, dependencies: [gencontainer, universal_db, cppux] }
```

### Example 4 — Intermediate: `order_report` (MySQL server + auth, multi-table join, file publish)

```yaml
metadata: { name: order_report, version: 1.2.0, kind: plugin_component, description: Renders an HTML order report. }
backends:
  - name: shop
    driver: mysql
    uri: "host=db.internal;db=shop;user=${SHOP_USER}"
    credentials_env: { SHOP_USER: shop_reader, SHOP_PASS: r3adOnly! }
sources:
  - name: orders
    type: sql
    backend: shop
    sql: |
      SELECT o.id, o.total, c.name AS customer, c.email
      FROM orders o JOIN customers c ON c.id = o.customer_id
      WHERE o.created_at >= :since ORDER BY o.total DESC
    params: [{ name: since, source: abi, type: string }]
transforms:
  - name: report_html
    inputs: [orders]
    output_format: html
    template: |
      <h1>Orders since {{since}}</h1><table>
      {{#orders}}<tr><td>{{id}}</td><td>{{customer}}</td><td>{{total}}</td></tr>{{/orders}}
      </table>
publish:
  abi:
    methods:
      - name: render_report
        signature: "(string, string) -> bool   cb(bool, string)"
        async: true
        sources: [orders]
        transform: report_html
        params: [{ name: since, type: string }, { name: output_dir, type: string }]
  file_output:
    path_template: "{output_dir}/orders.html"
    format: html
    transform: report_html
    required_params: [since, output_dir]
build: { target: linux, compiler: gcc, configuration: Release, output_type: shared, extra_flags: ["-O2"], dependencies: [gencontainer, universal_db, cppux] }
```

### Example 5 — Difficult: `fleet_analytics` (mapdb + webtable sync + entity import + governed join + cxb_vm)

```yaml
metadata: { name: fleet_analytics, version: 2.0.0, kind: plugin_component, description: Aggregates sensor readings and fleet metadata. }
memory:
  budget_bytes: 67108864
  cache_rows: 20000
  eviction: lru
  on_overflow: spill
  map_capacity_bytes: 16777216
  join_budget_bytes: 1048576
backends:
  - { name: store, driver: mapdb, uri: "./fleet.db" }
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
          - { name: meta_path, type: string }
          - { name: readings_path, type: string }
          - { name: threshold, type: number }
          - { name: out_format, type: string }
      - name: publish_report
        signature: "(string, string) -> bool"
        async: false
        sources: [readings]
        transform: analytics
        params: [{ name: out_path, type: string }, { name: out_format, type: string }]
  file_output:
    path_template: "{out_path}"
    format: json
    transform: analytics
    required_params: [out_path]
build: { target: linux, compiler: gcc, configuration: Release, output_type: cxb_vm, extra_flags: ["-DGC_HAS_MAPDB=1", "-O2"], dependencies: [gencontainer, universal_db, cppux] }
```

---

# Part VIII — Operations

## 30. Runtime Behavior and Parameter Resolution

When an ABI method is called:

1. **Argument mapping.** Positional `cx_pod` args are mapped to named params from `methods[].params`.
2. **Param completion.** Each `sql` param is satisfied in priority order: `abi` (caller) → `literal` → `env`. Missing required params → typed failure.
3. **Source fetch.** Each `methods[].sources` is fetched (`fetch_<source>`). SQL sources substitute `:name`; file sources build paths from `{param}`.
4. **Transform.** If `transform` is set, `render_<transform>` expands the template against the fetched sources and params, applying the formatting layer to `{{source.column}}`.
5. **Publish.** The result is returned in memory (ABI) and/or written via `file_output.path_template`.
6. **Cleanup.** Spill files removed; caches retained per policy.

**Parameter precedence:** `ABI caller value` > `literal` > `env`. A param satisfied by the caller always wins.

---

## 31. Error Handling

- **Build time:** YAML validation errors exit non-zero with file/line context (before any code is emitted).
- **Compile time:** compiler diagnostics pass through; exit code propagates.
- **Load time:** cppux `E401`–`E404` typed failures (Chapter 23).
- **Runtime:** engine exceptions (`gc::gc_error`, `gc::memory_error`) are caught by the bridge and returned as typed failures `{ok:false, err:"..."}` — never thrown across the ABI.

---

## 32. Security

1. **Never hard-code credentials.** Use `${VAR}` in `uri` plus `credentials_env`, set in the environment.
2. **Use encrypted connections** where supported:
   - MySQL: `ssl-ca=ca.pem ssl-cert=client-cert.pem`
   - PostgreSQL: `sslmode=require`
3. **Protect WebTable text files and index state** in production; only the component process should write them.
4. **Do not serve raw data files to the web.** Render through the component and serve sanitized output.
5. **Least privilege:** run the host with the minimum filesystem permissions needed.

---

## 33. Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| `Error: unknown backend driver` | Typo in `backends[].driver`. | Use a driver from Appendix A. |
| Emit fails: `source X references unknown backend Y` | `sql` source → missing backend. | Define `backends[].name = Y`. |
| Emit fails: `transform references unknown source` | `inputs` typo. | Match a `sources[].name`. |
| `E401` at load | Artifact not on plugin path. | Place `.so/.dll/.dylib` in `paths.plugins`. |
| `E404` at load | Signature drift. | Re-run the emitter to regenerate `describe.json`. |
| Join throws `memory_error` | `on_overflow: throw_error` and budget exceeded. | Raise `join_budget_bytes` or set `on_overflow: spill`. |
| Empty result | `:param` not satisfied. | Ensure the param is `abi`/`literal`/`env` and provided. |
| Windows build fails | Wrong generator. | Pass `--generator "Visual Studio 17 2022"` or use `msvc`. |

---

# Appendices

## A. Driver Support Matrix

| Driver | Kind | ACID | Index | Streaming | Notes |
|---|---|---|---|---|---|
| `mapdb` | native | limited | hash+trie | ✅ | separate `.schema`/`.table` files |
| `memory` | db | ✅ | ✅ | ✅ | in-process |
| `sqlite` | db | ✅ | ✅ | ✅ | file / `:memory:` |
| `mysql` | db | ✅ | ✅ | ✅ | pooling, full-text, spatial, JSON |
| `postgresql` | db | ✅ | ✅ | ✅ | GIN/GiST, JSONB, listen/notify |
| `oracle` | db | ✅ | ✅ | ✅ | PL/SQL, partitioning, flashback |
| `csv` | file | — | — | ✅ | delimiter configurable |
| `json` | file | — | — | ✅ | array of objects |
| `xml` | file | — | — | ✅ | `<record>` elements |
| `yaml` | file | — | — | ✅ | list of mappings |
| `ini` | file | — | — | ✅ | sections → rows |

## B. Connection String Formats

```text
sqlite      "test.db" | ":memory:"
mysql       "host=localhost user=root password=pass db=test port=3306"
postgresql  "host=localhost port=5432 dbname=test user=postgres password=pass"
oracle      "user=scott password=tiger db=orcl host=localhost port=1521"
mapdb       "<directory path>"
csv/json/…  "<file path>"
```

## C. Format Spec Grammar

```
plain | int[:group] | dec:P[:nearest|up|down][:group] | sci:P
hex[:W][:pad0][:0x][:upper] | oct[:W] | bin[:W]
pct:P | cur:CODE[:P][:group] | bytes[:P][:iec|si] | measure:UNIT[:P]
dur | text:W[:left|right|center][:ellipsis] | date:<strftime> | img:<tpl %s>
```

## D. Exit Codes

| Code | Meaning |
|---|---|
| `0` | Success. |
| `1` | Usage error (bad args). |
| `2` | Definition file missing/unreadable. |
| `3` | Definition validation error. |
| `4` | Emit failed (filesystem). |
| `5` | CMake configure failed. |
| `6` | Compilation failed. |

## E. Glossary

| Term | Meaning |
|---|---|
| **Component** | The emitted C++ plugin/library. |
| **Backend** | A database connection (`backends[]`). |
| **Source** | A named data origin (`sources[]`). |
| **Transform** | A named template that combines sources. |
| **ABI** | The cppux C plugin interface (`CX_ABI_VERSION 1`). |
| **`cx_pod`** | Tagged-union value crossing the ABI. |
| **Governor** | The memory manager enforcing `memory_policy`. |
| **WebTable** | Text-based relational entity format. |
| **Spill** | Writing join partitions to disk when over budget. |

---

*End of manual.* For the README companion, see `README.md`; for engine internals, see `gencontainer.hpp`.
