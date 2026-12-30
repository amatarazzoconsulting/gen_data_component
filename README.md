<div align="center">

# gen_data_component

**Describe a data component in YAML. Get a compiled C++ plugin.**

Read CSV · TSV · JSON · JSON Lines · XML · YAML · INI · RSS · Atom · WebTable · SQLite · **PostgreSQL · MySQL/MariaDB · SQL Server · Oracle · Db2** — call stored procedures, format the results (money, SI units, byte sizes, dates), publish through a stable C ABI.

[![CI](https://github.com/amatarazzoconsulting/gen_data_component/actions/workflows/ci.yml/badge.svg)](https://github.com/amatarazzoconsulting/gen_data_component/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Python 3.9+](https://img.shields.io/badge/python-3.9%2B-3776AB?logo=python&logoColor=white)](https://www.python.org/)
[![C++17 | C++20](https://img.shields.io/badge/C%2B%2B-17%20%7C%2020-00599C?logo=cplusplus&logoColor=white)](docs/MANUAL.md#2-requirements-and-installation)
[![Checks: 974 passing](https://img.shields.io/badge/checks-974%20passing-brightgreen)](#testing)
[![Live databases: PostgreSQL + MariaDB](https://img.shields.io/badge/live%20DB%20tests-PostgreSQL%20%2B%20MariaDB-336791?logo=postgresql&logoColor=white)](docs/MANUAL.md#744-what-has-been-verified)
[![ODBC: SQL Server | Oracle | Db2](https://img.shields.io/badge/ODBC-SQL%20Server%20%7C%20Oracle%20%7C%20Db2-lightgrey)](docs/MANUAL.md#744-what-has-been-verified)
[![Sanitizers: ASan + UBSan](https://img.shields.io/badge/sanitizers-ASan%20%2B%20UBSan-success)](#testing)
[![Runtime: cppux](https://img.shields.io/badge/runtime-cppux-8A2BE2)](docs/MANUAL.md#11-building-and-deploying)
[![Formats: 11](https://img.shields.io/badge/data%20formats-11-informational)](#supported-formats)
[![Format specs](https://img.shields.io/badge/format%20specs-currency%20%7C%20SI%20%7C%20bytes%20%7C%20dates-informational)](docs/MANUAL.md#86-the-formatting-layer-valuespec)
[![Header-only parsers](https://img.shields.io/badge/parsers-header--only-lightgrey)](#project-layout)

[Quick start](#quick-start) ·
[Supported formats](#supported-formats) ·
[Examples](#examples) ·
[Manual](docs/MANUAL.md) ·
[Limitations](#status-and-limitations)

</div>

---

## What it is

`gen_data_component.py` is a command-line generator. You write a short YAML definition of a **data component** — where its data lives, how it is queried, how it is rendered, and which functions it exports — and the tool emits a complete C++ plugin for the [cppux](https://github.com/amatarazzoconsulting/gen_desktop) runtime: header, implementation, C-ABI bridge, `describe.json`, `CMakeLists.txt` and a build script.

```
                 ┌──────────────┐        ┌────────────────────────────────────────┐
  component.yaml │              │        │ component.hpp / .cpp / _abi.cpp        │
  ─────────────▶ │  generator   │ ─────▶ │ describe.json · CMakeLists.txt         │ ─▶ libcomponent.so
                 │ (validates)  │        │ + the header-only engines it needs     │     (cx_* C ABI)
                 └──────────────┘        └────────────────────────────────────────┘
                                                      │
        entity_editor.hpp  universal_db.hpp  web_table_system.hpp  mapdb_store.hpp
        (CSV·TSV·JSON·JSONL·XML·YAML·INI·RSS·Atom)  (SQLite·files·memory)  (WebTable)
```

The generator does the careful work at **generation time** so the component is safe at run time: every name is checked, every template tag is resolved, SQL is parsed, and anything that could not work is rejected with a message instead of being compiled into something that fails later.

## Highlights

- **One YAML file → one deployable component.** No glue code for reading files, binding SQL parameters or escaping output.
- **Eleven data formats**, all parsed by header-only readers that **throw on malformed input** (with a line number) instead of silently returning nothing.
- **Lossless typing.** `00123`, `0x1A`, `1.50` and `nan` stay text; only canonical numbers become numbers.
- **SQL that cannot be injected.** SQL is tokenised when the component is generated; values are quoted at run time, one statement per call.
- **A small, honest SQL subset for flat files**, so a CSV/JSON/YAML file can act as a writable table with the same YAML you would use for SQLite.
- **Output-aware templates.** `{{name}}`, `{{source.column}}`, `{{source.count}}`, `{{#source}}…{{/source}}`, `{{now}}` — escaped correctly for JSON, YAML, XML, HTML, CSV or plain text.
- **Safe file output.** Atomic writes, path-traversal protection for caller-supplied path parts.
- **Enterprise databases.** Native PostgreSQL (libpq), MySQL/MariaDB and ODBC drivers (SQL Server, Oracle, Db2 …) with **server-side parameter binding** and **stored procedures and functions**: IN, OUT and INOUT arguments, multiple result sets, return codes.
- **A formatting layer.** `{{total|cur:USD:group}}`, `{{ratio|pct:1}}`, `{{latency|measure:s}}` → `12.3 µs`, `{{disk|bytes:1:iec}}` → `4.7 GiB`, `{{when|date:%d/%m/%Y}}`, scientific and engineering notation, banker's rounding, six number locales — computed on exact decimal digits, so `1.005` really rounds to `1.01`.
- **Failures are values, never crashes.** Every exported function returns `{ok:false, err:"…"}` on error; no exception crosses the ABI.
- **Tested hard.** 974 checks under AddressSanitizer and UBSan: a 12,000-case parser fuzz, 327 formatting cases checked by hand, and the database drivers run against **live PostgreSQL and MariaDB servers**.

## Quick start

```bash
# 1. dependencies
pip install pyyaml            # generator
sudo apt-get install g++ cmake libsqlite3-dev   # to build components

# 2. generate a component from an example definition
cd examples
python3 ../src/gen_data_component.py 02_sales_report.yaml -o ../gen/sales_report

# 3. build it (needs the cppux library — see the manual)
python3 ../src/gen_data_component.py 02_sales_report.yaml -o ../gen/sales_report \
        --build --cppux-source /path/to/gen_desktop/cppux-package/cppux
```

The definition behind that example:

```yaml
metadata: { name: sales_report, version: 1.0.0, kind: library_component }

backends:
  - { name: sales_db, driver: csv, uri: "data/sales.csv" }   # a CSV file used as a table

sources:
  - name: sales
    type: sql
    backend: sales_db
    sql: "SELECT region, product, units FROM sales WHERE units >= :min_units"

transforms:
  - name: as_json
    output_format: json
    template: '{"min_units": {{min_units}}, "count": {{sales.count}}, "rows": {{sales}}}'

publish:
  abi:
    methods:
      - name: report
        signature: "(integer) -> string"
        params: [ { name: min_units, type: integer } ]
        sources: [ sales ]
        transform: as_json
```

Calling the exported function `report(10)` returns:

```json
{"min_units": 10, "count": 2, "rows": [{"product":"Widget","region":"East","units":12},{"product":"Widget","region":"West","units":40}]}
```

No C++ was written. Calling it with a bad argument, a missing file or a malformed document returns a typed failure instead — see [error handling](docs/MANUAL.md#13-errors-and-troubleshooting).

## Supported formats

| Format | `format:` / `driver:` | Read | Write¹ | Notes |
|---|---|:-:|:-:|---|
| CSV | `csv` | ✅ | ✅ | RFC 4180: quotes, embedded newlines, BOM, duplicate headers |
| TSV | `tsv` | ✅ | ✅ | tab-delimited; empty leading columns preserved |
| JSON | `json` | ✅ | ✅ | full RFC 8259; `record:` selects the array (`data.items`) |
| JSON Lines | `jsonl` (`ndjson`) | ✅ | ✅ | one object per line; errors name the line |
| XML | `xml` | ✅ | ✅ | entities, CDATA, attributes; `record:` selects the element |
| YAML | `yaml` (`yml`) | ✅ | ✅ | block + flow collections, `\|` `>` scalars, multi-document |
| INI | `ini` | ✅ | ✅ | sections as rows, quoted values, inline comments |
| RSS | `rss` (`rdf`) | ✅ | ✅ | RSS 2.0 and RSS 1.0; adds ISO-8601 `published` |
| Atom | `atom` | ✅ | ✅ | Atom 1.0 entries |
| Feed | `feed` | ✅ | — | auto-detects RSS or Atom |
| WebTable | `webtable` | ✅ | ✅² | typed columns, custom separators, relationships |
| SQLite | `sqlite` | ✅ | ✅ | full SQL, one statement per call |
| PostgreSQL | `postgresql` | ✅ | ✅ | libpq, bound parameters, functions & procedures |
| MySQL / MariaDB | `mysql`, `mariadb` | ✅ | ✅ | client library, escaped parameters, procedures with OUT/INOUT and several result sets |
| SQL Server, Oracle, Db2 … | `sqlserver`, `oracle`, `db2`, `odbc` | ✅ | ✅ | via the vendor's ODBC driver; bound parameters, procedures, return codes |
| memory | `memory` | ✅ | ✅ | in-process scratch tables |

¹ "Write" means a `update:` method can modify the file through a file backend (`SELECT/INSERT/UPDATE/DELETE`).
² WebTable files are read by generated components; the library can also save them losslessly.

SQL Server, Oracle and Db2 use the same ODBC code path that is verified against PostgreSQL and MariaDB ODBC drivers, but **no such servers were available for testing** — see [what has been verified](docs/MANUAL.md#744-what-has-been-verified).

## Examples

Every file in [`examples/`](examples) is generated, compiled and **executed** by the test suite; the outputs quoted in the manual are the real ones.

| Example | Shows |
|---|---|
| [`01_hello.yaml`](examples/01_hello.yaml) | the smallest component: literal source + template |
| [`02_sales_report.yaml`](examples/02_sales_report.yaml) | CSV as a table, bound `WHERE`, JSON output |
| [`03_config_loader.yaml`](examples/03_config_loader.yaml) | caller-chosen YAML file, nested keys flattened |
| [`04_feed_headlines.yaml`](examples/04_feed_headlines.yaml) | RSS/Atom headlines with loops |
| [`05_orders_sqlite.yaml`](examples/05_orders_sqlite.yaml) | SQLite service: schema, inserts, aggregates, injection-safe |
| [`06_users_crud.yaml`](examples/06_users_crud.yaml) | a CSV file as a writable table (CRUD) |
| [`07_html_report_file.yaml`](examples/07_html_report_file.yaml) | HTML report written atomically with `file_output` |
| [`08_async_lookup.yaml`](examples/08_async_lookup.yaml) | an async method |
| [`09_webtable_catalog.yaml`](examples/09_webtable_catalog.yaml) | WebTable text file |
| [`10_api_json_records.yaml`](examples/10_api_json_records.yaml) | `record: data.items`, JSON Lines |
| [`11_xml_inventory.yaml`](examples/11_xml_inventory.yaml) | XML records and attributes |
| [`12_mapdb_backend.yaml`](examples/12_mapdb_backend.yaml) | opening a mapdb store |
| [`13_xml_to_csv.yaml`](examples/13_xml_to_csv.yaml) | format conversion with `output_format: csv` |
| [`14_status_endpoint.yaml`](examples/14_status_endpoint.yaml) | literal + environment + file sources in one JSON template |
| [`15_formatting.yaml`](examples/15_formatting.yaml) | the formatting layer: money, %, SI units, byte sizes, scientific notation, durations, dates, default column formats |
| [`16_enterprise_postgres.yaml`](examples/16_enterprise_postgres.yaml) | PostgreSQL: bound queries, a set-returning function, a procedure with INOUT, a function with OUT |
| [`17_enterprise_mariadb.yaml`](examples/17_enterprise_mariadb.yaml) | MariaDB/MySQL procedures: result sets, OUT values via `outputs_source`, side-effect calls |
| [`19_people_maps.yaml`](examples/19_people_maps.yaml) | people records → HTML cards: address components, GPS in decimal / degrees-minutes / DMS, hyperlinks into OpenStreetMap and Google Maps |
| [`20_yaml_records_formatting.yaml`](examples/20_yaml_records_formatting.yaml) | YAML records formatted as money in four currencies, scientific and engineering notation, SI-scaled frequencies |
| [`18_enterprise_odbc.yaml`](examples/18_enterprise_odbc.yaml) | SQL Server and Oracle through ODBC (generated and compiled; **not run against those servers**) |

## Command line

```text
gen_data_component.py [-h] [-o OUT] [--emit-only | --build]
                      [--target {linux,macos,windows}] [--compiler {clang,gcc,msvc}]
                      [--configuration {Debug,MinSizeRel,RelWithDebInfo,Release}]
                      [--output-type {cxb_vm,shared,static}]
                      [--cppux-source CPPUX_SOURCE] [--clean] [--dry-run] [-v]
                      spec
```

`--dry-run` validates the definition and lists what would be written; nothing touches the disk. Exit status is `1` with an `Error: …` line for any invalid definition. Full reference: [manual §4](docs/MANUAL.md#4-command-line-reference).

## Project layout

```
src/
  gen_data_component.py   the generator (Python 3.9+, PyYAML)
  entity.editor.hpp       CSV/TSV/JSON/JSONL/XML/YAML/INI/RSS/Atom readers + writers
  universal_db.hpp        SQLite, memory and file drivers, minimal SQL for non-SQL drivers
  web_table_system.hpp    WebTable text-table format
  mapdb_store.hpp         embedded key/record store
  value_format.hpp        the formatting layer ({{value|spec}})
  udb_enterprise.hpp      PostgreSQL, MySQL/MariaDB and ODBC drivers (included by universal_db.hpp)
  gencontainer.hpp        value types shared by generated code
examples/                 20 definitions + sample data (run in the test suite; 16–17 also against live servers)
tests/                    parser, driver, WebTable, formatting, generator, example and live-database suites
patches/                  one required fix for the gen_desktop SDK header (see below)
docs/MANUAL.md            the production manual
```

## Requirements

| For | You need |
|---|---|
| Running the generator | Python 3.9+, `pip install pyyaml` |
| Building a component | CMake 3.18+, a C++20 compiler (GCC 11+/Clang 14+/MSVC 2022), the **cppux** library, and the client library for each database you use: SQLite3, libpq, MariaDB/MySQL client, or an ODBC driver manager plus the vendor's ODBC driver |
| Running the test suites | g++ with C++17, `libsqlite3-dev`, PyYAML |

## Status and limitations

This is a working generator with a verified test suite; read these before relying on it in production:

- **The cppux SDK is not in this repository.** `gen_desktop` documents the ABI but does not yet ship `cppux/value.hpp` or `cppux/plugin_sdk.h`. The tests use a small stand-in (`tests/sdk_standin/`) written from the design document; the value accessor names (`cppux::as_string`, …) are an assumption to be confirmed against the real SDK.
- **`gen_desktop`'s `component.hpp` needs a small fix** before any component can compile against it: [`patches/gen_desktop_component_hpp.patch`](patches/gen_desktop_component_hpp.patch).
- `gc::container` in `gencontainer.hpp` is declarations only; generated code uses just its value helpers, so the `memory:` section of a definition currently has no effect (a warning says so).
- WebTable `sync:` modes other than `off` are accepted but **not implemented**; the file is simply read fresh on every call.
- SQL Server, Oracle and Db2 are reached through ODBC and are **untested against real servers**; connections are single and long-lived (no reconnect or pooling).
- No HTTP fetching: feed and JSON sources read local files.
- Components are not thread-safe; the host must serialise calls into one instance.

The complete list, with workarounds, is in [manual §14](docs/MANUAL.md#14-limitations-and-roadmap).

## Testing

```bash
bash tests/run_all.sh
```

| Suite | Checks | Covers |
|---|---:|---|
| `test_ee.cpp` | 164 | every parser and writer, error cases, 12,000-case mutation fuzz |
| `test_udb.cpp` | 92 | all file drivers, SQL subset, SQLite errors, data-loss regressions |
| `test_wt.cpp` | 28 | WebTable parse, save, round-trip, fuzzy matching, errors |
| `test_vf.cpp` | 327 | the formatting layer: rounding, locales, currencies, SI, byte units, dates, durations, errors |
| `test_gen.py` | 196 | generator end to end: compile, call the exported ABI, format-spec validator parity, 33 rejection cases |
| `test_examples.py` | 75 | every example generated, compiled and run |
| `enterprise/run.sh` | 83 | **live PostgreSQL 16 and MariaDB 10.11**: native and ODBC drivers, bound parameters, procedures, OUT/INOUT, result sets, errors |
| `enterprise/component.sh` | 9 | generated enterprise components built with their own CMake and called against the live servers |

`UDB_ENTERPRISE=1 bash tests/run_all.sh` runs everything including the live-server suites (they start the databases themselves; packages are listed in `tests/enterprise/run.sh`). C++ suites build with `-fsanitize=address,undefined -Wall -Wextra` and must be warning-free. The generator suite compiles many components; on a small machine run it in parts with `python3 tests/test_gen.py --shard 0/3` (then `1/3`, `2/3`).

## Documentation

- **[Production manual](docs/MANUAL.md)** — architecture, the complete YAML reference, every format and option, the template language, SQL, security, deployment, error catalogue and use-case cookbook.
- [Changelog](CHANGELOG.md)

## License

MIT — see [LICENSE](LICENSE).
