# gen_data_component — Production Manual

Version 1.1 · Applies to `src/gen_data_component.py` and the headers in `src/`

> **How to read this manual.** Sections 1–4 get you running. Sections 5–9 are the reference: every key you can put in a definition file, every data format, the SQL support and the template language. Sections 10–13 cover the generated component, building, security and errors. Section 15 is a cookbook of complete use cases. Every output quoted here was produced by running the matching file in [`examples/`](../examples).

## Contents

1. [Concepts](#1-concepts)
2. [Requirements and installation](#2-requirements-and-installation)
3. [Tutorial: your first component](#3-tutorial-your-first-component)
4. [Command-line reference](#4-command-line-reference)
5. [Definition file reference](#5-definition-file-reference)
6. [Data formats in detail](#6-data-formats-in-detail)
7. [Databases and SQL](#7-databases-and-sql)
8. [The template language](#8-the-template-language)
9. [Typing and value rules](#9-typing-and-value-rules)
10. [The generated component](#10-the-generated-component)
11. [Building and deploying](#11-building-and-deploying)
12. [Security and operational safety](#12-security-and-operational-safety)
13. [Errors and troubleshooting](#13-errors-and-troubleshooting)
14. [Limitations and roadmap](#14-limitations-and-roadmap)
15. [Use cases and cookbook](#15-use-cases-and-cookbook)
16. [Testing and contributing](#16-testing-and-contributing)
- [Appendix A — Header API reference](#appendix-a--header-api-reference)
- [Appendix B — WebTable file format](#appendix-b--webtable-file-format)
- [Appendix C — A definition using every option](#appendix-c--a-definition-using-every-option)

---

## 1. Concepts

### 1.1 What problem this solves

Many services are, at heart, "read some data, filter it, reshape it, hand it to someone". The data sits in a CSV export, a YAML settings file, an RSS feed or a SQLite database. Writing that as hand-coded C++ means writing a parser, a query layer, an escaping layer and an ABI shim — and getting all of them right, including the unglamorous failure paths.

`gen_data_component.py` turns a declarative description of that work into a **component**: a shared library that exports plain C functions (`cx_<method>`) to a [cppux](https://github.com/amatarazzoconsulting/gen_desktop) host. The description is a YAML file; the heavy lifting lives in tested, header-only engines that ship with the generator.

### 1.2 Vocabulary

| Term | Meaning |
|---|---|
| **Definition** | The YAML file you write. |
| **Component** | The C++ plugin generated from a definition. |
| **Backend** | A place data lives and can be queried: a SQLite database, a file treated as a table, an in-memory table, a mapdb store. |
| **Source** | A named supplier of rows for one call: an SQL query, a file, a value from the caller, a literal, or an environment variable. |
| **Row** | A map of column name → typed value (null, boolean, integer, double, string). Every source produces zero or more rows. |
| **Transform** | A named template that turns sources and parameters into one output string. |
| **Method** | A function the component exports. A method either **returns** data (sources → optional transform) or **updates** a backend. |
| **Param** | A typed argument of a method. |
| **Host** | The cppux runtime that loads the component and calls its exports. |

### 1.3 How a call flows

```
 host ── cx_report(args) ──▶ argument check ──▶ fetch each source ──▶ render transform ──▶ result
                               │                  │                     │
                               │                  ├─ sql  : quote params, run statement, drain rows
                               │                  ├─ file : read + parse (csv/json/xml/…)
                               │                  ├─ abi/literal/env : one row {value: …}
                               │                  └─ (optional) write file_output atomically
                               ▼
                        any error ──▶ {ok:false, err:"…"}   (nothing is thrown across the ABI)
```

### 1.4 What happens at generation time and what happens at run time

The generator is deliberately strict. At **generation time** it:

- validates every identifier, enum and cross-reference (a method naming a source that does not exist is an error, not a runtime surprise);
- parses every template and rejects tags nothing can supply;
- tokenises every SQL statement, finds the `:parameter` placeholders, and rejects multiple statements, placeholders inside string literals and — for file backends — SQL the small built-in engine cannot run;
- checks that every path placeholder has a parameter behind it.

At **run time** the component only does the things that genuinely depend on data: open files, run queries, quote values, render, write.

### 1.5 The building blocks

| Header | Role |
|---|---|
| `entity.editor.hpp` | Parses and writes CSV, TSV, JSON, JSON Lines, XML, YAML, INI, RSS and Atom into rows. |
| `universal_db.hpp` | One interface over SQLite, memory tables and the file formats above (as tables), including a small SQL engine for the non-SQL drivers. |
| `udb_enterprise.hpp` | The enterprise drivers it includes: PostgreSQL (libpq), MySQL/MariaDB and ODBC (SQL Server, Oracle, DB2 …), with bound parameters and stored procedures. |
| `value_format.hpp` | The formatting layer: numbers, currency, scientific notation, SI measurements, computer sizes, dates, durations. |
| `web_table_system.hpp` | The WebTable text-table format: typed columns, quoted fields, relationships. |
| `mapdb_store.hpp` | An embedded store with typed columns and flush-to-disk. |
| `gencontainer.hpp` | Value types (`gc::value`, `gc::row`) the generated code uses. |

The generator copies the headers a component needs into its output folder, so a generated folder is self-contained apart from cppux and (for SQLite) the system SQLite library.

---

## 2. Requirements and installation

### 2.1 Requirements

| Task | Requirement |
|---|---|
| Run the generator | Python 3.9 or newer and PyYAML (`pip install pyyaml`). |
| Compile a component | CMake 3.18+, a C++20 compiler (GCC 11+, Clang 14+ or MSVC 2022), the cppux library. |
| Use the `sqlite` driver | SQLite 3 development headers and library (`libsqlite3-dev` on Debian/Ubuntu, `sqlite` via Homebrew, vcpkg `sqlite3` on Windows). |
| Use `postgresql` | libpq development files (`libpq-dev`; Windows: the PostgreSQL client libraries). |
| Use `mysql` / `mariadb` | A client library: `libmariadb-dev` or `libmysqlclient-dev`. |
| Use `odbc`, `sqlserver`, `oracle`, `db2` | An ODBC driver manager (`unixodbc-dev`; built in on Windows) **and the vendor's ODBC driver** installed on the machine that runs the component (for example Microsoft's "ODBC Driver 18 for SQL Server" or Oracle's Instant Client ODBC package). |

A component links **only** the client libraries its backends use; every other driver is compiled out ([§11.1](#111-the-generated-build)).
| Run the test suites | g++ (C++17) with sanitizer support, `libsqlite3-dev`, PyYAML. |

The generator was developed and tested with Python 3.12 and GCC 13; the CI workflow in `.github/workflows/ci.yml` exercises Python 3.9–3.12.

### 2.2 Installing the generator

There is nothing to install: clone the repository and run the script. Keep the files in `src/` together — the generator looks for the headers next to itself.

```bash
git clone https://github.com/amatarazzoconsulting/gen_data_component.git
cd gen_data_component
pip install pyyaml
python3 src/gen_data_component.py --help
```

### 2.3 The cppux library

Components compile against cppux, which lives in the [`gen_desktop`](https://github.com/amatarazzoconsulting/gen_desktop) repository. Two things to know today:

1. **`cppux/value.hpp` and `cppux/plugin_sdk.h` are not yet published there.** The build guide (`docs/plugin_build.md`) describes them as shipping with the runtime distribution. Components cannot link until you have that distribution. The tests use a stand-in in `tests/sdk_standin/` so the generator itself can be verified.
2. **`component.hpp` needs a small fix.** As written it reads `Derived::kind_name`, `Derived::name`, `Derived::version` and `Derived::methods` as static members of the CRTP base, which fails to compile because `Derived` is incomplete at that point. Apply `patches/gen_desktop_component_hpp.patch` (the same change belongs in the `COMPONENT_HPP` string in `cppux_build/abi.py`).

Value accessor names used by generated code — `cppux::as_string`, `as_number_int`, `as_number`, `as_bool` — are taken from the generator's original design; confirm them against the real SDK. They are confined to four lines in the emitter (`TYPES` at the top of `gen_data_component.py`).

---

## 3. Tutorial: your first component

### 3.1 A component that greets

Save as `hello.yaml` (this is `examples/01_hello.yaml`):

```yaml
metadata:
  name: hello
  version: 1.0.0
  kind: library_component
  description: Greets a caller using a literal from the definition.

sources:
  - { name: site, type: literal, value: "Acme" }

transforms:
  - name: greeting
    template: "Hello, {{who}}, from {{site}}!"

publish:
  abi:
    methods:
      - name: greet
        signature: "(string) -> string"
        params: [ { name: who, type: string } ]
        sources: [ site ]
        transform: greeting
```

Generate it:

```console
$ python3 src/gen_data_component.py hello.yaml -o gen/hello -v
[gen_data_component] hello v1.0.0 -> gen/hello
    gencontainer.hpp       USED
    mapdb_store.hpp        --
    universal_db.hpp       --
    entity_editor.hpp      --
    webtable_system.hpp    --
    value_format.hpp       USED
    udb_enterprise.hpp     --
  [emit] gen/hello/hello.hpp
  [emit] gen/hello/hello.cpp
  [emit] gen/hello/hello_abi.cpp
  [emit] gen/hello/describe.json
  [emit] gen/hello/CMakeLists.txt
  [emit] gen/hello/build.sh
  [copy] gen/hello/gencontainer.hpp
  [copy] gen/hello/value_format.hpp

Generation complete.
```

Calling `greet("Ann")` returns `Hello, Ann, from Acme!`. Calling it with no arguments returns the failure record `{ok:false, err:"missing arguments"}`.

What each part did: the **literal source** `site` supplies one row `{value: "Acme"}`; the **template** refers to the parameter `who` and to the source `site` by name; the **method** declares that it needs the source and applies the transform. Because the method lists `sources: [ site ]`, the source is fetched for each call.

### 3.2 A component that queries a file

`examples/02_sales_report.yaml` treats a CSV file as a table and filters it with a bound parameter:

```yaml
backends:
  - { name: sales_db, driver: csv, uri: "data/sales.csv" }

sources:
  - name: sales
    type: sql
    backend: sales_db
    sql: "SELECT region, product, units FROM sales WHERE units >= :min_units"
```

`data/sales.csv`:

```csv
region,product,units,price
East,Widget,12,9.99
East,Gadget,3,24.50
West,Widget,40,9.99
West,Gizmo,7,"1,200.00"
North,Widget,0,9.99
```

`report(10)` returns (one line, wrapped here for reading):

```json
{"min_units": 10, "count": 2,
 "rows": [{"product":"Widget","region":"East","units":12},
          {"product":"Widget","region":"West","units":40}]}
```

Note three things: `:min_units` is bound from the method parameter of the same name; `{{sales}}` renders **all rows** as a JSON array because the transform's `output_format` is `json`; and columns appear alphabetically (see [§9.4](#94-column-order)).

### 3.3 Build it

```bash
python3 src/gen_data_component.py examples/02_sales_report.yaml -o gen/sales_report \
    --build --cppux-source /path/to/gen_desktop/cppux-package/cppux
```

`--build` runs the generated `build.sh` (CMake configure + build). The result is `gen/sales_report/build/libsales_report.so` (`.dylib` on macOS, `.dll` on Windows).

> **Relative paths.** `data/sales.csv` is resolved against the **working directory of the host process**, not the component's location. In production use an absolute path, a `${VAR}` in the backend `uri`, or a caller-supplied path parameter (see [§12.3](#123-paths-and-the-filesystem)).

---

## 4. Command-line reference

```text
gen_data_component.py [-h] [-o OUT] [--emit-only | --build]
                      [--target {linux,macos,windows}]
                      [--compiler {clang,gcc,msvc}]
                      [--configuration {Debug,MinSizeRel,RelWithDebInfo,Release}]
                      [--output-type {cxb_vm,shared,static}]
                      [--cppux-source CPPUX_SOURCE]
                      [--clean] [--dry-run] [-v]
                      spec
```

| Argument | Meaning |
|---|---|
| `spec` | Path to the YAML definition (UTF-8; a BOM is accepted). |
| `-o`, `--out DIR` | Output folder. Default `gen/<metadata.name>`. Created if missing; existing generated files are overwritten. |
| `--emit-only` | Write sources and stop. This is the default; the flag exists to be explicit. Mutually exclusive with `--build`. |
| `--build` | After emitting, run the build script in the output folder. The process exit status is the build's exit status. |
| `--target` | Override `build.target`. The build host must match the target (no cross-compilation is configured). |
| `--compiler` | Override `build.compiler`. `msvc` requires target `windows`. |
| `--configuration` | Override `build.configuration` (CMake build type). |
| `--output-type` | Override `build.output_type`. |
| `--cppux-source DIR` | With `--build`, passes `-DCPPUX_SOURCE_DIR=DIR` to CMake so cppux is built as a subproject instead of being found with `find_package`. |
| `--clean` | Delete `<out>/build` before generating. |
| `--dry-run` | Validate the definition and list the files that would be written; nothing is written. Warnings are still printed. |
| `-v`, `--verbose` | Print which bundled headers the component uses. |

Command-line overrides are applied **before** validation, so an override that makes the combination invalid (for example `--compiler msvc` on a Linux target) is reported as an error.

**Exit status.** `0` on success. `1` with a line `Error: …` on standard error for any invalid definition or failed prerequisite (missing PyYAML, missing bundled header, unreadable file, build failure to start). With `--build` the build tool's own status is returned. **Warnings** (`Warning: …`) go to standard error and do not change the status.

**Validation happens before anything is written**, so a rejected definition never leaves a half-generated folder behind.

---

## 5. Definition file reference

### 5.1 Skeleton

```yaml
metadata:   { … }          # required
build:      { … }          # optional – toolchain settings
backends:   [ … ]          # optional – places data lives
sources:    [ … ]          # optional – suppliers of rows
transforms: [ … ]          # optional – templates
publish:                   # optional – what the component exports
  abi:
    methods: [ … ]
  file_output: { … }
memory:     { … }          # optional – accepted, currently has no effect
```

Rules that apply throughout:

- Every `name` (component, backend, source, transform, method, param) must be an **identifier**: letters, digits and underscore, not starting with a digit, not a C++ keyword, containing no double underscore and not starting with underscore + capital letter. Names are case-sensitive and must be unique within their list.
- Lists must be YAML lists and mappings must be mappings; a wrong shape is reported by key name (for example `backends must be a list`).
- Unknown keys are ignored (so you can annotate definitions), but **mistyped enum values are errors**.

### 5.2 `metadata`

| Key | Required | Meaning |
|---|:-:|---|
| `name` | ✅ | Component name; an identifier. Becomes the library name (`libname.so`), the file names, and — PascalCased by splitting on `_` — the C++ class (`sales_report` → `SalesReport`; a leading digit gets a `C` prefix). Must not be `gencontainer`, `mapdb_store`, `universal_db`, `entity_editor` or `webtable_system`. |
| `version` | ✅ | Free text, stored as a string (so `1.0` and `"1.0"` are the same). Appears in the header, `describe.json` and, via its leading numeric part (`1.2.3` from `1.2.3-beta`), in CMake's `project(VERSION …)`. |
| `kind` | ✅ | One of `plugin_component`, `service_component`, `widget_component`, `source_component`, `library_component`. Selects the cppux base class; the host may treat kinds differently. The `kind_name` reported is the word without `_component`. |
| `description` | | Free text; written to `describe.json` only. |

### 5.3 `build`

| Key | Default | Allowed values / meaning |
|---|---|---|
| `target` | `linux` | `linux`, `windows`, `macos`. |
| `compiler` | `gcc` | `gcc`, `clang`, `msvc`. `msvc` requires `target: windows`. |
| `configuration` | `Release` | `Debug`, `Release`, `RelWithDebInfo`, `MinSizeRel`. Passed as `CMAKE_BUILD_TYPE` (or `--config` for MSVC). |
| `output_type` | `shared` | `shared` → `SHARED` library; `static` → `STATIC`; `cxb_vm` → CMake `MODULE`. |
| `extra_flags` | `[]` | List of strings added with `target_compile_options(… PRIVATE …)`. |
| `cmake_args` | `[]` | List of extra arguments for the CMake configure step (shell-quoted in `build.sh`, `list2cmdline`-quoted in `build.bat`). |
| `dependencies` | `[]` | List of CMake package names; each becomes `find_package(<name> REQUIRED)` and links `<name>::<name>`. The names `cppux`, `gencontainer`, `mapdb_store`, `universal_db`, `entity_editor` and `webtable_system` are skipped (they are already provided). |

The generated project sets C++20, position-independent code, and `/utf-8` for MSVC.

### 5.4 `backends`

A backend is a place data lives. Backends are opened once, in `on_init`, and stay open for the life of the component.

```yaml
backends:
  - { name: db,    driver: sqlite, uri: "${ORDERS_DB}" }
  - { name: users, driver: csv,    uri: "/var/lib/app/users.csv" }
  - { name: kv,    driver: mapdb,  uri: "/var/lib/app/kv" }
```

| Key | Required | Meaning |
|---|:-:|---|
| `name` | ✅ | Referenced by `sources[].backend` and `update.backend`. |
| `driver` | ✅ | File and local: `sqlite`, `memory`, `csv`, `tsv`, `json`, `jsonl`, `xml`, `yaml`, `ini`, `rss`, `atom`, `mapdb`. Enterprise: `postgresql` (`postgres`, `pgsql`), `mysql` (`mariadb`), and the ODBC family `odbc`, `sqlserver` (`mssql`), `oracle`, `db2`. File aliases: `yml`→`yaml`, `ndjson`→`jsonl`, `rdf`→`rss`. |
| `uri` | for all but `memory` and `sqlite` | A file path (file drivers); a database path or `:memory:` (SQLite; empty means in-memory); a directory (mapdb); or a **connection string** for the enterprise drivers ([§7.4](#74-enterprise-databases)). May contain `${VAR}` references. |
| `credentials_env` | | Accepted for compatibility and **ignored**; a warning is printed. Credentials are never written into generated source. Put secrets in `${VAR}` references inside `uri` instead. |

**`${VAR}` expansion** happens at run time in `on_init`, not when the component is generated, so secrets never appear in the generated files. If a referenced variable is not set, initialisation fails; the component then stays "not ready" and every call returns `{ok:false, err:"environment variable not set: VAR"}`.

**Driver behaviour at a glance**

| Driver | Reads | Writes | SQL |
|---|---|---|---|
| `sqlite` | ✅ | ✅ | Full SQLite SQL, one statement per call |
| `memory` | ✅ | ✅ | Small subset ([§7.2](#72-the-sql-subset-for-memory-and-file-drivers)); data is lost when the component unloads |
| `csv` `tsv` `json` `jsonl` `xml` `yaml` `ini` `rss` `atom` | ✅ | ✅ | Small subset; the whole file is the table, the table name in SQL is ignored |
| `mapdb` | — | — | None; the store is opened for hand-written use (see [§7.5](#75-mapdb)) |
| `postgresql` `mysql` `odbc` `sqlserver` `oracle` `db2` | ✅ | ✅ | The server's own SQL, one statement per call, parameters **bound by the driver**; plus stored procedures ([§7.4](#74-enterprise-databases)) |

### 5.5 `sources`

A source produces rows for one call. A method lists the sources it needs; a template may also pull in sources it mentions (see [§5.7](#57-publishabimethods)).

Common keys: `name` (required), `type` (required: `sql`, `file`, `abi`, `literal`, `env`).

#### `type: sql`

| Key | Required | Meaning |
|---|:-:|---|
| `backend` | ✅ | A backend name (not `mapdb`). |
| `sql` | ✅ | One statement. `:name` placeholders are replaced by safely quoted values. |
| `params` | | Optional list of explicit bindings (below). |

Every `:name` is bound, by default, to the **method parameter with that name**. To bind a placeholder to something else, add a binding:

```yaml
sql: "SELECT * FROM orders WHERE region = :region AND year = :year"
params:
  - { name: region, source: literal, value: "EU" }          # fixed in the definition
  - { name: year,   source: env,     var: REPORT_YEAR }     # from the environment at call time
```

`source` is `abi` (the method parameter named `name`; the default), `literal` (needs `value`) or `env` (needs `var`). A placeholder with no parameter and no binding is a generation error.

The rules for what SQL is accepted, and how values are quoted, are in [§7](#7-databases-and-sql).

#### `type: procedure`

Calls a stored procedure or function on an enterprise backend and exposes its **result set** as rows. Full details, per-database behaviour and examples are in [§7.4.3](#743-stored-procedures-and-functions).

| Key | Required | Meaning |
|---|:-:|---|
| `backend` | ✅ | A `postgresql`, `mysql`/`mariadb` or ODBC-family backend. |
| `procedure` | ✅ | The routine's name, `name` or `schema.name` (letters, digits, `_`, `$`; no quotes — the name is validated because it becomes part of the call text). |
| `kind` | | PostgreSQL: `function` (default; `SELECT * FROM fn(...)`) or `procedure` (`CALL`). MySQL: `procedure` (default) or `function` (`SELECT fn(...) AS return_value`). Not used for ODBC, which always uses the `{call …}` escape. |
| `args` | | The arguments, **in the routine's order** (below). |
| `result_set` | | Which result set becomes the rows: a 1-based number, or `0` for none. Default `1` (`0` for PostgreSQL `kind: procedure`, which returns no result sets). Asking for a set the routine did not return fails the call. |
| `outputs_source` | | Name of an extra, one-row source holding the routine's **OUT/INOUT values** (and `return_value`). Using it in a method or template runs the procedure once and fills both sources. |
| `return_value` | | `true` to capture the procedure's integer return code as column `return_value` (ODBC, e.g. SQL Server). |

Each entry of `args`:

| Key | Meaning |
|---|---|
| `name` | The database parameter name. OUT/INOUT values come back as a column of this name. Must be an identifier. |
| `dir` | `in` (default), `out` or `inout`. |
| `param` | For `in`/`inout`: the **method parameter** that supplies the value (default: same as `name`). |
| `source`, `value`, `var` | Alternatively `source: literal` + `value`, or `source: env` + `var` (default `abi`, meaning the method parameter). |
| `type` | `string` (default), `integer`, `number`, `boolean`: how an OUT/INOUT value is read back. Declare it — it is also how a `DECIMAL` OUT value becomes a number. |
| `size` | String OUT/INOUT buffer size for ODBC (default 4096). |

#### `type: file`

| Key | Required | Meaning |
|---|:-:|---|
| `format` | ✅ | `csv`, `tsv`, `json`, `jsonl`, `xml`, `yaml`, `ini`, `rss`, `atom`, `feed`, `webtable` (aliases `yml`, `ndjson`, `rdf`). |
| `path_template` | ✅ | Path, with `{param}` placeholders filled from method parameters. See [§12.3](#123-paths-and-the-filesystem) for what a placeholder may contain. |
| `record` | | `json`, `jsonl`, `yaml`: dotted path to the array of records (`data.items`; a numeric segment indexes an array). `xml`: the element name that repeats. Not allowed for other formats. |
| `required_params` | | List of method parameter names that must exist on any method using this source (checked at generation time). |
| `sync` | | WebTable only: `off`, `text_to_db`, `db_to_text`, `two_way`. Anything but `off` prints a warning and has **no effect** (the file is read fresh on every call and never written). |

The file is read and parsed on **every call**; nothing is cached. A missing or unreadable file returns `cannot open <path>`; malformed content returns the parser's message with a line number.

#### `type: abi`

A single value supplied by the caller.

| Key | Meaning |
|---|---|
| `abi_method` | Name of the method parameter that supplies the value. Defaults to the source's own name. Every method that uses the source must declare a parameter of that name. |

The source yields one row `{value: <param>}`. In a template, `{{name}}` then renders the value. (If the method also has a parameter literally named like the source, the parameter wins; both are the same value.)

#### `type: literal`

| Key | Meaning |
|---|---|
| `value` | Required. A YAML scalar: string, integer, float or boolean (`null` becomes an empty string). |

Yields one row `{value: <value>}` with the YAML type preserved.

#### `type: env`

| Key | Meaning |
|---|---|
| `var` | Required. Environment variable name, read **at call time**. If it is not set, the call fails with `environment variable not set: VAR`. |

Yields one row `{value: "<text>"}` (a string).

### 5.6 `transforms`

```yaml
transforms:
  - name: summary
    inputs: [ totals ]            # optional – documentation; names are validated
    output_format: text           # json | csv | yaml | xml | html | text   (default text)
    template: "{{customer}}: {{totals.orders}} orders"
```

| Key | Meaning |
|---|---|
| `template` | The template text. Language reference: [§8](#8-the-template-language). |
| `output_format` | Controls **escaping** of inserted values and how `{{source}}` serialises rows. It does not change the surrounding template text. Default `text`. |
| `inputs` | Optional list of source names. They are checked to exist but do not affect what is fetched. |
| `formats` | Optional map of **default format specs** (below). |

`formats:` gives a column (or parameter) a default [format spec](#86-the-formatting-layer-valuespec) so the template stays clean:

```yaml
transforms:
  - name: ledger_csv
    output_format: csv
    formats:
      date:   "date:%d/%m/%Y"          # applies to {{date}}, {{ledger.date}} and the `date` column of {{ledger}}
      amount: "cur:USD:acct:group"
      qty:    "int"
      "ledger.qty": "int:nogroup"      # source.column keys win over bare names
    template: "{{ledger}}"
```

Defaults apply to tags without their own `|spec`, to the matching column inside loops, and to the columns of `{{source}}` serialisations in the **text, csv, xml and html** output formats. They are not applied when serialising to `json` or `yaml` (those keep raw typed values). Every spec is validated at generation time.

A template can only use names it can resolve for the method that applies it; the check is done per method, at generation time.

### 5.7 `publish.abi.methods`

Each method becomes an exported C function `cx_<name>` ([§10.3](#104-the-exported-c-abi)).

```yaml
methods:
  - name: customer_summary
    signature: "(string) -> string"
    async: false
    params: [ { name: customer, type: string } ]
    sources: [ totals ]
    transform: summary
```

| Key | Meaning |
|---|---|
| `name` | Required; an identifier. Must not be one of `available`, `caps`, `component_load`, `component_init`, `component_start`, `component_stop` (cppux defines those exports). |
| `signature` | Optional text such as `"(integer, string) -> bool"`. It is reported to the host (and must match what the host expects). Its **return type**, the word after `->`, decides how the result is converted — see below. |
| `async` | `true` exports the method through the callback entry point. Cannot be combined with `update`. |
| `params` | List of `{name, type}`. `type` is `string` (default), `integer`, `number` or `boolean`; anything else is an error. |
| `sources` | Sources fetched for this method. |
| `transform` | Transform applied to the fetched sources. |
| `update` | An update instead of a read: `{backend, sql, params?}`. Cannot be combined with `sources` or `transform`. |
| `call` | Calls a stored procedure for its effect and OUT values: `{backend, procedure, kind?, args, return_value?}` (same keys as a procedure source, [§7.4.3](#743-stored-procedures-and-functions)). Cannot be combined with `async`, `sources`, `transform` or `update`. |

**What a method returns**

| The method has… | Result on success |
|---|---|
| `update` | Executes the statement; returns `true`. |
| `call` | Calls the procedure. With OUT/INOUT arguments or a return value it returns them as a JSON object string (`{"new_balance":1000}`); otherwise, or when the signature's return type is `bool`, it returns `true`. |
| `transform` | The rendered text. If the signature's return type is `bool` the method returns `true` instead (useful when a `file_output` write is the point); if it is `number` the text is converted to a number (a non-numeric text becomes a failure). |
| `sources` only | A JSON object `{"<source>": [rows], …}`. |
| neither | A failure: `<name>: no sources, transform or update configured`. |

**Which sources are fetched.** A method fetches the sources it lists **plus** any source its template mentions that is not a method parameter. (This means a template may reference a source without the method listing it; but listing sources keeps the definition readable.) Every fetched source must be satisfiable from the method's parameters: a path placeholder needs a parameter, an `abi` source needs the parameter it names, and so on — otherwise generation fails with a message that names the method and the missing piece.

**Arguments.** The host passes values positionally in `params` order. Fewer than required → `missing arguments`; extra arguments are ignored. Argument *types* are converted by cppux's accessors; the component does not otherwise validate them.

#### `update`

```yaml
update:
  backend: store
  sql: "UPDATE users SET name = :name WHERE id = :id"
  params: [ … ]      # optional bindings, same form as for sql sources
```

Allowed on `sqlite`, `memory` and the file drivers; not on `mapdb`. For `memory` and file drivers the statement must fit the [SQL subset](#72-the-sql-subset-for-memory-and-file-drivers), checked at generation time. File backends are rewritten atomically after a successful change.

### 5.8 `publish.file_output`

Writes the rendered output of a transform to a file, in addition to returning it.

```yaml
publish:
  file_output:
    path_template: "{out_dir}/report.html"
    transform: page
    required_params: [ out_dir ]     # optional; the path's own placeholders are always required
```

A method writes the file when **its transform is the one named here and it has every parameter the path needs**. At least one method must qualify, or generation fails (a `file_output` nothing can trigger would be silently dead). The write is atomic (temporary file, then rename). **Directories are not created**: if `out_dir` does not exist the call fails with `cannot write <path>`.

### 5.9 `memory`

Accepted and validated (`eviction`: `none|lru|fifo`; `on_overflow`: `evict|spill|stream|throw_error`), but **no effect** until the container layer is implemented. A warning is printed so this is never a surprise.

### 5.10 What generation rejects

The generator prefers a clear error to broken output. Examples (all produced by the real tool):

```text
Error: method name 'get-data' must be an identifier (letters, digits, underscore)
Error: method 'm' references unknown source 'zz'
Error: method 'm' transform 'x': nothing supplies {{zz}}
Error: method 'm' source 's': path needs {p} but no param supplies it
Error: method 'm' source 's': a :param cannot sit inside a longer SQL string; concatenate it instead, e.g. '%' || :q || '%'
Error: source 's': 'OR' is not supported by the csv driver (supported: SELECT cols FROM t [WHERE a = v AND b > v], INSERT INTO t (cols) VALUES (...), UPDATE t SET c = v [WHERE ...], DELETE FROM t [WHERE ...])
Error: compiler 'msvc' requires target 'windows'
Warning: backend 'c': the bundled mysql driver is a placeholder; calls that use it will return an error
Warning: source 's': sync 'two_way' is not implemented; the file is read fresh on every call and never written
```

A complete catalogue is in [§13.1](#131-generation-time-errors).

---

## 6. Data formats in detail

Every format is read into **rows**. This section states exactly how each one maps to rows, so you can predict column names and types. All readers share these rules:

- **Malformed input is an error**, reported as `<format>: line N: <what>`. The call returns a failure; no partial result is produced.
- A leading UTF-8 byte-order mark is ignored.
- Input is UTF-8; bytes are passed through unchanged (including `\u` escapes decoded to UTF-8).
- **Nested structures are flattened** with `_`: `{"owner":{"name":"Ann"}}` → column `owner_name`. If two paths flatten to the same name the later one wins (JSON/YAML) or gets a numeric suffix (`name`, `name_2`, … in XML).
- **Arrays become compact JSON text** in a single column: `["a","b"]` → the string `["a","b"]`. If you need the elements as rows, point `record:` at the array.
- Column names come from the data. Template tags can only name identifiers (`[A-Za-z_][A-Za-z0-9_]*`), so a column like `first name` can be read but not referenced; XML-derived names are made identifier-safe automatically (`dc:creator` → `dc_creator`, `1st` → `_1st`).
- Columns are returned in **alphabetical order**.

### 6.1 CSV (`csv`) and TSV (`tsv`)

RFC 4180 parsing: fields may be quoted; inside quotes the delimiter, line breaks and doubled quotes (`""`) are literal. Line endings may be LF, CRLF or CR; blank lines are skipped. The first record is the header.

| Situation | Result |
|---|---|
| Duplicate header names | `a`, `a_2`, … |
| Empty header cell | `col<position>` (1-based) |
| Row with more fields than the header | extra fields named `col<position>` |
| Row with fewer fields | the missing columns are absent from that row |
| Unquoted field | surrounding spaces trimmed |
| Quoted field | kept exactly (spaces included) and **always text**, even if it looks like a number |
| TSV | tab is the delimiter and is never trimmed away, so an empty first column is preserved |
| Unterminated quote | `csv: line N: unterminated quoted field` |

Generated components read CSV/TSV with the library's `lossless` mode ([§9.2](#92-lossless-typing)): an empty unquoted field is an **empty string**, and numbers or booleans are typed only when that loses nothing. (Called directly with the default options, the library types empty fields as `null`.)

```text
id,name,zip,note
1,Ann,00123,"said ""hi""
again"
2,Bob,,
```
→ row 1: `id=1` (integer) `name="Ann"` `zip="00123"` (text — the leading zeros survive) `note="said "hi"⏎again"`.

### 6.2 JSON (`json`)

Full RFC 8259: all escapes including `\uXXXX` with surrogate pairs, exponents, nesting up to 256 levels deep. Trailing commas, single quotes, comments and bare `NaN` are errors.

**Which rows?**

| Document | Rows |
|---|---|
| Array `[ {…}, {…} ]` | one row per element |
| Array of scalars `[1,"a"]` | one row per element, column `value` |
| Object with **exactly one** member that is an array containing objects | that array's elements (so API envelopes like `{"total":2,"items":[…]}` just work) |
| Any other object | one row |
| `record: a.b.c` | the value at that dotted path (a numeric segment indexes an array); if the path is missing: `json: path 'a.b.c' not found at 'c'` |

```json
{"count":2,"items":[{"id":1,"owner":{"name":"Ann"},"tags":["a","b"]},{"id":2,"owner":{"name":"Bob"},"tags":[]}]}
```
→ row 1: `id=1` `owner_name="Ann"` `tags="[\"a\",\"b\"]"`; row 2: `id=2` `owner_name="Bob"` `tags="[]"`.

Numbers: an integer that fits 64 bits is an integer; otherwise a double; a value outside the double range is an error. `null` is null; `true`/`false` are booleans.

### 6.3 JSON Lines (`jsonl`, alias `ndjson`)

One JSON value per line; blank lines are skipped. Rows are built from each line exactly as for JSON. A syntax error names the line: `jsonl: line 2: …`. `record:` applies to each line.

### 6.4 XML (`xml`)

A real tokenizer: declaration, comments, processing instructions, `<!DOCTYPE>` (skipped), CDATA, quoted attributes, self-closing tags, numeric and the five named entities. **Custom entities are not expanded** (so entity-expansion attacks do nothing). Mismatched tags, an unterminated construct, an unquoted attribute, content after the root and nesting deeper than 200 levels are errors with line numbers.

**Which rows?**

1. If you give `record: name`, every element with that local name, found anywhere (matches are not searched inside).
2. Otherwise every `<record>` element, anywhere.
3. Otherwise each **direct child of the root**.
4. A root with no children is itself one row.
5. Feed documents (`<rss>`, `<feed>`, `<rdf:RDF>`) are recognised and read as feeds ([§6.9](#69-feeds-rss-atom-feed)) unless you gave `record:`.

**Which columns?** For one record element:

- each attribute → a column named after the attribute;
- each child element with only text → a column named after the element;
- each child that itself has children or attributes → recursed, names joined with `_` (`<addr><city>Paris</city></addr>` → `addr_city`);
- text *and* attributes on a childless element → the text in the element's column, attributes as `<element>_<attr>` (`<enclosure url="…"/>` → `enclosure_url`);
- repeated sibling names → `tag`, `tag_2`, `tag_3`;
- a childless record such as `<v>1</v>` → column `value`.

```xml
<root><record id="7"><name>Ann</name><addr><city>Paris</city></addr></record></root>
```
→ `addr_city="Paris"` `id=7` `name="Ann"`.

Namespace prefixes are kept but made identifier-safe: `n:a` → `n_a`. Text values are typed with the canonical rule (`0075` stays text; `120` is an integer).

### 6.5 YAML (`yaml`, alias `yml`)

Supported: block mappings and sequences (including sequences at the same indent as their key), block nesting up to 200 levels and flow nesting up to 100; plain, `'single'` and `"double"` quoted scalars (double quotes support `\n \t \\ \" \xHH \uHHHH \UHHHHHHHH` and friends); flow collections `[a, b]` and `{a: 1}` on one line; literal `|` and folded `>` block scalars with `-`, `+` and indentation indicators; comments; multiple documents separated by `---` / `...`.

Plain scalar typing follows YAML 1.2 core — `null`, `~`, empty, `true`/`false` (`True`, `TRUE`…), integers, `0x…`/`0o…`, floats, `.inf`, `.nan` — with one deliberate difference: a decimal number with a **leading zero stays text** (`00123`, zip codes and IDs survive). `yes`/`no`/`on`/`off` are text (YAML 1.2). Quoted scalars are always text.

**Not supported — and rejected with a message rather than guessed at:** anchors (`&a`), aliases (`*a`), tags (`!!str`), complex keys (`? `), tab indentation, multi-line flow collections and multi-line quoted scalars.

**Which rows?** The same rules as JSON: a root sequence gives one row per item; a root mapping gives one row unless it has exactly one array-of-mappings member; `record:` takes a dotted path. Every document in a multi-document file contributes rows.

```yaml
name: svc
ports: [80, 443]
db:
  host: h
  tls: true
notes: |
  line1
  line2
```
→ one row: `db_host="h"` `db_tls=true` `name="svc"` `notes="line1\nline2\n"` `ports="[80,443]"`.

### 6.6 INI (`ini`)

- `[section]` starts a row containing the column `section`.
- Keys before the first section form one row **without** a `section` column.
- `key = value` and `key: value` are both accepted; blank lines and lines starting `;` or `#` are comments.
- Value forms: `"double quoted"` (escapes `\" \\ \n \t \r`), `'single quoted'` (literal), or bare. A bare value ends at an inline comment — a `;` or `#` **preceded by whitespace** (so `http://h/p#frag` is intact).
- Quoted values are text; bare values use the canonical typing; an empty value is the empty string.
- A key with no `=`/`:` becomes a key with an empty value.
- Errors: unterminated `[`, text after a section header, missing key name, unterminated quote.

```ini
top=1
[web]
port=8080 ; http
name="a ; b"
[db]
host=localhost
```
→ row 1 `top=1`; row 2 `name="a ; b"` `port=8080` `section="web"`; row 3 `host="localhost"` `section="db"`.

### 6.7 WebTable (`webtable`)

A text-table format with typed columns; full specification in [Appendix B](#appendix-b--webtable-file-format). Each data row becomes a row keyed by column name; values of `Integer`, `Unsigned` and `Decimal` columns are typed, everything else is text. Malformed files error with the line number: ragged rows, non-numeric values in numeric columns, unknown column types, unterminated quotes.

### 6.8 JSON-ish "envelope" documents

Because of the single-array rule, many real-world documents need no `record:` at all, including [JSON Feed](https://jsonfeed.org) (`{"version":…, "items":[…]}`). If an envelope has two array members (say `items` and `errors`), pick one with `record:`.

### 6.9 Feeds (`rss`, `atom`, `feed`)

`rss` reads RSS 2.0 and RSS 1.0 (RDF) — one row per `<item>`. `atom` reads Atom 1.0 — one row per `<entry>`. `feed` (read only) detects which from the root element and fails clearly on anything else (`feed: root element <html> is not rss, feed (Atom) or rdf:RDF`). Feed fields are **kept as text** (a headline "2024" stays "2024").

**RSS columns.** Every child of `<item>` becomes a column using the XML rules above, so you get `title`, `link`, `description`, `guid`, `pubDate`, `author`, namespaced extras such as `dc_creator` and `content_encoded`, and `enclosure_url` / `enclosure_length` (an integer) / `enclosure_type`. Repeated `<category>` (and `dc:subject`) values are joined into one `category` column as `a, b`. A `published` column is added: the `pubDate` (RFC 822) or `dc:date` converted to ISO-8601 UTC (`Tue, 10 Jun 2003 04:00:00 +0200` → `2003-06-10T02:00:00Z`; the common US zone names are understood; two-digit years are windowed at 50).

**Atom columns.** `title`, `id`, `updated`, `published`, `summary`, `rights`, `content` (all text, including the text inside XHTML content), `content_src`, `author_name` / `author_email` / `author_uri` (the first author), `link` (the `rel="alternate"` or unlabelled link), `enclosure_url` / `enclosure_type` / `enclosure_length`, and `category` (terms joined as `a, b`). `updated` and `published` are normalised to ISO-8601 UTC when parseable, otherwise left as written.

```xml
<item><title>T</title><link>http://x</link><pubDate>Tue, 10 Jun 2003 04:00:00 GMT</pubDate>
      <category>a</category><category>b</category>
      <enclosure url="http://x/a.mp3" length="9" type="audio/mpeg"/></item>
```
→ `category="a, b"` `enclosure_length=9` `enclosure_type="audio/mpeg"` `enclosure_url="http://x/a.mp3"` `link="http://x"` `pubDate="Tue, 10 Jun 2003 04:00:00 GMT"` `published="2003-06-10T04:00:00Z"` `title="T"`.

### 6.10 Writing files

File **backends** write through the same library: after a successful `INSERT`/`UPDATE`/`DELETE` the whole file is re-serialised and replaced atomically (temp file + rename). Notes:

- The file is rewritten only after a write — reading never touches it.
- **CSV keeps its column order**; new columns are appended alphabetically. Other formats have no column order and are written alphabetically.
- JSON is written as a pretty array of objects, JSON Lines one object per line, XML as `<root><record>…</record></root>`, YAML as a list of mappings (strings that would otherwise read back as numbers, booleans or null are quoted), INI as one section per row, RSS/Atom as minimal feeds built from `title`, `link`, `description`/`summary`, `guid`/`id`, `pubDate`/`updated`, `author`/`author_name`, `category`.
- A write **replaces the file's shape**: updating a JSON file that held one object turns it into an array of one object.
- Comments and formatting in the original file are not preserved.
- Binary values cannot be stored in text files (the write fails).

---

## 7. Databases and SQL

### 7.1 SQLite

The `sqlite` driver runs real SQL through the SQLite C library.

- **One statement per call.** A trailing `;` is fine; a second statement is rejected at generation time (and at run time if built dynamically).
- **Parameters are quoted by the generated code.** The generator splits your SQL into text and `:name` placeholders when the component is generated; at run time each placeholder is replaced by a safely quoted literal (strings in `'…'` with `'` doubled, integers and doubles as numbers — doubles with 17 significant digits —, booleans as `1`/`0`, null as `NULL`). A value containing a NUL byte, or a non-finite number, fails the call.
- A placeholder may appear **quoted** (`':id_ext'` is read as `:id_ext`) or bare. A placeholder **inside a longer string literal** (`'%:q%'`) is rejected — build the pattern with SQL: `'%' || :q || '%'`.
- Comments (`--`, `/* */`) and `::` casts are understood by the tokenizer; placeholders inside comments are ignored.
- Result values: `INTEGER` → integer, `REAL` → double, `NULL` → null, `TEXT` → text (then subject to the lossless typing rule in [§9.2](#92-lossless-typing)), `BLOB` → binary (not meaningful in templates; select `hex(col)` or cast to text).
- Errors are **reported**: prepare failures, constraint violations (`UNIQUE`, `NOT NULL`), a missing table — the call returns `{ok:false, err:"sqlite query failed: …"}`.
- `update` statements run through the same path, so `CREATE TABLE IF NOT EXISTS …`, `INSERT`, `UPDATE`, `DELETE`, `PRAGMA …` all work.
- The connection is opened at `on_init` and kept open. The component does not set `journal_mode`, timeouts or foreign-key pragmas; issue a `PRAGMA` update method if you need them.

```yaml
sql: "SELECT COUNT(*) AS orders, COALESCE(SUM(total), 0) AS revenue
      FROM orders WHERE customer = :customer"
```
With the data of example 05, `customer_summary("Ann")` → `Ann: 2 orders, 15.5 total`; the string `x'; DROP TABLE orders; --` is stored and queried as a plain customer name.

### 7.2 The SQL subset for memory and file drivers

The `memory` driver and every file driver (`csv`, `tsv`, `json`, `jsonl`, `xml`, `yaml`, `ini`, `rss`, `atom`) understand four statements, so a flat file can be used with the same definitions you would write for SQLite:

```sql
SELECT * FROM t [WHERE cond [AND cond …]]
SELECT col1, col2 FROM t [WHERE …]
INSERT INTO t (col1, col2) VALUES (v1, v2)
UPDATE t SET col = v [, col = v …] [WHERE …]
DELETE FROM t [WHERE …]
```

- `cond` is `column op value` with `op` one of `=  !=  <>  <  <=  >  >=`, or `column IS NULL` / `column IS NOT NULL`.
- `value` is a quoted string (`'it''s'`), a number, `TRUE`, `FALSE`, `NULL` — or, after generation, a `:param`.
- `AND` only. **No `OR`, `LIKE`, `IN`, `BETWEEN`, `ORDER BY`, `GROUP BY`, `LIMIT`, joins, `DISTINCT`, aliases, expressions** (`SET n = n + 1`) **or column-to-column comparison.** The generator rejects these when it generates the component, with a message naming the first unsupported construct.
- Comparison rules: two numbers compare numerically (integers exactly); a number against text compares as text; **anything compared with NULL is false** (use `IS NULL`).
- A missing column reads as NULL.
- For file drivers the **table name is ignored** (the file is the table); for `memory` it selects a table that is created on first use.
- A statement that does not fit throws; it never silently does nothing. In particular, `DELETE`/`UPDATE` with a malformed `WHERE` changes **nothing**.

Writes to a file backend replace the file atomically ([§6.10](#610-writing-files)). They rewrite the whole file, so this is a good fit for files up to thousands of rows, not for large or highly concurrent datasets — use SQLite for those.

### 7.3 Choosing a backend

| You have… | Use |
|---|---|
| Relational data, concurrent readers, more than a few thousand rows | `sqlite` |
| A file you only **read** (export, feed, settings) | a `file` **source** — no backend needed |
| A small file you also **modify**, or want filtered with `WHERE` | a file **backend** (`csv`, `json`, …) |
| Scratch data inside one component's lifetime | `memory` |

A `file` source parses the file on each call and supports `{param}` in the path; a file backend has a fixed path set at `on_init`.

### 7.4 Enterprise databases

Three native drivers cover the common corporate databases:

| Driver names | Library | Typical systems |
|---|---|---|
| `postgresql` (`postgres`, `pgsql`) | libpq | PostgreSQL (tested with 16) and servers that speak its protocol |
| `mysql` (`mariadb`) | MySQL/MariaDB C client | MariaDB (tested with 10.11) and MySQL |
| `odbc`, `sqlserver` (`mssql`), `oracle`, `db2` | the platform's ODBC driver manager **plus the vendor's ODBC driver** | Microsoft SQL Server, Oracle Database, IBM Db2, and any other database with an ODBC driver (see [§7.4.4](#744-what-has-been-verified) for what has and has not been tested) |

`sqlserver`, `mssql`, `oracle` and `db2` are the same ODBC driver under a clearer name (the name appears in error messages). There is no OCI or other proprietary-protocol driver: Oracle and SQL Server are reached through their official ODBC drivers.

A component links only the libraries its backends use, and each driver is compiled in only when its client headers are found ([§11.1](#111-the-generated-build)). If a driver was compiled out, `on_init` fails with `driver not available: postgresql (built without libpq)` (or the equivalent) and every call reports it.

#### 7.4.1 Connection strings

The backend `uri` is the connection string, usually assembled from `${VAR}` references so secrets stay in the environment:

```yaml
backends:
  - { name: erp,  driver: postgresql, uri: "host=${PGHOST} port=5432 dbname=erp user=${PGUSER} password=${PGPASSWORD} sslmode=require" }
  - { name: crm,  driver: mariadb,    uri: "host=${DBHOST};port=3306;dbname=crm;user=${DBUSER};password=${DBPASS};charset=utf8mb4;ssl_ca=/etc/ssl/ca.pem" }
  - name: bank
    driver: sqlserver
    uri: "Driver={ODBC Driver 18 for SQL Server};Server=${MSSQL_HOST};Database=bank;UID=${MSSQL_USER};PWD=${MSSQL_PASSWORD};Encrypt=yes"
  - name: hr
    driver: oracle
    uri: "Driver={Oracle 19 ODBC driver};DBQ=//${ORA_HOST}:1521/HR;UID=${ORA_USER};PWD=${ORA_PASSWORD}"
```

| Driver | Accepted forms |
|---|---|
| PostgreSQL | any libpq connection string (`host=… dbname=… user=… password=… sslmode=… connect_timeout=…`) or a `postgresql://user:password@host/db` URL |
| MySQL / MariaDB | `host=…;port=…;dbname=…;user=…;password=…;charset=…;socket=…;ssl_ca=…;ssl_cert=…;ssl_key=…` (keys are case-insensitive; `database`/`db` and `uid`/`pwd` are accepted), or `mysql://user:password@host:3306/db`. The default charset is `utf8mb4`. |
| ODBC | a full ODBC connection string, or `DSN=name;UID=…;PWD=…` for a data source configured on the machine |

The connection is opened once in `on_init` and kept. **There is no automatic reconnect or pool**: if the server drops the connection, calls fail with the database's error until the component is re-initialised. Put a supervisor or a health check (`probe()`) around it, or restart the host. Timeouts, TLS and similar options are the connection string's business (`connect_timeout`, `sslmode`, `ssl_ca`, `Encrypt=yes`, `ConnectionTimeout` …). Each statement runs in autocommit mode; for multi-statement transactions put the logic **inside a stored procedure** and call that.

#### 7.4.2 SQL and parameter binding

`sql` sources and `update` methods work exactly as for SQLite — `:name` placeholders, one statement per call — but the values never become part of the SQL text on the way to the server:

| Driver | How a value reaches the server |
|---|---|
| PostgreSQL | **Server-side parameters** (`$1`, `$2` …, extended protocol, `PQexecParams`). The statement text and the values travel separately. |
| ODBC | **Bound parameters** (`?`, `SQLBindParameter`): `BIGINT`, `DOUBLE`, `BIT`, `VARCHAR`/`LONGVARCHAR` and binary, `NULL` as `SQL_NULL_DATA`. |
| MySQL / MariaDB | The client library's charset-aware escaping (`mysql_real_escape_string`, which also honours `NO_BACKSLASH_ESCAPES`), then quoted literals. This is the MySQL C API's recommended method for the text protocol; it is escaping, not server-side binding. |

Result values: integers and floating-point columns become integers and doubles, booleans become booleans, `NULL` is null, binary columns are bytes. **`DECIMAL`/`NUMERIC`, dates, times and text columns arrive as text**, and the lossless typing rule applies ([§9.2](#92-lossless-typing)): `1200.50` stays the text `"1200.50"`, which is what you want for money. Format it with the formatting layer (`{{balance|cur:USD:group}}` → `$1,200.50`, [§8.6](#86-the-formatting-layer-valuespec)) rather than converting it to a double.

Errors carry the server's message and SQLSTATE: `postgresql query failed: business rule violated: 42 [SQLSTATE P0001]`.

#### 7.4.3 Stored procedures and functions

A **procedure source** calls a routine and exposes a result set as rows; a **`call` method** runs a routine for its effect and returns its OUT values. Both are bound by the driver exactly like SQL parameters.

```yaml
sources:
  - name: acct                         # rows from get_account(p_id)
    type: procedure
    backend: erp
    procedure: billing.get_account
    args: [ { name: p_id, param: id } ]
  - name: adj                          # OUT parameter, no rows wanted
    type: procedure
    backend: erp
    procedure: adjust_balance
    result_set: 0
    outputs_source: adj_out            # a one-row source with the OUT/INOUT values
    args:
      - { name: p_id,        param: id }
      - { name: p_delta,     param: delta }
      - { name: new_balance, dir: out, type: number }

methods:
  - name: touch                        # called only for its side effect
    signature: "(integer, string) -> bool"
    params: [ { name: id, type: integer }, { name: note, type: string } ]
    call:
      backend: erp
      procedure: touch_note
      args: [ { name: p_id, param: id }, { name: p_note, param: note } ]
```

How each database is called:

| | PostgreSQL | MySQL / MariaDB | ODBC (SQL Server, Oracle, DB2 …) |
|---|---|---|---|
| Call text | `kind: function` (default): `SELECT * FROM fn($1, …)`; `kind: procedure`: `CALL proc($1, …)` | `CALL proc(…)`; `kind: function`: `SELECT fn(…) AS return_value` | `{call proc(?, …)}`, or `{? = call proc(?, …)}` with `return_value: true` |
| IN | server parameter | escaped literal | `SQL_PARAM_INPUT` |
| OUT | function: the OUT columns of the result row; procedure: the row `CALL` returns (OUT arguments are passed as `NULL`) | session variable `@_udb_n`, read back after the call | `SQL_PARAM_OUTPUT` buffer of the declared `type`/`size` |
| INOUT | server parameter; value read from the returned row | session variable pre-set to the value | `SQL_PARAM_INPUT_OUTPUT` |
| Result sets | one (function) / none (`CALL`) | **all** of them (`result_set: n` picks one) | **all** of them (`SQLMoreResults`) |
| Return value | the function's result set is the value | — (use OUT or `kind: function`) | `return_value: true` |

Behaviour to know:

- **One call per method call.** A procedure source is executed each time a method that uses it runs — including methods that only use its `outputs_source`. A procedure with side effects therefore runs once per call; do not list the same procedure source twice in a method.
- **OUT values are typed by your declaration** (`type: number` turns a `DECIMAL` OUT value into a double). Result-set columns follow the typing rule above.
- A routine that raises an error (`RAISE EXCEPTION`, `SIGNAL SQLSTATE`, `THROW`) makes the call fail with the server's message and SQLSTATE; nothing partial is returned.
- **Names are validated** (`schema.name`, no quotes) because the name is part of the call text. Quoted or case-sensitive identifiers and three-part names beyond `a.b.c` are not supported — create a synonym or wrapper instead.
- `call` methods return `true` (or `{...}` JSON of the OUT values when there are any); procedure sources feed templates like any other source, including `{{source.column|spec}}` formatting.
- Oracle: scalar IN/OUT arguments work through `{call pkg.proc(?, ?)}`. A procedure that returns a **REF CURSOR** needs the Oracle ODBC driver's own result-set syntax; the `sql` source passes your text to the driver unchanged, so you can use it there. SQL Server and Db2 procedures that `SELECT` return their result sets directly.

#### 7.4.4 What has been verified

| Path | Verified against |
|---|---|
| PostgreSQL native — bound parameters, functions, procedures with INOUT, OUT functions, raised errors | a real PostgreSQL 16 server |
| MySQL/MariaDB native — escaping, procedures, OUT/INOUT, several result sets, `SIGNAL` errors, functions | a real MariaDB 10.11 server |
| ODBC — bound parameters, result sets, procedure calls with OUT/INOUT/multiple result sets | PostgreSQL ODBC and MariaDB ODBC drivers against those servers |
| Generated components — built with their own CMake, loaded, called against both servers | PostgreSQL and MariaDB |
| **SQL Server, Oracle, Db2** | **Not tested.** They use the verified ODBC code path through the vendors' drivers, but no such server was available. `{? = call …}` (return value) is implemented to the ODBC specification but the one driver available for testing (psqlodbc) does not support it. Run the ODBC examples against your server before relying on it. |

### 7.5 mapdb

`mapdb_store.hpp` is an embedded store with typed columns, primary-key-style indexing and flush-to-disk. A `mapdb` backend makes the generated component open (and create, if needed) a `mapdb::store` at the given directory and keep it in a private member `be_<name>` (a `std::unique_ptr<mapdb::store>`). **The generator does not generate any reads or writes for it** — sources and updates cannot target mapdb — so today this backend only opens the store; using it means adding code to the generated class yourself. Treat it as a hook, not a finished feature (see [§14](#14-limitations-and-roadmap)). `examples/12_mapdb_backend.yaml` shows the definition.

---

## 8. The template language

A template is plain text with `{{tags}}`. It is parsed when the component is generated; each tag is compiled into direct code, so unknown names are caught early and rendering is a single pass.

### 8.1 Tags

| Tag | Meaning |
|---|---|
| `{{name}}` | A method parameter, `now`, the value of a scalar source (`abi`/`literal`/`env`), or — for a row source — **all its rows** serialised (see §8.3). Inside a loop: the column of the current row. |
| `{{source.column}}` | The column of the **first** row of `source` (null → empty/`null` if there is no row or no such column). |
| `{{source.count}}` | The number of rows. |
| `{{#source}} … {{/source}}` | Repeat the enclosed text for every row of `source`. Loops may be nested (over different sources). |
| `{{now}}` | Current UTC time, `YYYY-MM-DDTHH:MM:SSZ`, taken when the call renders. |
| `{{name\|spec}}`, `{{source.column\|spec}}` | Any value tag followed by a **format spec** — `{{total\|cur:USD:group}}`, `{{disk\|bytes:1:iec}}`, `{{when\|date:%d/%m/%Y}}`. See [§8.6](#86-the-formatting-layer-valuespec). |

Syntax: names are identifiers (`[A-Za-z_][A-Za-z0-9_]*`); spaces inside the braces are allowed (`{{ name }}`, `{{ #rows }}`); anything else between `{{` and `}}` (for example `{{a-b}}` or `{{ x y }}`) is a generation error. A lone `{{` with no closing `}}` is ordinary text. An unmatched or unclosed loop tag is an error.

A line that contains **only** a loop tag (`{{#rows}}` or `{{/rows}}`, optionally with surrounding spaces) is removed together with its newline, so loops read naturally on their own lines:

```text
{{news.count}} headlines
{{#news}}
{{published}}  {{title}}  <{{link}}>  [{{category}}]
{{/news}}
```
renders (example 04):

```text
2 headlines
2025-06-10T02:00:00Z  Launch day & what's next  <https://example.com/launch>  [product, news]
2025-09-01T10:30:00Z  Maintenance window  <https://example.com/maint>  []
```

### 8.2 Name resolution

Outside a loop, `{{name}}` is resolved in this order: **method parameter → `now` → scalar source value → row source (all rows)**. Anything else is a generation error naming the method and the tag.

Inside a loop, `{{name}}` first looks for a **column of the current row**, then falls back to a method parameter of that name. A name that is neither a known column nor a parameter renders empty — columns cannot be checked at generation time because they come from data. Referencing `{{other.col}}` from inside a loop works too and reads the first row of the other source.

### 8.3 Output formats and escaping

`output_format` decides how values are escaped when inserted, and how `{{source}}` serialises rows. The template text itself is never altered.

| Format | Scalar insertion | `{{source}}` (all rows) |
|---|---|---|
| `text` | raw text; null is empty | one line per row, values comma-separated, **no header** |
| `json` | outside quotes: strings quoted+escaped, numbers/booleans bare, null → `null`; **inside quotes**: content escaped only | JSON array of objects, e.g. `[{"id":1,"name":"Ann"}]` |
| `yaml` | like `json` (valid YAML flow scalars) | `- key: value` blocks |
| `xml` / `html` | `& < > " '` become entities | `<record><col>…</col></record>` lines (xml) or `<tr><td>…</td></tr>` lines (html) |
| `csv` | quoted only if it contains a comma, quote or line break; inside quotes `"` is doubled | header line (column names) then one line per row |

The generator decides "inside quotes" for each tag by counting unescaped `"` characters in the template text before it, so `"name": "{{who}}"` (inside) and `"count": {{n}}` (outside) are each escaped correctly:

```yaml
output_format: json
template: '{"who": "{{who}}", "n": {{n}}, "rows": {{rows}}}'
```

Because `json` escaping is context-aware you can inject any string — quotes, backslashes, newlines, control characters — and the result stays valid JSON.

Rows from `{{source}}` serialise their columns alphabetically; arrays and nested structures that were flattened to text appear as **escaped strings** (a `tags` column holding `["a","b"]` prints as `"[\"a\",\"b\"]"` in JSON output).

### 8.4 What the language deliberately does not have

There are no conditionals, no "last item" test (so comma-separated JSON must use `{{source}}` rather than a hand-written loop), no filters or formatting specifiers, and no escape for a literal `{{…}}` that looks like a tag. Do filtering and ordering in SQL (or the SQL subset); use `output_format` to get the right escaping. For anything beyond that, post-process in the caller.

### 8.5 Single pass

The template is rendered once, left to right. **Inserted values are never re-scanned**, so data containing `{{secret.token}}` is printed literally and cannot reach other sources.

---

### 8.6 The formatting layer: `{{value|spec}}`

Any value tag can carry a **format spec** after a vertical bar. The spec turns a number, date or size into display text:

```text
{{total|cur:USD:group}}        →  $1,234,567.89
{{ratio|pct:1}}                →  18.3%
{{latency|measure:s}}          →  12.3 µs
{{disk|bytes:1:iec}}           →  4.7 GiB
{{when|datetime:%d %b %Y %H:%M}}  →  05 Mar 2025 15:07
{{ledger.amount|cur:EUR:eu:suffix:group}}  →  1.234,50 €
```

It works on parameters, `{{source.column}}`, loop columns and `{{now}}`. A format cannot be applied to `{{source}}` as a whole (name the column instead) or to loop tags. Tokens after the head are separated by `:` and are case-insensitive; spaces around the spec are ignored. A spec cannot contain `{` or `}` (the template tag would end there); the first `|` in the tag starts the spec, so patterns may contain further `|`.

**Setting formats once.** A transform's `formats:` map ([§5.6](#56-transforms)) supplies a default spec for a column or parameter wherever the template inserts it, including the columns of `{{source}}` in the text/csv/xml/html output formats.

**What the result is.** A formatted value is **text**. In `json`/`yaml` output an unquoted `{{x|dec:2}}` therefore becomes a quoted string (`"12.50"`); put the tag inside quotes yourself when you want the text, or leave the number unformatted when you want a JSON number. Formatting happens *before* escaping, so the result is escaped for the output format like any other text.

**Errors, not guesses.** A null formats as empty text. A value the spec cannot handle — text given to a numeric spec, a fraction given to `hex`, a boolean given to `cur`, an unparseable date — fails the call with `format 'cur:USD': 'abc' is not a number`. Numeric text is accepted (`"1200.50"` from a database or CSV formats as 1200.5; `"00123"` as 123); text that merely looks numeric with symbols (`"$5"`, `"1,200.00"`) is rejected.

**Rounding is on decimal digits.** Doubles are rounded from their shortest decimal text, integers and numeric text exactly, so `1.005` with `dec:2` gives `1.01`, not the `1.00` binary floating point would give.

#### Spec reference

**Numbers**

| Spec | Meaning | Example (input → output) |
|---|---|---|
| `plain` | the value as written (`:group` adds separators) | `0.1` → `0.1` |
| `int[:nogroup]` | rounded to a whole number, grouped | `1234567` → `1,234,567`; `2.5` → `3` |
| `dec[:P][:ROUND][:group][:LOCALE]` | fixed decimals, `P` places (default 2) | `1234567.891` with `dec:2:group` → `1,234,567.89` |
| `pct[:P][:ROUND][:group][:LOCALE]` | ratio × 100 with `%` (default 1 place) | `0.1234` with `pct:1` → `12.3%` |
| `hex[:W][:pad0][:0x][:upper]` | hexadecimal (whole numbers; negatives as 64-bit) | `255` with `hex:4:pad0:0x` → `0x00ff` |
| `oct[:W][:0o]`, `bin[:W][:pad0][:0b]` | octal, binary | `5` with `bin:8:pad0` → `00000101` |

**Rounding modes** (`ROUND`): `nearest` (default; half away from zero), `even` (banker's rounding), `up` (toward +∞), `down` (toward −∞), `trunc` (toward zero).

| Input | `dec:2` | `dec:2:even` | `dec:0` | `dec:0:even` | `dec:1:up` | `dec:1:down` | `dec:1:trunc` |
|---|---|---|---|---|---|---|---|
| `1.005` | `1.01` | `1.00` | | | | | |
| `2.5` | | | `3` | `2` | | | |
| `-1.21` | | | | | `-1.2` | `-1.3` | `-1.2` |

**Locales** (`LOCALE`): `us` (default) `1,234.5` · `eu` (`de`) `1.234,5` · `fr` `1 234,5` (no-break space) · `ch` `1’234.5` · `in` `12,34,567.5` (lakh/crore grouping).

**Finance** — `cur:CODE[:P][:ROUND][:group][:acct][:code][:suffix][:sign][:LOCALE]`

| Spec | Input | Output |
|---|---|---|
| `cur:USD:group` | `1234567.891` | `$1,234,567.89` |
| `cur:EUR:eu:suffix:group` | `1234.5` | `1.234,50 €` |
| `cur:USD:acct:group` | `-1234.5` | `($1,234.50)` |
| `cur:USD:code:group` | `1234.5` | `USD 1,234.50` |
| `cur:USD:code:suffix:group` | `1234.5` | `1,234.50 USD` |
| `cur:JPY:group` | `1234.5` | `¥1,235` |
| `cur:KWD` | `1.2345` | `KWD 1.235` |
| `cur:INR:in:group` | `1234567.5` | `₹12,34,567.50` |
| `cur:CHF:ch:group` | `1234.5` | `CHF 1’234.50` |
| `cur:USD:sign` | `5` | `+$5.00` |
| `cur:USD:even` | `2.665` | `$2.66` |
| `cur:XYZ` | `5` | `XYZ 5.00` |

The currency code defaults to `USD`. The number of decimals comes from the currency (0 for JPY, KRW, VND, CLP, ISK; 3 for KWD, BHD, OMR, JOD, TND; 8 for BTC; otherwise 2) unless you give `P`. Symbols are built in for USD $, EUR €, GBP £, JPY/CNY ¥, CAD C$, AUD A$, NZD NZ$, HKD HK$, SGD S$, MXN MX$, BRL R$, INR ₹, KRW ₩, RUB ₽, TRY ₺, ILS ₪, THB ฿, VND ₫, PHP ₱, UAH ₴, NGN ₦, BTC ₿ and a few text prefixes (CHF, kr, zł, Kč, Ft, R, RM, Rp …); any other code prints as `CODE 1,234.50`. Zero is never signed (`-0.001` formats as `$0.00`). `acct` writes negatives in parentheses.

**Scientific and engineering**

| Spec | Input | Output |
|---|---|---|
| `sci[:P][:upper]` (default 6 places) | `12345.678` with `sci:3` | `1.235e+04` |
| `sci:2:upper` | `0.000123` | `1.23E-04` |
| `eng[:P]` — exponent a multiple of 3 (default 3 places) | `12345.678` with `eng:3` | `12.346e+03` |
| `eng:2` | `0.000012345` | `12.35e-06` |
| `sig[:N]` — N significant digits (default 3) | `1234.5` with `sig:3` / `0.012345` with `sig:3` | `1.23e+03` / `0.0123` |

Mantissas are produced from exact decimal digits, so `sci:0` of `9.5` is `1e+01` and `eng:1` of `999.96` is `1.0e+03` (the exponent carries).

**Scientific measurements (SI)** — `measure:UNIT[:P][:ascii][:group]` (alias `si:`) scales the value to the best SI prefix, from yocto (10⁻²⁴) to yotta (10²⁴), and appends the prefix and your unit. `P` is the number of decimals; without it up to two are shown and trailing zeros are trimmed.

| Spec | Input | Output |
|---|---|---|
| `measure:s` | `0.0000123` | `12.3 µs` |
| `measure:Hz` | `2400000000` | `2.4 GHz` |
| `measure:V` | `0.5` | `500 mV` |
| `measure:Pa` | `101325` | `101.33 kPa` |
| `measure:F` | `4.7e-12` | `4.7 pF` |
| `measure:m:3` | `1234` | `1.234 km` |
| `measure:m` | `999.999` | `1 km` (rounding carries into the next prefix) |
| `measure:s:ascii` | `0.0000015` | `1.5 us` |

Give the **base unit** (`g`, not `kg`; `m`, not `km`). Units that are not SI-prefixable (`min`, `°C`) will still get a prefix — use `dec` and add the unit in the template instead.

**Computer sizes** — `bytes[:P][:si|iec|jedec][:UNIT]` (alias `size:`), `bits` and `bitrate` for bits and bits per second.

| Mode | Powers | Labels |
|---|---|---|
| `si` (default) | 1000 | B, kB, MB, GB, TB, PB, EB |
| `iec` | 1024 | B, KiB, MiB, GiB, TiB, PiB, EiB |
| `jedec` | 1024 | B, KB, MB, GB, TB, PB, EB (the traditional Windows-style display) |

| Spec | Input | Output |
|---|---|---|
| `bytes` | `512` / `1536` / `1500000` | `512 B` / `1.5 kB` / `1.5 MB` |
| `bytes:2` | `1234567890` | `1.23 GB` |
| `bytes:1:iec` | `1536` | `1.5 KiB` |
| `bytes:jedec` | `1048576` | `1.0 MB` |
| `bytes:1:GB` (force a unit: `B K KB M MB G GB T TB P PB E EB`, or `KiB MiB …`) | `1500000000` | `1.5 GB` |
| `bytes:0:MB` | `1500000` | `2 MB` |
| `bytes:1:K` | `1536` | `1.5 kB` (single letters follow the mode; add `jedec` for 1024) |
| `bytes` | `999999` | `1.0 MB` (carries) |
| `bitrate:1` | `2500000` | `2.5 Mbit/s` |
| `bits` | `1500` | `1.5 kbit` |

Byte counts below one unit print without decimals (`512 B`). A forced unit with an `i` in its name (`MiB`) implies `iec`.

**Dates and times** — `date`, `time`, `datetime` format in **UTC**; `localdate`, `localtime`, `localdatetime` use the host's time zone. Each takes an optional strftime-style pattern after the colon (the whole remainder, colons included): `date` = `%Y-%m-%d`, `time` = `%H:%M:%S`, `datetime` = `%Y-%m-%d %H:%M:%S`.

Accepted inputs: ISO-8601 (`2025-03-05`, `2025-03-05T15:07:00Z`, with offsets such as `+02:00`; fractional seconds are ignored; a date alone means midnight UTC), RFC 822 (`Tue, 10 Jun 2003 04:00:00 GMT`), and epoch seconds (a number or numeric text). Anything else is an error.

| Spec | Input | Output |
|---|---|---|
| `date` | `2025-06-10T04:00:00+02:00` | `2025-06-10` |
| `datetime` | same | `2025-06-10 02:00:00` |
| `date:%d/%m/%Y` | `2025-03-05` | `05/03/2025` |
| `date:%A, %B %e, %Y` | `2025-03-05` | `Wednesday, March  5, 2025` |
| `datetime:%I:%M %p` | `2025-03-05T15:07:00Z` | `03:07 PM` |
| `datetime:%F %T %Z` | `1700000000` | `2023-11-14 22:13:20 UTC` |
| `localdatetime:%Y-%m-%d %H:%M %Z` (TZ=America/New_York) | `2025-07-04T12:00:00Z` | `2025-07-04 08:00 EDT` |

Pattern codes: `%Y %y %C` year · `%m %b %h %B` month · `%d %e` day · `%j` day of year · `%a %A %u %w` weekday · `%H %I %M %S %p` time · `%F` (`%Y-%m-%d`) `%T` (`%H:%M:%S`) `%R` (`%H:%M`) `%D` (`%m/%d/%y`) · `%z` offset `+0200` · `%Z` zone name · `%s` epoch seconds · `%n %t %%`. Month and day names are English. An unknown code is copied through unchanged.

**Durations** — `dur[:days|short|long|clock|iso]`, input in seconds (rounded to a whole second).

| Spec | Input | Output |
|---|---|---|
| `dur` (hours as the largest unit) | `3661` / `90061` | `1h 1m 1s` / `25h 1m 1s` |
| `dur:days` | `90061` | `1d 1h 1m 1s` |
| `dur:short` (zero parts omitted) | `3600` | `1h` |
| `dur:long` | `90120` | `1 day 1 hour 2 minutes` |
| `dur:clock` | `3661` | `01:01:01` |
| `dur:iso` | `3661` | `PT1H1M1S` |

**Text and pictures** — `text:W[:left|right|center][:ellipsis]` pads or cuts to width `W` (counted in characters, UTF-8 aware): `text:6:right` of `ab` → `    ab`; `text:5:ellipsis` of `abcdefgh` → `ab...`. `img[:TEMPLATE]` wraps the value in markup, `%s` standing for it: `img` → `<img src='a.png'/>`.

**GPS coordinates** — `geo:lat` and `geo:lon` (`geo:lat|lon[:dd|dm|dms][:P][:ROUND]`) write a coordinate with a hemisphere letter instead of a sign, in decimal degrees, degrees and minutes, or degrees, minutes and seconds. `P` is the number of decimals of the last unit (defaults: `dd` 5, `dm` 3, `dms` 1). A latitude outside −90…90 or a longitude outside −180…180 is an error. Minutes and seconds are computed exactly and **carry** correctly (`10.9999999` as `dms` is `11°0′0.0″ N`).

| Spec | Input | Output |
|---|---|---|
| `geo:lat` | `48.85837` | `48.85837° N` |
| `geo:lon` | `-73.98566` | `73.98566° W` |
| `geo:lat:dms` | `-33.85678` | `33°51′24.4″ S` |
| `geo:lon:dms` | `151.21526` | `151°12′54.9″ E` |
| `geo:lat:dm` | `-33.85678` | `33°51.407′ S` |
| `geo:lat:dms:0` | `40.74844` | `40°44′54″ N` |
| `geo:lat:dms` | `10.9999999` | `11°0′0.0″ N` |

**URL encoding** — `url` percent-encodes a value for use inside a URL (RFC 3986: letters, digits and `- . _ ~` are kept; every other byte of the UTF-8 text becomes `%XX`). `url:path` also keeps `/`. Use it for any text you put in a link: `https://www.openstreetmap.org/search?query={{street|url}}`.

| Spec | Input | Output |
|---|---|---|
| `url` | `Bennelong Point` | `Bennelong%20Point` |
| `url` | `1 Chome-1-2 Oshiage, Sumida City` | `1%20Chome-1-2%20Oshiage%2C%20Sumida%20City` |
| `url` | `é€` | `%C3%A9%E2%82%AC` |
| `url` | `a&b=c?d#e` | `a%26b%3Dc%3Fd%23e` |
| `url:path` | `a/b c` | `a/b%20c` |

In an HTML template write `&amp;` between query parameters in the template text (`?mlat=…&amp;mlon=…`): text outside tags is copied exactly, while inserted values are escaped for you.

**A complete example** (`examples/15_formatting.yaml`, called with revenue 1234567.891, margin 0.1834, mass 0.00275, clock 2.4e9, disk 5e9, Avogadro 6.02214076e23, uptime 90061 and a timestamp):

```text
Revenue:    $1,234,567.89
Margin:     18.3%
Mass:       2.75 mg
Clock:      2.40 GHz
Disk:       5.0 GB (4.7 GiB), 5 GB
Avogadro:   6.022e+23  eng 602.21e+21
Uptime:     1d 1h 1m 1s
Generated:  Wednesday 05 March 2025, 15:07 UTC
```

The same example's `ledger` method, whose transform only declares `formats:` and writes `{{ledger}}`, returns:

```csv
account,amount,date,qty
Software licences,"($1,234.50)",15/01/2025,3
Consulting,"$98,000.00",01/02/2025,1
Hardware,($0.01),31/03/2025,"1,200"
```

## 9. Typing and value rules

### 9.1 The value types

Rows carry five kinds of value: **null, boolean, 64-bit integer, double, string**. (Binary appears only from SQLite BLOB columns.)

### 9.2 Lossless typing

Text that arrives as text — unquoted CSV/TSV fields, SQLite `TEXT` columns, WebTable numeric columns — is turned into a number or boolean **only if that loses nothing**:

- `true` / `false` (lowercase) → boolean;
- a canonical decimal number (`-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?`) **whose rendering is identical to the original text** → integer or double;
- everything else stays text.

| Text | Becomes |
|---|---|
| `12`, `-3` | integer |
| `0.5` | double |
| `00123`, `007` | text (leading zeros) |
| `1.50`, `1.0`, `1e5` | text (re-rendering would change it) |
| `+5`, `0x1A`, `nan`, `inf`, `1.` | text |
| `99999999999999999999` | text (cannot be held exactly) |
| empty | empty string (in generated components) |

Quoted CSV/TSV fields are never retyped. This is why identifiers, phone numbers and prices survive a round trip. The consequence to remember: **a SQLite `TEXT` column containing `123` is treated as the number 123**, so in `json` output it prints bare (`123`) rather than quoted. If you need it to stay a string, store it with a non-canonical form or quote it in the template (`"{{id}}"` — inside quotes the content is escaped, not retyped).

### 9.3 Types fixed by the format

| Source | Typing |
|---|---|
| `json`, `jsonl` | the document's own types (`1.50` is the number 1.5 and renders `1.5`) |
| `yaml` | YAML 1.2 core rules with the leading-zero exception ([§6.5](#65-yaml-yaml-alias-yml)) |
| `xml`, `ini` (bare values) | canonical detection: integers and doubles typed, leading-zero numbers text |
| `rss`, `atom`, `feed` | text, except `enclosure_length` (integer) |
| `abi` parameters | the declared type (`string`, `integer`, `number`, `boolean`) |
| `literal` | the YAML type of `value` |
| `env` | text |

### 9.4 Column order

Rows read from files and databases are returned with columns in **alphabetical order**; that is the order of `{{source}}` serialisations and of the JSON result of a method that has sources but no transform. (Your SQL `SELECT a, b` order is not preserved — name columns in the template instead.) CSV files written by a file backend keep the file's own column order.

### 9.5 Numbers in output

Integers print in full. Doubles print with the shortest text that reads back to the same value (up to 17 significant digits), so `0.1` prints `0.1` and `1.0/3` prints `0.3333333333333333`. Non-finite doubles print as `null` in JSON/YAML output.

---

## 10. The generated component

### 10.1 What is written

For a component named `orders`, the generator writes into the output folder:

| File | Purpose |
|---|---|
| `orders.hpp` | Declaration of the component class: identity constants, the method table, private members (backends, one `<method>_impl` per method). |
| `orders.cpp` | Implementation: shared helpers, lifecycle, argument handling and the `<method>_impl` functions (generated SQL builders, source fetchers and compiled templates). |
| `orders_abi.cpp` | The C ABI bridge: the cppux export macros, one per method. |
| `describe.json` | Machine-readable description of the component (below). |
| `CMakeLists.txt` | Builds the library; finds cppux and SQLite; installs the library and `describe.json`. |
| `build.sh` / `build.bat` | Configure-and-build script for the chosen compiler (`.bat` only for `msvc`). |
| bundled headers | The `.hpp` files the component needs, copied from `src/`: always `gencontainer.hpp` and `value_format.hpp`; plus `value_format.hpp` (the formatting layer), `entity_editor.hpp` (when a file source or any `universal_db` backend is used — `universal_db.hpp` includes it), `universal_db.hpp` and `udb_enterprise.hpp` (its enterprise drivers), `web_table_system.hpp` (as `webtable_system.hpp`), `mapdb_store.hpp`. |

**Do not edit the generated files.** They are overwritten on every generation, and the header says so. Change the definition and regenerate.

### 10.2 The class

```cpp
struct Orders : cppux::abi::service_component<Orders> {
  static constexpr std::string_view kind_name = "service";
  static constexpr std::string_view name      = "orders";
  static constexpr std::string_view version   = "1.0.0";

  static constexpr std::array<cppux::abi::method_sig, 3> methods = {{
    {"init_schema", "() -> bool", false},
    {"add_order", "(string, number) -> bool", false},
    {"customer_summary", "(string) -> string", false},
  }};

  int  on_load();   int  on_init();   void on_unload();   bool probe();
  cppux::value invoke(std::string_view m, const cppux::value* a, size_t n);
  void invoke_async(std::string_view m, const cppux::value* a, size_t n, cppux::resume_fn resume);
private:
  bool ready_ = false;
  std::string error_ = "component is not initialized";
  std::unique_ptr<udb::UniversalDatabase> be_db;
  cppux::value add_order_impl(std::string p_customer, double p_total);
  …
};
```

The method table (`methods`) is what cppux reports to the host. The base class is `cppux::abi::<kind>`, chosen by `metadata.kind`. Parameters are named `p_<name>` inside the generated functions so they can never collide with C++ keywords or members.

### 10.3 Lifecycle

| Stage | What the component does |
|---|---|
| `on_load` | Returns 0. Nothing else. |
| `on_init` | Opens every backend in definition order, expanding `${VAR}` in each `uri`. On any exception it records the message, returns `1` and the component stays **not ready**. On success sets ready. |
| `probe` | `true` when the component is ready — a cheap health check the host can call. |
| each call | If not ready: returns `{ok:false, err:<init error>}`. Otherwise checks the argument count, runs the method inside `try/catch`. |
| `on_unload` | Resets (closes) the backends. The stock cppux export macro exports `load`, `init`, `start` and `stop` only; if your host does not call `on_unload`, backends are closed when the library is unloaded and the static instance is destroyed. |

**Initialisation failures are sticky.** Fix the cause (set the environment variable, create the directory) and re-initialise or restart the component; a failed `on_init` does not retry by itself.

### 10.4 The exported C ABI

`CPPUX_EXPORT_COMPONENT(Class)` (cppux) defines the identity and lifecycle symbols: `cppux_plugin_abi` (identity plus the describe JSON), `cx_component_load`, `cx_component_init`, `cx_component_start`, `cx_component_stop`, `cx_available` and `cx_caps`. For every method the bridge file adds one export:

```cpp
// orders_abi.cpp
CPPUX_EXPORT_COMPONENT(Orders)
CPPUX_EXPORT_SYNC(init_schema)
CPPUX_EXPORT_SYNC(add_order)
CPPUX_EXPORT_SYNC(customer_summary)
```

producing `cx_init_schema`, `cx_add_order`, `cx_customer_summary` (and for `async: true` methods, `CPPUX_EXPORT_ASYNC`, same symbol name). The exact C signatures belong to the cppux SDK; in the test stand-in they are

```c
cx_pod cx_<method>(const cx_pod* args, size_t nargs);                                   // sync
void   cx_<method>(const cx_pod* args, size_t nargs, cx_callback cb, void* ctx);        // async
```

The generator does **not** also emit `CX_PLUGIN(...)`: that macro defines the same symbols as `CPPUX_EXPORT_COMPONENT`, so using both would produce duplicate definitions.

Method names `available`, `caps`, `component_load`, `component_init`, `component_start`, `component_stop` are therefore reserved.

### 10.5 Calling convention and results

- **Arguments** are positional, in the order of `params`. Each is converted with the accessor for its declared type.
- **Success** returns a string (transform output, or the JSON object of rows), a boolean (`update` methods, and transform methods whose signature returns `bool`) or a number (`-> number`).
- **Failure** returns a record `{ok: false, err: "<message>"}` (design rule R4 in cppux). For an `async` method the callback is invoked as `cb(ctx, null, "<message>")`.
- **Exceptions never cross the ABI.** Every method body runs in `try/catch`; anything thrown becomes a failure with `what()` as the message.
- **Async.** An `async: true` method is exported through the callback entry point and calls the callback exactly once (with the result and an empty error, or null and an error) before returning. The work itself runs on the calling thread; the callback form exists so hosts can treat the method uniformly with truly asynchronous plugins.
- **Unknown method name** (a host asking for something not in the table): `unsupported: <name>`.

### 10.6 `describe.json`

A machine-readable description for tooling (the in-library `describe_json` that cppux reports at load time is generated by the SDK from the method table; the host checks it against the declared signatures, so keep `signature` strings accurate). For example 05:

```json
{
  "abi": 1,
  "name": "orders",
  "version": "1.0.0",
  "kind": "service_component",
  "description": "",
  "subsystems": ["gencontainer", "universal_db"],
  "methods": {
    "init_schema": { "signature": "() -> bool", "async": false, "sources": [], "transform": null, "params": [] },
    "add_order": {
      "signature": "(string, number) -> bool", "async": false, "sources": [], "transform": null,
      "params": [ { "name": "customer", "type": "string" }, { "name": "total", "type": "number" } ]
    },
    "customer_summary": {
      "signature": "(string) -> string", "async": false, "sources": ["totals"], "transform": "summary",
      "params": [ { "name": "customer", "type": "string" } ]
    }
  }
}
```

### 10.7 What the generated code looks like

An `update` method (example 05's `add_order`) is nothing more than a statement built from quoted pieces:

```cpp
cppux::value Orders::add_order_impl(std::string p_customer, double p_total) {
  std::string sql;
  sql += std::string("INSERT INTO orders (customer, total) VALUES (");
  sql += sql_literal(gc::value(p_customer), false);
  sql += std::string(", ");
  sql += sql_literal(gc::value(p_total), false);
  sql += std::string(")");
  be_db->query(sql);
  return cppux::value(true);
}
```

The SQL text is split at generation time; only the values vary at run time, and each goes through `sql_literal`. A method with sources and a transform fetches each source into a map of rows and then emits the template as straight-line `out += …` statements with `emit_value(...)` around every tag.

---

## 11. Building and deploying

### 11.1 The generated build

`CMakeLists.txt` (abridged):

```cmake
cmake_minimum_required(VERSION 3.18)
project(orders VERSION 1.0.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)  set(CMAKE_CXX_STANDARD_REQUIRED ON)  set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# pass -DCPPUX_SOURCE_DIR=<gen_desktop>/cppux-package/cppux, or install cppux
if(CPPUX_SOURCE_DIR)
  add_subdirectory(${CPPUX_SOURCE_DIR} cppux EXCLUDE_FROM_ALL)
else()
  find_package(cppux REQUIRED)
endif()

add_library(orders SHARED orders.cpp orders_abi.cpp)
target_include_directories(orders PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(orders PRIVATE cppux::cppux)

# --- database client libraries (only the ones this component's backends use) ---
find_package(SQLite3 REQUIRED)                 # orders uses a sqlite backend
target_include_directories(orders PRIVATE ${SQLite3_INCLUDE_DIRS})
target_link_libraries(orders PRIVATE ${SQLite3_LIBRARIES})
target_compile_definitions(orders PRIVATE UDB_NO_POSTGRES)
target_compile_definitions(orders PRIVATE UDB_NO_MYSQL)
target_compile_definitions(orders PRIVATE UDB_NO_ODBC)

install(TARGETS orders LIBRARY DESTINATION lib/cppux ARCHIVE DESTINATION lib/cppux RUNTIME DESTINATION bin)
install(FILES describe.json DESTINATION lib/cppux)
```

**Database client libraries.** `universal_db.hpp` compiles each driver in only when its client header is visible *and* the `UDB_NO_<DRIVER>` macro is not defined. The generated CMake decides per backend family:

| Backend driver | CMake | If unused |
|---|---|---|
| `sqlite` | `find_package(SQLite3 REQUIRED)` + link | `UDB_NO_SQLITE` |
| `postgresql` | `find_package(PostgreSQL REQUIRED)`, links `PostgreSQL::PostgreSQL` | `UDB_NO_POSTGRES` |
| `mysql` / `mariadb` | `find_path(... mysql.h PATH_SUFFIXES mariadb mysql REQUIRED)` + `find_library(... mariadb mysqlclient REQUIRED)` | `UDB_NO_MYSQL` |
| `odbc`, `sqlserver`, `oracle`, `db2` | `find_package(ODBC REQUIRED)`, links `ODBC::ODBC` | `UDB_NO_ODBC` |

So a PostgreSQL component links only libpq and needs no SQLite, MySQL or ODBC on the build machine. If you compile a component by hand rather than through the generated CMake, pass the same `-DUDB_NO_…` flags (and link the libraries you kept), otherwise every driver whose headers are installed is compiled in and must be linked.

`build.sh` (non-MSVC):

```bash
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
CC=gcc CXX=g++ cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   "$@"
cmake --build build --parallel
```

Extra arguments you pass to the script are forwarded to the configure step; `--cppux-source` simply adds `-DCPPUX_SOURCE_DIR=…`. For MSVC `build.bat` uses the "Visual Studio 17 2022" generator and `cmake --build build --config <configuration>`.

### 11.2 Targets and platforms

| Target | Compiler | Notes |
|---|---|---|
| `linux` | `gcc`, `clang` | Developed and tested with GCC 13 on Ubuntu. |
| `macos` | `clang` | Same generated code; not exercised in this repository's CI. |
| `windows` | `msvc` (script: `build.bat`) or `gcc`/`clang` via MSYS2 (script: `build.sh`) | `/utf-8` is added for MSVC. Not exercised in this repository's CI. |

`--build` requires the **host** to match `build.target`; otherwise it stops with `cannot build a windows target on a linux host (no cross toolchain is configured)`. You can still generate for another target and build on that machine.

### 11.3 Output types

`shared` (default) produces a loadable library for the host. `static` is for linking the component into another binary. `cxb_vm` produces a CMake `MODULE` library for cppux's VM-style loader.

### 11.4 Deployment checklist

1. **Pin the toolchain** in `build.compiler` / `configuration` (usually `Release`).
2. **Set `${VAR}` inputs** — database paths, directories — through the host's environment, not in the definition.
3. **Use absolute paths** (or `${VAR}`) for backends and file sources that are not caller-supplied. Relative paths resolve against the host process's working directory.
4. **Create output directories** used by `file_output` before the first call, and make sure the process can write them (atomic writes also create a `*.tmp` file beside the target, so the **directory** must be writable, not just the file).
5. **Create the SQLite file's directory**; SQLite creates the file but not its folder.
6. **Run `init_schema`-style update methods on first start** (idempotent `CREATE TABLE IF NOT EXISTS`).
7. **Install** with `cmake --install build --prefix <prefix>` (library and `describe.json` go to `lib/cppux`).
8. **Health-check** with `probe()` / the first call; a not-ready component reports why in every response.
9. Keep one definition file per component under version control and regenerate in CI; treat generated folders as build artefacts.

### 11.5 Runtime characteristics

| Aspect | Behaviour |
|---|---|
| Threading | Not thread-safe. Serialise calls into one component instance. |
| Memory | A file source is read and parsed fully on every call; memory use is proportional to file size. |
| I/O | No caching; edit the file and the next call sees it. SQLite connections stay open. File-backend writes rewrite the whole file. |
| Logging | None built in; failures are returned to the caller, who should log them. |
| Time | `{{now}}` uses the system clock in UTC. |
| Locale | Number formatting is locale-independent. |

For large or hot data use SQLite, not a file source, and put a size limit on files in front of the host if they come from untrusted places.

### 11.6 Upgrades

Bump `metadata.version`, regenerate, rebuild, replace the library. The host sees the same exports as long as method names and signatures are unchanged; changing a method's name, parameter list or return type is an interface change — version it accordingly. Backend files written by older versions remain readable: file formats are plain text and SQLite schemas are yours.

---

## 12. Security and operational safety

### 12.1 What the design protects against

| Threat | Mitigation |
|---|---|
| SQL injection through a parameter | Statements are tokenised at generation time; run-time values are only ever inserted as quoted literals; one statement per call; NUL bytes and non-finite numbers rejected. |
| Path traversal through a path parameter | A placeholder embedded in a fixed path may not contain `/`, `\`, `:`, may not be `.` or `..` or empty, and may not contain NUL ([§12.3](#123-paths-and-the-filesystem)). |
| Template injection / data exfiltration | Templates are compiled and rendered in one pass; data is never re-scanned for tags. |
| Output injection (broken JSON, XSS-style HTML) | Values are escaped for the transform's `output_format`, context-aware for quotes. |
| Malicious documents | JSON ≤ 256 levels, XML ≤ 200, YAML ≤ 200 block / 100 flow levels; XML custom entities are never expanded; YAML anchors/aliases/tags are rejected; every parser reports errors instead of looping or crashing (12,000 mutated inputs run under sanitizers in the test suite). |
| Secrets in source | `${VAR}` and `env` sources are read at run time; `credentials_env` is ignored; nothing secret is written into generated files. |
| Half-written files | Writes go to a temporary file and are renamed into place. |
| Crashes crossing the ABI | Every call is wrapped in `try/catch`; failures are values. |

### 12.2 SQL and stored procedures

Treat every `:parameter` as hostile input — the design already does. On PostgreSQL and ODBC values are bound by the server API and never become SQL text; on MySQL/MariaDB they pass through the client library's charset-aware escaping. Procedure names are checked against a strict `schema.name` pattern before they enter the call text, and procedure arguments are bound like any other parameter. Things the generator deliberately will not do: concatenate a parameter into an identifier (table or column name), place a parameter inside a longer string literal, or run several statements. If you need a dynamic table name, create one method per table.

For enterprise databases, also: give the component's database account **only the rights it needs** (`SELECT` on the tables it reads, `EXECUTE` on the listed procedures, nothing else); enable TLS in the connection string (`sslmode=require`, `ssl_ca=…`, `Encrypt=yes`); keep credentials in the environment (`${PGPASSWORD}`); and remember that the component holds **one long-lived connection** with no automatic reconnect ([§7.4.1](#741-connection-strings)).

### 12.3 Paths and the filesystem

A `path_template` such as `{path}` or `{out_dir}/report.html` is filled from method parameters. The rule, applied per placeholder:

- A placeholder that is **the whole path**, or the **leading directory** (`{out_dir}/…`), may hold any non-empty value without NUL — it is *meant* to choose a location, including an absolute path.
- A placeholder **anywhere else** (`reports/{name}.csv`) must be a single path component: no `/`, `\`, `:`; not `.` or `..`.

The consequence to design around: **if a caller controls a whole-path or leading-directory parameter, it can point the component at any file the process can read (or write, for `file_output`).** If callers are not fully trusted, fix the location in the definition and only parameterise a safe tail:

```yaml
path_template: "/srv/exports/{name}.csv"      # {name} must be a single safe component
```

Other points: symbolic links are followed; relative paths depend on the host's working directory; `file_output` never creates directories; the temporary file `<target>.tmp` is created next to the target.

### 12.4 Resource limits

There are no built-in limits on file size, row count or output size (parsers bound only nesting depth). Whole files are held in memory. If inputs can be large or hostile, enforce limits in the host or in front of the files, and prefer SQLite for big data.

### 12.5 Concurrency and file integrity

Components are not thread-safe. Two **processes** writing the same file backend are last-writer-wins — each rewrite is atomic but based on the file as it was read at start-up for that instance (a file backend is loaded once at `on_init`; an external edit is not seen until re-initialisation). Use SQLite when more than one writer is possible.

### 12.6 Hardening checklist

- Fix file locations in the definition; parameterise only safe tails.
- Run the host (and so the component) as an unprivileged user with access to only the data directories.
- Provide secrets only through the environment.
- Put size limits on inputs; monitor `probe()`.
- Log the `err` string of every failure record at the caller.
- Keep generated output out of hand-edited trees; regenerate from the definition.

---

## 13. Errors and troubleshooting

### 13.1 Generation-time errors

All are printed as `Error: <message>` with exit status 1 and write nothing.

| Message (abridged) | Cause | Fix |
|---|---|---|
| `definition file not found` / `cannot read <file>: …` | Bad path or invalid YAML/UTF-8. | Check the path; validate the YAML. |
| `the definition must be a mapping` / `<x> must be a list` / `<x> must be a mapping` | Wrong YAML shape. | Fix the structure. |
| `metadata.name is required` / `metadata.version is required` | Missing keys. | Add them. |
| `metadata.kind must be one of […]` | Typo in `kind`. | Use one of the five kinds. |
| `<what> '<x>' must be an identifier…` / `…is a C++ keyword or reserved identifier` | A name with `-`, space, digit start, keyword, `__`. | Rename (e.g. `get_data`). |
| `duplicate <backend/source/…> '<x>'` | Same name twice in a list. | Rename. |
| `metadata.name '<x>' collides with a bundled header` | Name equals `gencontainer`, `mapdb_store`, … | Rename. |
| `build.compiler must be one of […]`, `build.target …` | Invalid enum. | Use a listed value. |
| `compiler 'msvc' requires target 'windows'` | Impossible combination (also from CLI overrides). | Fix target or compiler. |
| `backend '<b>' driver must be one of […]` | Unknown driver. | See [§5.4](#54-backends). |
| `backend '<b>' requires a uri` | Missing `uri` for a file/mapdb/server driver. | Add it. |
| `source '<s>' references unknown backend '<b>'` | Typo or missing backend. | Fix the name. |
| `sql source '<s>': mapdb has no SQL query engine` | SQL source on mapdb. | Use sqlite or a file driver. |
| `source '<s>': record applies only to ['json','jsonl','xml','yaml']` | `record:` on csv, ini, feeds… | Remove it. |
| `source '<s>' requires path_template` / `format` | Missing keys on a file source. | Add them. |
| `method '<m>' references unknown source '<s>'` / `unknown transform` | Typo. | Fix the name. |
| `method name '<m>' is reserved by cppux` | Method named `caps`, `available`, … | Rename. |
| `method '<m>' param '<p>' type must be one of […]` | Type other than string/integer/number/boolean. | Use a valid type. |
| `method '<m>' cannot be both async and update` | Invalid combination. | Make two methods. |
| `method '<m>': update cannot be combined with sources/transform` | Mixed read and update. | Split into two methods. |
| `method '<m>': the mapdb backend has no SQL engine and cannot execute updates` | Update on mapdb. | Use another backend. |
| `<what>: only one SQL statement is allowed` | `;`-separated statements. | One statement per method/source. |
| `<what>: a :param cannot sit inside a longer SQL string…` | `'%:q%'`. | `'%' \|\| :q \|\| '%'`. |
| `<what>: unterminated quote in SQL` | Unbalanced `'`, `"` or backtick. | Fix the SQL. |
| `<what>: nothing supplies :<p> (add a method param or a binding)` | Placeholder with no parameter. | Add a `params` entry or binding. |
| `<what>: '<kw>' is not supported by the <driver> driver (supported: …)` | `OR`, `LIKE`, `ORDER BY`… on a memory/file driver. | Use SQLite, or simplify. |
| `<what>: after '<op>' the <driver> driver needs a literal or :param…` | Column compared with a column/expression. | Compare with a literal or parameter. |
| `<what>: the <driver> driver runs only SELECT, INSERT, UPDATE and DELETE` | DDL on a memory/file driver. | Not needed — the file is the table. |
| `transform '<t>': invalid template tag '{{…}}'` | Tag with characters other than an identifier and one `.column`. | Fix the tag. |
| `…: unmatched {{/x}}` / `{{#x}} is never closed` | Unbalanced loop tags. | Balance them. |
| `…: {{#x}} is not a source` | Loop over a name that is not a source. | Loop over a source. |
| `…: nothing supplies {{x}}` | A tag naming no parameter, source or `now`. | Add the parameter/source or fix the typo. |
| `method '<m>' source '<s>': path needs {p} but no param supplies it` | Path placeholder without a parameter. | Add the parameter. |
| `…source '<s>' requires param '<p>'` | `required_params` not met. | Add the parameter. |
| `…source '<s>': add a method param named '<x>' to supply it` | `abi` source without its parameter. | Add it. |
| `file_output: no method using its transform has all the params its path needs` | Nothing could trigger the write. | Give a method the transform **and** every path parameter. |
| `…: bad format in '{{a|bogus}}': unknown format 'bogus'` | An unknown head or option in a format spec. | See the spec reference, [§8.6](#86-the-formatting-layer-valuespec). |
| `…: a format cannot be applied to all rows of '<s>'…` | `{{rows|spec}}` on a row source. | Format a column: `{{rows.col|spec}}`, or use `formats:`. |
| `…: a loop tag cannot have a format` | `{{#rows|spec}}`. | Put the spec on the value tags inside the loop. |
| `transform '<t>' formats: key '<k>' must be a column, parameter or source.column name` | Invalid key in `formats:`. | Use `col` or `source.col`. |
| `transform '<t>' formats['<k>']: bad format '<spec>': …` | Invalid default spec. | Fix the spec. |
| `source '<s>': stored procedures need an enterprise database backend (…), not 'sqlite'` | Procedure source/call on sqlite, memory, file or mapdb. | Use a postgresql, mysql/mariadb or ODBC backend. |
| `source '<s>': procedure '<p>' must be a plain name or schema.name …` | Quotes, spaces, `;` or other characters in the name. | Use letters, digits, `_`, `$` and dots only. |
| `source '<s>': kind must be one of ['function', 'procedure']` | Unknown `kind`. | Use one of them. |
| `source '<s>': 'kind' does not apply to <odbc driver>` | `kind:` on an ODBC backend. | Remove it. |
| `source '<s>': return_value is available through ODBC … only` | `return_value` on PostgreSQL or MySQL. | Use an OUT parameter or `kind: function`. |
| `source '<s>' arg '<a>' dir must be one of ['in', 'inout', 'out']` | Bad `dir`. | Fix it. |
| `method '<m>' source '<s>': arg '<a>' needs a method param named '<a>' …` | An `in` argument with no parameter, literal or env value. | Add the method param, set `param:`, or use `source: literal/env`. |
| `source '<s>': outputs_source '<n>' collides with another source` | Name already used. | Choose a unique name. |
| `method '<m>': call cannot be combined with async, sources, transform or update` | Mixed method kinds. | Use a separate method. |
| `bundled header X not found next to gen_data_component.py` | `src/` files separated. | Keep them together. |
| `cannot build a <t> target on a <h> host` | `--build` on a different OS. | Build on the target OS. |

### 13.2 Warnings

Printed to standard error; exit status unaffected.

| Warning | Meaning |
|---|---|
| `backend '<b>': credentials_env values are never written into the source…` | The key is ignored. |
| `source '<s>': sync '<mode>' is not implemented…` | WebTable sync is inert. |
| `the memory section has no effect until gc::container is implemented` | `memory:` is accepted but unused. |

### 13.3 Runtime failures

Returned as `{ok:false, err:"…"}` (or the async callback's error argument).

| `err` | Cause |
|---|---|
| `component is not initialized` | A call arrived before `on_init`. |
| *(init message)* e.g. `environment variable not set: ORDERS_DB`, `driver not available: mysql`, `sqlite connect failed: …`, parse errors for a file backend | `on_init` failed; this message is returned by every call until it is fixed. |
| `missing arguments` | Fewer arguments than parameters. |
| `unsupported: <name>` | Host called a name that is not in the method table. |
| `cannot open <path>` | A file source's file is missing or unreadable. |
| `<format>: line N: <what>` | Malformed document (`csv`, `json`, `jsonl`, `xml`, `yaml`, `ini`, `rss`, `atom`, `feed`). |
| `json: path 'a.b' not found at 'b'` | `record:` path does not exist. |
| `xml: no <x> elements found` | `record:` element name not present. |
| `webtable: <path>: line N: …` | Malformed WebTable file. |
| `environment variable not set: X` | An `env` source or binding, or a `${X}` in a `uri`. |
| `path parameter may not contain path separators: <v>` | A path part violated [§12.3](#123-paths-and-the-filesystem). |
| `invalid path value` | Empty or NUL-containing path value. |
| `NUL byte in SQL value` / `non-finite SQL number` | An unsafe bound value. |
| `sqlite query failed: …` / `sqlite prepare failed: …` | SQL error, constraint violation, missing table. |
| `sql: <what> (the memory/file drivers support only …)` | Unsupported SQL reached a memory/file driver at run time. |
| `cannot write <path>` | `file_output` or a file-backend write failed (missing directory, permissions). |
| `<method>: no sources, transform or update configured` | The method does nothing. |
| `format '<spec>': '<text>' is not a number` / `…is not a date or time` / `…a whole number is required, got a fraction` / `…a boolean is not a number` | A value the format spec cannot handle ([§8.6](#86-the-formatting-layer-valuespec)). |
| `driver not available: postgresql (built without libpq)` (and the MySQL / ODBC equivalents) | The component was built without that client library; rebuild with it installed ([§11.1](#111-the-generated-build)). |
| `postgresql connect failed: …` / `mysql connect failed: …` / `<odbc name> connect failed: …` | The server is unreachable or rejected the credentials; the message is the client library's, so it includes the reason. |
| `postgresql query failed: <message> [SQLSTATE xxxxx]` / `mysql query failed: …` / `odbc execute failed: …` | The server rejected a statement or a routine raised an error. |
| `procedure <name> returned N result set(s); result_set M was requested` | `result_set:` does not match what the procedure returns. |
| `invalid procedure name: <name>` | A procedure name failed the identifier check (only reachable by calling the driver directly; the generator rejects it first). |
| `postgresql: a return value is the function's result set…` / `mysql: stored procedures have no return value …` | `return_value` used where the database has no such concept. |
| `stod` | A `-> number` method rendered non-numeric text. |

### 13.4 Troubleshooting build and integration problems

| Symptom | Likely cause | Fix |
|---|---|---|
| `fatal error: cppux/abi/component.hpp: No such file` | cppux not found. | Install cppux or pass `--cppux-source`. |
| `static constexpr … Derived::kind_name … incomplete type` | Unpatched `component.hpp`. | Apply `patches/gen_desktop_component_hpp.patch` ([§2.3](#23-the-cppux-library)). |
| `fatal error: cppux/value.hpp` / `plugin_sdk.h` | The SDK headers are not in the cppux you have. | Use the runtime distribution that ships them. |
| `error: 'as_string' is not a member of 'cppux'` | Accessor names differ in your SDK. | Edit `TYPES` in `gen_data_component.py`. |
| `undefined reference to sqlite3_…` | SQLite found at compile time but not linked. | Install `libsqlite3-dev`; re-run CMake. |
| `sqlite3.h: No such file` while `driver: sqlite` is used | Development headers missing. | Install them (`find_package(SQLite3 REQUIRED)` will also stop CMake). |
| `fatal error: libpq-fe.h` / `mysql.h` / `sql.h: No such file` when the component uses that backend | Client development files missing. | Install `libpq-dev`, `libmariadb-dev` (or `libmysqlclient-dev`), `unixodbc-dev`. |
| `undefined reference to PQ…` / `mysql_…` / `SQL…` | A driver was compiled in but not linked (hand-built component). | Use the generated CMake, or add `-DUDB_NO_POSTGRES -DUDB_NO_MYSQL -DUDB_NO_ODBC` for the drivers you do not use and link the rest. |
| ODBC: `Data source name not found and no default driver specified` | The vendor driver is not installed or its name in `Driver={…}` is wrong. | Check `odbcinst -q -d` for the exact driver name. |
| A procedure call works in a SQL client but fails here | Quoted/odd procedure name, OUT parameters not declared, or `kind` wrong for PostgreSQL. | Declare every OUT/INOUT argument with `dir`/`type`; use `kind: procedure` for `CREATE PROCEDURE`, `function` for `CREATE FUNCTION`. |
| Every call returns the same `err` | `on_init` failed. | Read the message; fix the environment; restart. |
| Calls to a database worked, then all fail with a connection error | The server closed the idle connection (no automatic reconnect). | Restart/re-initialise the component; set keep-alive options in the connection string. |
| A format spec fails with `… is not a number` for `1,200.00` | The value contains separators or symbols. | Store plain numbers in the source (`1200.00`); the formatting layer adds the separators. |
| JSON output shows `"12.50"` (quoted) for `{{x|dec:2}}` | Formatted values are text. | Drop the format for a JSON number, or accept the string. |
| Compile error `expected identifier before 'int'` near `BOOL`/`NUM` in an SDK header | ODBC headers define macros such as `BOOL`; an SDK header uses the same names. | Rename in the SDK, or include the SDK header before `universal_db.hpp`. |
| `cannot open data/x.csv` although the file exists | Relative path vs. working directory. | Use an absolute path or a `${VAR}`. |
| JSON output has `123` where you wanted `"123"` | A text value that looks canonical was typed as a number ([§9.2](#92-lossless-typing)). | Quote the tag in the template: `"{{id}}"`. |
| Column missing from output | Column names are case-sensitive and may be flattened (`owner_name`). | Dump the source with `{{source}}` to see real names. |
| Template tag renders empty inside a loop | The name is not a column of that source. | Check spelling; `{{source}}` reveals the columns. |
| `Error: … is not supported by the csv driver` | SQL outside the subset. | Simplify, or use SQLite. |

A quick way to **see what a source returns**: add a method with only `sources: [ the_source ]` and no transform — it returns the rows as JSON.

---

## 14. Limitations and roadmap

These are the current limits, stated plainly so you can plan around them.

| Area | Limitation | Workaround |
|---|---|---|
| cppux SDK | `value.hpp`/`plugin_sdk.h` are not published in `gen_desktop`; value accessor names are unverified; `component.hpp` needs a patch. | Use the runtime distribution; apply the patch; adjust `TYPES` if names differ. |
| `gc::container` | `gencontainer.hpp` is declarations only; generated code uses just its value helpers. | None needed; `memory:` settings have no effect. |
| mapdb | Opened but no generated reads/writes. | Add code to the generated class, or use SQLite. |
| Enterprise databases | One long-lived connection per backend; no reconnect, pooling or transaction control; autocommit only. MySQL uses client-side escaping rather than server-side binding. | Restart on connection loss; put multi-statement transactions inside a stored procedure. |
| SQL Server / Oracle / Db2 | Reached through ODBC and **not tested against real servers**; `{? = call …}` return values unverified (psqlodbc does not support them); Oracle REF CURSOR results need the vendor driver's own syntax. | Run the ODBC example against your server; use OUT parameters instead of return codes where possible. |
| Procedures | Names are plain `schema.name`; DECIMAL/date results arrive as text; a procedure source runs once per method call; PostgreSQL `CALL` returns no result sets. | Wrap awkward routines; format with the formatting layer; use `kind: function` for PostgreSQL result sets. |
| Formatting | Output is text (quoted in JSON); no conditionals; month/day names are English; locale list is fixed; unit prefixes apply to any unit you name. | Format in the template or the caller when you need more. |
| WebTable `sync` | Accepted, not implemented; WebTable is read-only in components. | Use a file backend with another format for writes. |
| HTTP | No network fetching. | Fetch with the host or a scheduled job; point a file source at the result. |
| Templates | No conditionals, no "last item" test, no filters. | Filter/order in SQL; use `{{source}}` for JSON arrays. |
| Row order | Columns are alphabetical; SQL `SELECT` column order is not kept. | Name columns in the template. |
| File backends | Loaded once at `on_init`; whole file rewritten per change; single writer. | Use SQLite for concurrency/size. |
| SQL subset | `AND`-only `WHERE`, literals only. | Use SQLite. |
| YAML | No anchors/aliases/tags/multi-line flow or quoted scalars. | Expand them before reading. |
| Concurrency | Not thread-safe. | Serialise calls. |
| Platforms | CI exercises Linux; macOS/Windows generation is implemented but not CI-tested. | Build and run the suites on your platform. |
| Types | Argument type conversion is delegated to cppux accessors; no extra validation. | Validate in the host. |

---

## 15. Use cases and cookbook

Each recipe names its example, states the goal, shows the key parts and the real result.

### 15.1 A read-only JSON API over a CSV export (`02_sales_report`)

**Goal.** Operations drops a CSV nightly; a dashboard needs filtered JSON.

**Definition.** A `csv` backend + an SQL source with `WHERE units >= :min_units` + a `json` transform that embeds `{{sales}}`.

**Call and result.**

```text
report(10) → {"min_units": 10, "count": 2, "rows": [{"product":"Widget","region":"East","units":12},{"product":"Widget","region":"West","units":40}]}
```

**Notes.** The backend's file is loaded when the component starts; to see a new nightly file either restart the component or switch to a **file source** (`path_template: "{path}"`), which re-reads the file on every call but cannot filter with SQL. A common pairing is a file *source* for the data plus filtering in the caller. For a SQL-filtered view that always sees fresh data, import the CSV into SQLite as part of the nightly job.

### 15.2 A configuration service (`03_config_loader`)

**Goal.** Applications ask for settings stored in YAML (or INI/JSON/XML — change `format:`).

```text
describe("data/app.yaml") → db1.internal:5432 tls=true beta=false limits=[10,20]
describe("data/missing.yaml") → {ok:false, err:"cannot open data/missing.yaml"}
```

**Notes.** Nested keys flatten (`features.beta` → `features_beta`); lists come out as JSON text. Because the path is caller-supplied this is a whole-path placeholder — see [§12.3](#123-paths-and-the-filesystem); for untrusted callers fix the directory: `path_template: "/etc/app/{name}.yaml"`.

### 15.3 A news/headline reader (`04_feed_headlines`)

**Goal.** Show the latest headlines from a downloaded RSS or Atom file.

```text
headlines("data/news.rss") →
2 headlines
2025-06-10T02:00:00Z  Launch day & what's next  <https://example.com/launch>  [product, news]
2025-09-01T10:30:00Z  Maintenance window  <https://example.com/maint>  []
```

**Notes.** `format: feed` handles both RSS and Atom, so the same component works for any feed file. Dates are normalised to UTC, which makes them sortable text. A scheduled job downloads the feed (the component does no HTTP); to publish the headlines as HTML change `output_format` to `html` and use `<li>` lines in the loop.

### 15.4 A small service on SQLite (`05_orders_sqlite`)

**Goal.** Record orders and report per-customer totals, safely.

```text
init_schema()                         → true
add_order("Ann", 10.5)                → true
add_order("Ann", 5)                   → true
add_order("x'; DROP TABLE orders; --", 1) → true        (stored as an ordinary name)
customer_summary("Ann")               → Ann: 2 orders, 15.5 total
customer_summary("nobody")            → nobody: 0 orders, 0 total
customer_summary("x'; DROP TABLE orders; --") → x'; DROP TABLE orders; --: 1 orders, 1 total
```

**Notes.** Start the host with `ORDERS_DB=/var/lib/orders/orders.db`. Constraint violations come back as failures (`sqlite query failed: NOT NULL constraint failed: orders.customer`). `COALESCE(SUM(total), 0)` avoids a null total for customers with no rows. Add methods for more queries rather than building SQL from strings.

### 15.5 A flat file as a writable table (`06_users_crud`)

**Goal.** Tiny admin tool that edits a CSV of users — no database.

```text
adults(30)             → 1:Ann(34) 3:Cy(41)
add_user(4, "Di", 19)  → true
rename_user(2, "Rob")  → true
remove_user(3)         → true
adults(0)              → 1:Ann(34) 2:Rob(28) 4:Di(19)
```

The file afterwards is exactly:

```csv
id,name,age
1,Ann,34
2,Rob,28
4,Di,19
```

**Notes.** Column order is preserved; values needing quotes get them; each write is atomic. Suitable for up to a few thousand rows and a single writer ([§12.5](#125-concurrency-and-file-integrity)). Switch the backend to `json`, `yaml`, `xml` or `ini` and the same four methods keep working — only the file format changes.

### 15.6 Publishing a report file on a schedule (`07_html_report_file`)

**Goal.** A nightly job renders an HTML report into a web folder.

```yaml
publish:
  abi:
    methods:
      - name: publish_report
        signature: "(string, string) -> bool"
        params: [ { name: out_dir, type: string }, { name: title, type: string } ]
        sources: [ sales ]
        transform: page
  file_output:
    path_template: "{out_dir}/report.html"
    transform: page
```

`publish_report("/srv/www/reports", "Sales <Q3>")` returns `true` and writes `/srv/www/reports/report.html`, with the title escaped (`Sales &lt;Q3&gt;`), `5 rows, generated 2025-…Z`, and one `<tr>` per row. A reader never sees a half-written page because the file is replaced atomically.

**Notes.** The directory must exist. To get the rendered text back as well as the file, declare the return type `string` instead of `bool`.

### 15.7 Extracting records from an API response and an event log (`10_api_json_records`)

```text
items()  → {"items": [{"id":101,"name":"Alpha","owner_name":"Ann","tags":"[\"a\",\"b\"]"},{"id":102,"name":"Beta","owner_name":"Bob","tags":"[]"}]}
errors() → {"level":"info","msg":"started"}{"level":"error","msg":"disk \"sda\" full"}
```

`record: data.items` selects the array inside the envelope; nested `owner.name` flattens to `owner_name`; arrays survive as JSON text. The JSON Lines source shows the escaping: the embedded quotes in `disk "sda" full` are escaped because the tag sits inside quotes in a `json` transform. (The `errors` loop deliberately emits no commas — for a valid JSON *array* use `{{events}}` instead of a hand-written loop.)

### 15.8 Converting between formats (`13_xml_to_csv`)

```yaml
sources:    [ { name: stock, type: file, format: xml, path_template: "{path}", record: item } ]
transforms: [ { name: as_csv, output_format: csv, template: "{{stock}}" } ]
```

`convert("data/inventory.xml")` →

```csv
name,qty,sku
Bolt,120,A-1
Nut,0075,A-2
```

The XML attribute `sku` became a column, and `0075` kept its leading zeros. Replace `output_format` with `json`, `yaml`, `xml` or `html` for the other conversions, and `format:` to change the input.

### 15.9 A status endpoint combining several sources (`14_status_endpoint`)

```text
status() → {"site": "Acme", "stage": "prod", "sales_rows": 5, "first_region": "East"}
```

with `DEPLOY_ENV=prod` in the environment. A literal, an environment variable and a file feed one template; every tag is escaped for JSON.

### 15.10 A typed text table (`09_webtable_catalog`)

```text
listing() →
P-100=Desk lamp @ 24.90
P-200=Standing desk | 140cm @ 399
```

WebTable is the format to choose when people edit the file by hand: it has typed columns, a configurable separator and quoting for awkward values ([Appendix B](#appendix-b--webtable-file-format)).

### 15.11 Async method (`08_async_lookup`)

`lookup("X-42")` delivers `X-42 is served from EU` through the callback. Use `async: true` when the host schedules your component like other asynchronous plugins; the generated code completes the callback before returning.

### 15.12 A formatted finance report (`15_formatting`)

**Goal.** Turn a plain ledger CSV into a statement a finance team can read, without touching the data.

The transform declares **only the formats** and writes `{{ledger}}`:

```yaml
transforms:
  - name: ledger_csv
    output_format: csv
    formats: { date: "date:%d/%m/%Y", amount: "cur:USD:acct:group", qty: "int" }
    template: "{{ledger}}"
```

Input (`data/ledger.csv`): `2025-01-15,Software licences,-1234.5,3` … `2025-03-31,Hardware,-0.005,1200`. Result:

```csv
account,amount,date,qty
Software licences,"($1,234.50)",15/01/2025,3
Consulting,"$98,000.00",01/02/2025,1
Hardware,($0.01),31/03/2025,"1,200"
```

Negative amounts are in parentheses, thousands are grouped, dates are re-written, and `-0.005` rounds away from zero to `($0.01)`. Add `:even` to the spec for banker's rounding, `eu` for European separators, or `cur:EUR:suffix` for `1.234,50 €` style.

### 15.13 An operations summary with units (`15_formatting`, `summary` method)

**Goal.** Show machine measurements in human units.

```text
Mass:       2.75 mg          ← {{mass|measure:g}}           0.00275 g
Clock:      2.40 GHz         ← {{hz|measure:Hz:2}}          2400000000
Disk:       5.0 GB (4.7 GiB) ← {{disk|bytes:1}} / {{disk|bytes:1:iec}}
Avogadro:   6.022e+23        ← {{avogadro|sci:3}}           eng: 602.21e+21
Uptime:     1d 1h 1m 1s      ← {{uptime|dur:days}}          90061 s
```

Choose `si` (1000) or `iec`/`jedec` (1024) deliberately for sizes: storage vendors quote decimal gigabytes, operating systems often show binary ones.

### 15.14 A PostgreSQL service with functions and procedures (`16_enterprise_postgres`)

**Goal.** Expose an ERP's accounts without writing a driver: a bound query, a set-returning function, a procedure with an INOUT parameter and a function with an OUT parameter.

```text
find("Ann")                                  → [{"balance":"1200.50","id":1,"owner":"Ann"}]
find("O'Neil; DROP TABLE accounts;--")        → [{"balance":"0.00","id":3,"owner":"O'Neil; DROP TABLE accounts;--"}]   (an ordinary name; the table is intact)
find("nobody")                               → []
rich_accounts(50)                            → 1:Ann:$1,200.50 2:Bob:$75.00          ← list_accounts(50), balances formatted as money
adjust(1, -200.5)                            → {"new_balance":1000}                  ← CALL adjust_balance(1, -200.5, INOUT new_balance)
add(2, 3)                                    → {"total":5}                           ← SELECT * FROM add_numbers(2, 3)  (OUT total)
```

The connection string comes from the environment (`uri: "${UDB_TEST_PG}"` in the example; in production `host=… dbname=… user=… password=${PGPASSWORD} sslmode=require`). `balance` is a `numeric`, so it arrives as exact text and `cur:USD:group` formats it without a floating-point round trip.

### 15.15 MariaDB/MySQL procedures with OUT values and several result sets (`17_enterprise_mariadb`)

```text
acct_owner(1)           → Ann 1200.5                  ← get_account(IN p_id); {{acct.balance|dec:1}}
second_set()            → x/2                         ← two_sets() returns two result sets; result_set: 2
adjust_report(1, 75)    → 1.275,50 €                  ← adjust_balance(IN, IN, OUT new_balance); {{adj_out.new_balance|cur:EUR:eu:suffix:group}}
touch(2, "it's \ ok")   → true                        ← a procedure called only for its side effect (quotes and backslashes arrive intact)
```

`outputs_source: adj_out` is what makes the OUT value available as a source: the method lists `adj_out`, and the generator runs `adjust_balance` once to fill it. `result_set: 0` says no rows are wanted from the call.

### 15.16 SQL Server and Oracle through ODBC (`18_enterprise_odbc`)

```yaml
backends:
  - { name: mssql, driver: sqlserver, uri: "Driver={ODBC Driver 18 for SQL Server};Server=${MSSQL_HOST};Database=erp;UID=${MSSQL_USER};PWD=${MSSQL_PASSWORD};Encrypt=yes" }
  - { name: ora,   driver: oracle,    uri: "Driver={Oracle 19 ODBC driver};DBQ=//${ORA_HOST}:1521/ERP;UID=${ORA_USER};PWD=${ORA_PASSWORD}" }
sources:
  - name: invoice                       # {? = call dbo.usp_get_invoice(?, ?)}
    type: procedure
    backend: mssql
    procedure: dbo.usp_get_invoice
    return_value: true                  # the procedure's RETURN code
    outputs_source: invoice_status      # columns: return_value, status
    args:
      - { name: invoice_id, param: id }
      - { name: status, dir: out, type: string, size: 32 }
```

The definition generates and compiles (it is part of the test suite), and the ODBC calling code is exercised against two real ODBC drivers — but **no SQL Server or Oracle server was available**, so test this example against yours first ([§7.4.4](#744-what-has-been-verified)). The ODBC driver's exact name in `Driver={…}` must match `odbcinst -q -d` on the host.

### 15.17 People with address components and map hyperlinks (`19_people_maps`)

**Goal.** Turn contact records — name, e-mail, an address split into components, GPS coordinates — into HTML cards with the coordinates in three notations and hyperlinks into a mapping service.

The input is an ordinary YAML file (`data/people.yaml`); nested keys flatten to `address_city`, `location_lat`, …:

```yaml
- id: 1003
  given_name: Hedy
  family_name: Lamarr
  email: hedy@example.org
  address: { street: "Bennelong Point", city: Sydney, postal_code: "2000", country: Australia }
  location: { lat: -33.85678, lon: 151.21526 }
```

The definition reaches the file two ways: as a **file source** (all records) and as a **`yaml` backend** queried with SQL (one record by id), then formats everything in the template:

```yaml
backends:
  - { name: people_db, driver: yaml, uri: "data/people.yaml" }
sources:
  - { name: people, type: file, format: yaml, path_template: "data/people.yaml" }
  - { name: p, type: sql, backend: people_db, sql: "SELECT * FROM people WHERE id = :id" }
transforms:
  - name: card
    output_format: html
    template: |
      <h2>{{p.family_name}}, {{p.given_name}}</h2>
      <address>{{p.address_street}}<br>{{p.address_postal_code}} {{p.address_city}}<br>{{p.address_country}}</address>
      <p>GPS {{p.location_lat|geo:lat:dms}}, {{p.location_lon|geo:lon:dms}}<br>
      decimal {{p.location_lat|dec:5}}, {{p.location_lon|dec:5}}<br>
      degrees-minutes {{p.location_lat|geo:lat:dm}}, {{p.location_lon|geo:lon:dm}}</p>
      <a href="https://www.openstreetmap.org/?mlat={{p.location_lat}}&amp;mlon={{p.location_lon}}#map=17/{{p.location_lat}}/{{p.location_lon}}">Open in OpenStreetMap</a>
      | <a href="https://www.openstreetmap.org/search?query={{p.address_street|url}}%2C%20{{p.address_postal_code|url}}%20{{p.address_city|url}}%2C%20{{p.address_country|url}}">Search the address</a>
      | <a href="https://www.google.com/maps/search/?api=1&amp;query={{p.location_lat}}%2C{{p.location_lon}}">Google Maps</a>
```

`card(1004)` returns (the Tokyo record, whose street contains a comma and spaces):

```html
<div class="person" id="p1004">
<h2>Tanaka, Seiki</h2>
<p><a href="mailto:seiki@example.org">seiki@example.org</a></p>
<address>1 Chome-1-2 Oshiage, Sumida City<br>131-0045 Tokyo<br>Japan</address>
<p>GPS 35°42′36.2″ N, 139°48′38.6″ E<br>
decimal 35.71006, 139.81071<br>
degrees-minutes 35°42.604′ N, 139°48.643′ E</p>
<p><a href="https://www.openstreetmap.org/?mlat=35.71006&amp;mlon=139.81071#map=17/35.71006/139.81071">Open in OpenStreetMap</a>
| <a href="https://www.openstreetmap.org/search?query=1%20Chome-1-2%20Oshiage%2C%20Sumida%20City%2C%20131-0045%20Tokyo%2C%20Japan">Search the address</a>
| <a href="https://www.google.com/maps/search/?api=1&amp;query=35.71006%2C139.81071">Google Maps</a></p>
</div>
```

The same file shows the southern and western hemispheres (`-33.85678` → `33.85678° S`, `-73.98566` → `73.98566° W`) in the `directory` method, which loops over all four people:

```text
4 people
Lovelace | 48.85837° N, 2.29448° E | Paris
Hopper | 40.74844° N, 73.98566° W | New York
Lamarr | 33.85678° S, 151.21526° E | Sydney
Tanaka | 35.71006° N, 139.81071° E | Tokyo
```

and `directory_links` renders each person as a hyperlink to their map position (`<li><a href="…?mlat=48.85837&amp;mlon=2.29448#map=15/…">Lovelace, Ada</a> &ndash; Paris (48.85837° N, 2.29448° E)</li>`).

**Notes.** There are two kinds of link here. The *coordinate* link needs no encoding (numbers are safe in a URL); the *address-search* link needs `|url` because street names contain spaces, commas and non-ASCII letters. To link to another mapping service, change only the URL text in the template. The coordinates in this sample are approximate positions of well-known landmarks used as example office locations.

### 15.18 YAML records formatted as money and as scientific numbers (`20_yaml_records_formatting`)

**Goal.** Keep raw numbers in YAML records and decide presentation in the definition.

*Currency.* One record per purchase, the cost recorded in four currencies (nested keys flatten to `cost_usd`, `cost_eur`, …):

```yaml
- item: Mass spectrometer service
  ordered: "2025-03-05"
  qty: 1
  tax_rate: 0.0825
  cost: { usd: 48250.5, eur: 44320.125, jpy: 7234680, kwd: 14852.3333 }
```

The transform gives each column its own default format and writes only `{{purchases}}`:

```yaml
transforms:
  - name: purchases_csv
    output_format: csv
    formats:
      cost_usd: "cur:USD:group"
      cost_eur: "cur:EUR:eu:suffix:group"
      cost_jpy: "cur:JPY:group"
      cost_kwd: "cur:KWD:group"
      tax_rate: "pct:2"
      qty:      "int"
      ordered:  "date:%d %b %Y"
    template: "{{purchases}}"
```

Result (each currency uses its own symbol, placement and number of decimals; the values containing commas are quoted by the CSV escaping):

```csv
cost_eur,cost_jpy,cost_kwd,cost_usd,item,ordered,qty,tax_rate
"44.320,13 €","¥7,234,680","KWD 14,852.333","$48,250.50",Mass spectrometer service,05 Mar 2025,1,8.25%
"-250,00 €","¥312,001",KWD 0.000,"$2,000.00",Cryostat liquid helium (100 L),17 Apr 2025,4,8.25%
"1.234.567,89 €",¥1,KWD 1.235,$0.01,Laser diode module (532 nm),30 May 2025,12,20.00%
```

Note the rounding on exact digits: `44320.125` → `44.320,13 €`, `1999.995` → `$2,000.00`, `312000.5` → `¥312,001`, `0.005` → `$0.01`, `1.2345` → `KWD 1.235` (three decimals for the Kuwaiti dinar, none for the yen).

*Scientific numbers.* Constants stored as plain YAML numbers (`value: 6.02214076e23`) are shown twice per line, in scientific and in engineering notation:

```yaml
template: |
  {{#constants}}
  {{name}} ({{symbol}}): {{value|sci:4}} = {{value|eng:3}}
  {{/constants}}
```

```text
Avogadro constant (N_A): 6.0221e+23 = 602.214e+21
Planck constant (h): 6.6261e-34 = 662.607e-36
Speed of light in vacuum (c): 2.9979e+08 = 299.792e+06
Elementary charge (e): 1.6022e-19 = 160.218e-21
Boltzmann constant (k_B): 1.3806e-23 = 13.806e-24
Newtonian constant of gravitation (G): 6.6743e-11 = 66.743e-12
```

*SI measurements.* Frequencies in hertz (`hz: 93.5e6`, `hz: 9192631770`) with `{{hz|measure:Hz}}`:

```text
Mains electricity (EU): 50 Hz
FM radio station: 93.5 MHz
Wi-Fi 2.4 GHz band: 2.4 GHz
Caesium-133 hyperfine line: 9.19 GHz
Green light: 545 THz
```

**Notes.** A format spec is fixed text, so one column has one currency; record several currencies as several columns, as here. Quote values that must stay text (`ordered: "2025-03-05"`); plain YAML numbers keep full precision from the shortest decimal text, so `1999.995` really rounds to `2,000.00`.

### 15.19 Patterns and anti-patterns

| Do | Don't |
|---|---|
| One method per question the caller asks. | One mega-method with many optional parameters. |
| Filter, sort and aggregate in SQL. | Try to compute in the template (it can't). |
| Use `{{source}}` for JSON arrays, loops for line-oriented text. | Build JSON arrays with a loop (no comma control). |
| Fix directories in the definition; parameterise the tail. | Let untrusted callers choose whole paths. |
| Keep secrets in `${VAR}`/`env`. | Put passwords in the YAML. |
| Use SQLite when data grows or has several writers. | Use a CSV backend as a database. |
| Test the definition (below) before deploying. | Edit generated C++ by hand. |

---

## 16. Testing and contributing

### 16.1 Running the suites

```bash
bash tests/run_all.sh                    # everything
python3 tests/test_gen.py --shard 0/3    # a third of the generator suite (also 1/3, 2/3)
UDB_ENTERPRISE=1 bash tests/run_all.sh   # also the live PostgreSQL / MariaDB suites
python3 tests/test_examples.py 05 14     # only examples whose name starts with 05 or 14
python3 tests/test_examples.py --show    # also print every call and its output
```

| Suite | What it proves |
|---|---|
| `test_ee.cpp` (164) | Each parser and writer: well-formed, malformed and edge inputs; round trips; type rules; depth limits; a 12,000-case mutation fuzz (no crashes, no hangs). Built with ASan + UBSan. |
| `test_udb.cpp` (92) | Every file driver reads, writes, updates and deletes; CSV order and quoting preserved; reading never rewrites; the former data-loss cases; the SQL subset; SQLite errors and blobs. |
| `test_wt.cpp` (28) | WebTable loading, lossless save, separators, quoting, multi-line values, fuzzy matching, every error. |
| `test_vf.cpp` (327) | The formatting layer: every spec family with hand-computed expected outputs (rounding modes, locales, currencies, SI prefixes, byte units, GPS coordinates, URL encoding, calendar arithmetic, time zones, durations, errors) and the shared valid/invalid spec table. |
| `test_gen.py` (196) | The generator end to end: it generates components, compiles them, **calls the exported ABI** and compares results; format-spec validator parity with the C++ parser; 33 definitions that must be rejected with a clean message. |
| `test_examples.py` (75) | Every file in `examples/` is generated, compiled and (where it has calls) executed; outputs, written files and the CSV write-back are asserted. |
| `enterprise/run.sh` → `test_enterprise.cpp` (83) | **Live servers.** The PostgreSQL, MySQL/MariaDB and ODBC drivers against real PostgreSQL 16 and MariaDB 10.11: bound parameters, injection attempts, NULLs, Unicode, functions, procedures with OUT/INOUT, several result sets, raised errors, unreachable servers. Run under ASan/UBSan. |
| `enterprise/component.sh` → `test_component.py` (9) | Generated enterprise components are **built with their own CMake**, loaded with `dlopen` and called against the live servers. |

The first six run anywhere with g++, Python and SQLite. The two enterprise suites start PostgreSQL and MariaDB themselves (`tests/enterprise/servers.sh`) and need `postgresql`, `mariadb-server`, `libpq-dev`, `libmariadb-dev`, `unixodbc-dev`, `odbc-postgresql` and `odbc-mariadb`; run everything with `UDB_ENTERPRISE=1 bash tests/run_all.sh` or each with `bash tests/enterprise/run.sh` / `component.sh`.

The generator and example suites need the cppux SDK headers; they use the stand-in in `tests/sdk_standin/` unless you set `SDK=<dir containing cppux/>`.

### 16.2 Testing your own definition

Copy the pattern in `tests/test_examples.py`: add the YAML to `examples/` (and data to `examples/data/`), add an entry to `CALLS` with the method, arguments and **expected output** you have reasoned out, and run `python3 tests/test_examples.py <prefix>`. A definition with no `CALLS` entry is still generated and compiled.

### 16.3 Contributing

1. Keep the generator strict: if a configuration cannot work, make it an error with a message that names the method/source and the fix.
2. Every behaviour change needs a test, and every bug fix needs a regression test that fails without the fix.
3. C++ must build warning-free with `-Wall -Wextra` under `-fsanitize=address,undefined`.
4. Update this manual and `CHANGELOG.md` with the change.

---

## Appendix A — Header API reference

### A.1 `entity.editor.hpp` (`namespace entityeditor`)

```cpp
using Value = std::variant<std::monostate, bool, long long, double, std::string>;
using Row   = std::unordered_map<std::string, Value>;
struct ParseError : std::runtime_error {};

// dispatch
std::vector<Row> parse_as(const std::string& format, const std::string& text);   // csv tsv json jsonl xml yaml ini rss atom feed (+aliases)
std::vector<Row> load_file(const std::string& path);                             // by extension; throws ParseError
bool             save_file(const std::string& path, const std::vector<Row>&);    // atomic; false if unwritable/unknown ext
std::string      write_as(const std::string& format, const std::vector<Row>&, const std::vector<std::string>* column_order = nullptr);
std::string      read_text(const std::string& path);                             // throws ParseError("cannot open …")
bool             write_file_atomic(const std::string& path, const std::string& body);
std::string      format_of(const std::string& name_or_ext);                      // normalises yml→yaml, ndjson→jsonl, rdf→rss

// parsers (all throw ParseError with a line number on malformed input)
struct CsvOptions { char delim=','; bool header=true; bool detect_types=true; char quote='"'; bool trim=true; bool lossless=false; };
std::vector<Row> parse_csv (const std::string&, const CsvOptions& = {});
std::vector<Row> parse_tsv (const std::string&);
struct TreeOptions { std::string path; std::string sep = "_"; };                 // path: dotted record selector
std::vector<Row> parse_json (const std::string&, const TreeOptions& = {});
std::vector<Row> parse_jsonl(const std::string&, const TreeOptions& = {});
std::vector<Row> parse_yaml (const std::string&, const TreeOptions& = {});
struct XmlOptions { std::string record; std::string sep = "_"; };
std::vector<Row> parse_xml  (const std::string&, const XmlOptions& = {});        // recognises feeds
std::vector<Row> parse_ini  (const std::string&);
std::vector<Row> parse_rss  (const std::string&);
std::vector<Row> parse_atom (const std::string&);
std::vector<Row> parse_feed (const std::string&);                                // rss or atom by root element

// writers
std::string write_csv(const std::vector<Row>&, const CsvOptions& = {}, const std::vector<std::string>* order = nullptr);
std::string write_json, write_jsonl, write_xml, write_yaml, write_ini, write_rss, write_atom;   // (const std::vector<Row>&)

// helpers
Value detect(const std::string&);            // null / bool / canonical number / text
Value detect_lossless(const std::string&);   // only if it renders back identically
std::string value_to_string(const Value&);   // shortest round-trip doubles
bool date_to_iso(const std::string& rfc822_or_iso8601, std::string& out_utc_iso);
std::vector<std::string> csv_header(const std::string& text, const CsvOptions& = {});
```

### A.2 `universal_db.hpp` (`namespace udb`)

```cpp
using Value = std::variant<std::monostate, int, long long, double, std::string, bool, std::vector<std::uint8_t>>;
using Row   = std::unordered_map<std::string, Value>;
class database_exception : public std::runtime_error {};   // class driver_not_available : database_exception

class RecordStream { virtual bool next(Row&) = 0; virtual void reset(); virtual size_t size_hint() const; };

class IDatabaseDriver {   // implemented by MemoryDriver, FileDriver, SqliteDriver, MySql/Postgres/Oracle placeholders
  void connect(const std::string& conn);  void disconnect();  bool is_connected() const;  std::string kind() const;
  void create_table(const std::string&, const std::vector<std::pair<std::string,std::string>>& cols);
  void drop_table(const std::string&);
  void insert(const std::string& table, const Row&);  void insert_batch(const std::string&, const std::vector<Row>&);
  void update(const std::string& table, const Row& set, const std::string& where);   // where: "col op value [AND …]" or "" for all rows
  void remove(const std::string& table, const std::string& where);
  std::unique_ptr<RecordStream> query(const std::string& sql);
  std::unique_ptr<RecordStream> scan_table(const std::string& table);
  std::vector<std::string> list_tables();
  // bound parameters: parts[0] v[0] parts[1] ... parts[n]; enterprise drivers bind (PostgreSQL $n, ODBC ?) or escape (MySQL)
  std::unique_ptr<RecordStream> query_bound(const std::vector<std::string>& parts, const std::vector<Value>& values);
  ProcResult call_procedure(const std::string& name, std::vector<ProcArg>& args, const ProcOptions&);   // enterprise drivers only
};
struct ProcArg     { enum Dir { In, Out, InOut } dir; std::string name; Value value; std::string type /*string|integer|number|boolean*/; int size; };
struct ProcOptions { std::string kind /*function|procedure|""*/; bool want_return; };
struct ProcResult  { std::vector<std::vector<Row>> sets; Row outputs /* OUT/INOUT values and "return_value" */; };
std::string sql_quote(const Value&, bool backslash);   // literal text for a value

std::unique_ptr<IDatabaseDriver> make_driver(const std::string& type);   // memory sqlite csv tsv json jsonl xml yaml ini rss atom
                                                                          // postgresql|postgres|pgsql  mysql|mariadb  odbc|sqlserver|mssql|oracle|db2

class UniversalDatabase {
  UniversalDatabase(const std::string& driver, const std::string& connection);   // connects immediately
  void attach_database(const std::string& alias, const std::string& driver, const std::string& connection);
  IDatabaseDriver& driver(const std::string& alias = "");
  void insert(const std::string& table, const Row&);  void insert_batch(…);
  std::unique_ptr<RecordStream> query(const std::string& sql);
};

namespace simple { /* the SELECT/INSERT/UPDATE/DELETE parser used by MemoryDriver and FileDriver: Parser, Stmt, Cond, matches() */ }
```

`FileDriver` additionally offers `set_delimiter(const std::string&)` for CSV. Writes through `insert`/`update`/`remove`/`query` re-save the file atomically and **restore the in-memory rows if saving fails**.

### A.3 `web_table_system.hpp` (`namespace webtable`)

```cpp
class Table {
  const std::string& name() const;  std::size_t count() const;  const std::string& path() const;
  bool load_file(const std::string& path);          // false: cannot open; throws std::runtime_error with line number if malformed
  bool save_file();                                  // atomic; keeps Table/Separator/comments; false if unwritable
  void iterate(const std::function<void(Record&)>&);
  std::string exact_match(const std::string& column, const std::string& text);   // value → key id, "" if none
  std::string fuzzy_match(const std::string& column, const std::string& text);   // Levenshtein ≤ max(1, len/3), ties alphabetical
  bool has_key_value(const std::string&);
  void add_relationship(const Relationship&);  void process_relationships(TableManager&);
};
struct Record { std::vector<Field*> fields; Field* get(const std::string& name); };
struct Field  { std::string name, textValue; /* TextField IntegerField UnsignedField DecimalField DateField TimeField PictureField */ };
class TableManager { void add(Table*); Table* get(const std::string& name); };
```

### A.4 `value_format.hpp` (`namespace vf`)

```cpp
using Value = std::variant<std::monostate, bool, long long, double, std::string>;
struct format_error : std::runtime_error {};

Spec        parse(const std::string& spec);                 // throws format_error on an invalid spec
std::string apply(const Spec&, const Value&);               // throws format_error if the value cannot be formatted
std::string format(const std::string& spec, const Value&);  // parse + apply

// exact-decimal helpers used by the engine (usable on their own)
struct Decimal { bool neg; std::string ip, fp; };
bool    parse_decimal(const std::string&, Decimal&);        // exact: "-00012.50e2" -> -1250
Decimal from_double(double);                                // shortest round-trip digits
void    round_to(Decimal&, int places, Round);              // Nearest | Even | Up | Down | Trunc
long long days_from_civil(long long y, unsigned m, unsigned d);   // calendar arithmetic, no time-zone database needed (UTC)
```

The generator copies this header into every component; `{{value|spec}}` compiles to `vf::parse` (once, as a function-local static) and `vf::apply`.

### A.5 `udb_enterprise.hpp`

Included by `universal_db.hpp`; defines `PostgresDriver` (libpq), `MySqlDriver` (MySQL/MariaDB C client) and `OdbcDriver` (ODBC 3), each compiled in only when its client header is found. Not for direct inclusion. Compile a driver out with `-DUDB_NO_POSTGRES`, `-DUDB_NO_MYSQL`, `-DUDB_NO_ODBC` (and `-DUDB_NO_SQLITE` for SQLite).

---

## Appendix B — WebTable file format

```text
# comments before the data section are kept when the file is saved
Table Catalog
Separator |
Columns
sku Text Key
name Text
price Decimal Precision=2
***
P-100|Desk lamp|24.90
P-200|"Standing desk | 140cm"|399
```

| Element | Rules |
|---|---|
| `Table <name>` | Optional table name. |
| `Separator <text>` | Field separator, default `,`. `\t` means tab. Non-empty, no quote or line-break characters. Any length. |
| `Columns` | Starts the column list: one `name Type [options]` per line. |
| Types | `Text`, `Integer`, `Unsigned`, `Decimal`, `Date`, `Time`, `Picture` (case-insensitive). Unknown types are an error. |
| Options | `Key` (the key column used for lookups and relationships), `Width=n`, `Precision=n`, `Rounding=text`. Unknown options are an error. Duplicate column names are an error. |
| `***` | Ends the columns and starts the data. Needs at least one column. |
| Data lines | One record per line, fields joined by the separator. The number of fields must equal the number of columns. Lines starting `#` are comments (dropped on save). |
| Quoting | A field starting with `"` is quoted: it may contain the separator and line breaks; `""` is a quote. A quote in the middle of a field is literal (`5" pipe`). Fields are never trimmed unless unquoted lines are edited by hand; leading/trailing spaces are preserved. |
| Validation | `Integer` must be `[+-]digits`, `Unsigned` digits only, `Decimal` any number; empty values are allowed. |
| Saving | Fields containing the separator, a quote, a line break, or edge whitespace — or starting with `#` as the first field, or empty when it is the only field — are quoted. Save → load is lossless and a second save is byte-identical. |

---

## Appendix C — A definition using every option

```yaml
metadata:
  name: everything
  version: 2.1.0-rc1
  kind: service_component
  description: Demonstrates every key.

build:
  target: linux
  compiler: gcc
  configuration: Release
  output_type: shared
  extra_flags: [ "-O2", "-Wall" ]
  cmake_args: [ "-DFOO=bar" ]
  dependencies: [ ZLIB ]

backends:
  - { name: db,    driver: sqlite,     uri: "${APP_DB}" }
  - { name: notes, driver: yaml,       uri: "${APP_DATA}/notes.yaml" }
  - { name: kv,    driver: mapdb,      uri: "${APP_DATA}/kv" }
  - { name: erp,   driver: postgresql, uri: "host=${PGHOST} dbname=erp user=${PGUSER} password=${PGPASSWORD} sslmode=require" }

sources:
  - name: orders
    type: sql
    backend: db
    sql: "SELECT * FROM orders WHERE region = :region AND year = :year"
    params:
      - { name: year, source: env, var: REPORT_YEAR }
  - name: rates                       # a stored function on the enterprise backend
    type: procedure
    backend: erp
    procedure: finance.get_rates
    kind: function
    result_set: 1
    outputs_source: rates_meta        # one-row source with the OUT/INOUT values
    args:
      - { name: base, param: region }
      - { name: as_of, source: env, var: REPORT_DATE }
      - { name: version, dir: inout, type: integer, source: literal, value: 0 }
  - { name: feed,  type: file, format: feed, path_template: "{feed_path}", required_params: [ feed_path ] }
  - { name: api,   type: file, format: json, path_template: "{api_path}", record: data.items }
  - { name: site,  type: literal, value: "Acme" }
  - { name: stage, type: env, var: DEPLOY_ENV }
  - { name: limit, type: abi, abi_method: max_rows }

transforms:
  - name: report
    inputs: [ orders, site ]
    output_format: json
    formats: { max_rows: "int:group" }
    template: '{"site": "{{site}}", "stage": "{{stage}}", "limit": {{limit}}, "limit_text": "{{limit|int:group}}", "orders": {{orders}}, "rates": {{rates}}, "at": "{{now}}"}'

publish:
  abi:
    methods:
      - name: build_report
        signature: "(string, integer) -> string"
        params: [ { name: region, type: string }, { name: max_rows, type: integer } ]
        sources: [ orders, rates, site, stage, limit ]
        transform: report
      - name: note
        signature: "(string) -> bool"
        params: [ { name: text, type: string } ]
        update: { backend: notes, sql: "INSERT INTO notes (text) VALUES (:text)" }
      - name: book                       # CALL finance.book_entry(p_region, p_amount, OUT entry_id)
        signature: "(string, number) -> string"
        params: [ { name: region, type: string }, { name: amount, type: number } ]
        call:
          backend: erp
          procedure: finance.book_entry
          kind: procedure
          args:
            - { name: p_region, param: region }
            - { name: p_amount, param: amount }
            - { name: entry_id, dir: out, type: integer }
      - name: headlines
        async: true
        signature: "(string) -> string"
        params: [ { name: feed_path, type: string } ]
        sources: [ feed ]
  file_output:
    path_template: "/var/reports/{region}.json"
    transform: report
    required_params: [ region ]

memory: { eviction: lru, on_overflow: spill }     # accepted; no effect yet
```

(`headlines` has sources but no transform, so it returns the feed rows as JSON; `build_report` writes `/var/reports/<region>.json` because it uses the `report` transform and has the `region` parameter. The `year` binding comes from the environment while `region` comes from the method parameter of the same name. `rates` calls a PostgreSQL function whose arguments come from a method parameter, the environment and a literal; `book` calls a procedure and returns its OUT value as JSON. This one definition builds a component that links SQLite and libpq.)
