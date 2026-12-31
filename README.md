<div align="center">
  <a href="https://quanux.org/HiveDB"><img src="assets/hivedb-hero-terminal.svg" width="100%" alt="QuanuX HiveDB · Flat files · Keep every digit the venue sent."></a>
  <img src="assets/hivedb-pillars-matrix.svg" width="100%" alt="Feed · 100.005700 · As quoted by the venue → SQL text · 100.005700 · Trailing zeros preserved → Next quote · 100.005700031 · Same mapping, more digits">
  <img src="assets/hivedb-formal-specs.svg" width="100%" alt="HiveDBFlatfile · HiveDB::flatfile · CMake 3.31+   /   POSIX">
</div>

<div align="center">

# QuanuX HiveDB · Flat files

**Can two prices be equal and still tell us different things?**

[Worked example](#worked-example) · [Install](#rolling-install) · [Build from source](#build-from-source) · [HiveDB core](https://github.com/QuanuX/HiveDB) · [Downloads](https://quanux.org/HiveDB#install)

</div>

The venue sends `100.005700`, then `100.005700031`. The next price has three more digits. A later quote of `100.0057` has the same numerical value as the first, yet different bytes. The feed determines how many places each quote carries.

## Worked example

In RC4, map the price with `--column price=quoted_price:text`. The C++ batch retains the decoded field as a string. The generated SQL stores that same string in a `TEXT` column in DuckDB or PostgreSQL. No floating-point conversion, fixed scale, trimming or rounding occurs. The field can carry as many digits as fit within the logical record size limit.

Keep the original feed alongside the mapping when you also need the CSV delimiters, quoting and line endings. For analysis, put any numeric interpretation in a separate derived column and keep `quoted_price` unchanged.

## Rolling install

For Linux x86-64 and ARM64, install the separate exact-decimal tools alongside the pinned SDK.

    conda create -n hivedb-tools --override-channels -c QuanuX/label/latest -c conda-forge hivedb-query=0.2.0rc4
    conda activate hivedb-tools

A quote is an observation. Preserve its spelling before creating a numeric view. `100.005700`, `100.0057` and `+0100.005700` compare equal as numbers but have different source bytes. A retry that substitutes one for another must fail.

Use `decimal` for a validated decimal field. The converter keeps the decoded CSV or TSV field as a string. It never passes the quote through floating point, a scaled integer, a locale formatter or a SQL numeric type. No decimal-place count is configured. The input, record and batch size limits below still apply. Use `text` when the source uses a different notation or includes nonnumeric price codes.

The published RC4 package already accepts `price=price:text` for exact SQL storage. The `decimal` type and direct `records` command below require this follow-up build.

For the current CLI, pass the path of an ordinary local input file. Absolute paths and paths relative to the working directory are supported. Use the direct path without parent traversal or symbolic links. On POSIX the converter checks the file identity before parsing and keeps that descriptor open while reading.

## Preserve a quote

```sh
set -eu
work=$(mktemp -d)
cat > "$work/feed.csv" <<'ROWS'
ticker,recv_us,source_ns,price
DEMO,10.200,9000,100.005700
DEMO,10.300,8800,100.005700031
DEMO,10.400,9100,100.0057
ROWS

for engine in postgres duckdb; do
  hive-flatfile "$engine" "$work/feed.csv" --delimiter comma --null '\N' --table quotes \
    --column ticker=symbol:text --column recv_us=ingress_ns:us \
    --column source_ns=exchange_ns:ns --column price=price:decimal > "$work/$engine.sql"
done
```

The scripts create a new table and insert all rows in a transaction. Run the chosen script with the SQL client configured to stop on errors. Select `price` in `arrival_seq` order. Price is text and sorts lexically. Create separate, explicitly checked numerical projections when a computation requires them. Keep the source field with its original spelling.

## Write the same prices to HiveDB

A full HiveDB 0.1.0 SDK enables the `records` command. After creating the example CSV above, run the following with the matching `hive` CLI.

```sh
hive record-create "$work/quotes" 101 7 370
hive-flatfile records "$work/feed.csv" --store "$work/quotes" \
  --file-id 370 --parent empty --request-id 41 --delimiter comma --null '\N' \
  --column recv_us=ingress_ns:us --column source_ns=exchange_ns:ns \
  --column price=price:decimal --column ticker=symbol:text
hive record-verify "$work/quotes"
for seq in 1 2 3; do
  hive record-read "$work/quotes" "$seq" 1
  printf '\n'
done
```

```text
100.005700
100.005700031
100.0057
```

Each row becomes one wide record. Map one required `ingress_ns` clock and optionally an `exchange_ns` clock. Other mapped fields use `decimal` or `text` and take consecutive one-based positions in mapping order. In this example position 1 is the price and position 2 is the ticker. A null field leaves its position absent. A present empty text field has zero bytes. The store assigns arrival sequences in source order, including when the exchange clock goes backwards. Keep the field map with the capture.

The command verifies the complete input before one append. A new batch needs the last receipt root in `--parent` and a fresh nonzero request ID. After an uncertain write, retry the same mapped data with the original parent and request ID. A change to the price bytes conflicts with that request. Preserve the original file separately if you also need its quoting syntax, delimiters, exact source timestamps, skipped fields or line endings.

## Optional integer analysis

The existing `ticks` path accepts a signed 64-bit value. Supply an integer or use a declared `scaled:N` only for a deliberate conversion into integer units. This projection cannot represent the original spelling. Excess fractional digits and overflow are rejected before output. A `decimal` field is never implicitly converted to ticks.

The tick projection has exactly three required targets. Map `ingress_ns` and `exchange_ns` from clock units and `value` from `i64` or `scaled:N`. HiveDB receives a headerless four-integer CSV with a generated arrival sequence. For later batches, set `--first-seq` to the next arrival expected by the writer. Use a separate batch for each tick stream. This projection explicitly drops skipped fields. Retain the original feed and mapping when they form part of the evidence.

## Mapping contract

- Choose `--delimiter comma` or `--delimiter tab`. Supply one case-sensitive header row with unique, nonempty field names. Map each header once using `--column SOURCE=TARGET:TYPE` or mark it with `--skip SOURCE`. Source positions may vary. The mapped columns follow option order.
- Specify an unquoted null token with `--null MARKER`. Add `?` to a type to permit null. With `--null '\N'`, unquoted `\N` means null, quoted `"\N"` is a literal string and an empty text field remains empty. With `--null ''`, an unquoted empty field is null and `""` is present empty text.
- Use UTF-8, with an optional initial BOM, LF or CRLF boundaries, double quotes around escaped fields and doubled internal quotes. Quoted delimiters and embedded line endings are preserved. No trimming or inference takes place. Invalid UTF-8, embedded NULs, unmatched quotes, inconsistent widths and hidden extra columns fail conversion.
- SQL adds `arrival_seq`, an unsigned primary key starting at `--first-seq` (default 1), and `source_line`, the physical line on which the record started. Use `ORDER BY arrival_seq` on readback. Rejection diagnostics include the starting source line for row errors.
- Target identifiers must match `[a-z][a-z0-9_]{0,62}`. Generated and PostgreSQL system column names are reserved. The script quotes identifiers and constructs text and binary values from hexadecimal bytes. User data never supplies SQL expressions. Keep the mapping and original clock units with the output.
- Limits per conversion are 64 MiB of input, 1 MiB per logical record including its terminator, 256 input columns, 1,000,000 mapped cells and at least one data row. Tick and native record output are limited to 32,768 rows per file. SQL output groups inserts in blocks of up to 1,024 rows. The complete batch is parsed and validated in memory before output begins.

| Type | Source | SQL value |
| --- | --- | --- |
| `decimal` | Exact ASCII decimal field with optional sign and exponent | TEXT with the original spelling |
| `text` | UTF-8 | TEXT |
| `hex` | Even-length hex without a prefix | BYTEA or BLOB |
| `i64` | Signed decimal integer | BIGINT |
| `u64` | Unsigned decimal integer | NUMERIC(20,0) or UBIGINT |
| `scaled:N` | Decimal with 0–18 configured places | Signed integer in units of 10⁻ᴺ |
| `s`, `ms`, `us`, `ns` | Numeric clock with explicit units | Signed integer nanoseconds |

`decimal` accepts an optional sign, digits with an optional decimal point (at least one digit total), and an optional `e` or `E` exponent with optional sign and one or more digits. It rejects whitespace, NaN, infinity, malformed values and a null marker that is itself a valid quote. It preserves all digits, signs, case and exponent spelling.

Scaled integers and clocks accept an optional minus and at least one integer digit. Fractional precision cannot exceed the scale. Whitespace, exponents, rounding and overflow are rejected. The clock types allow 9, 6, 3 or 0 fractional places respectively.

## Build from source

Use CMake 3.31+ and C++26. Point `CMAKE_PREFIX_PATH` at a full 0.1.0 SDK for native quote capture. The CLI automatically detects the SDK. Set `-DHIVEDB_FLATFILE_RECORDS=ON` to require it, or `OFF` to build only SQL and tick conversion. Add `-DHIVE_CLI=/absolute/path/to/hive` to enable native round-trip tests. The converter library stays independent of HiveDB.

```sh
build=$(mktemp -d)
cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DCMAKE_INSTALL_PREFIX="$build/installed"
cmake --build "$build" --parallel
ctest --test-dir "$build" --no-tests=error --output-on-failure
cmake --install "$build"
```

The optional database checks require the respective CLI and use session-local test tables. DuckDB runs in memory. PostgreSQL uses the selected test database through the usual connection environment.

```sh
sh tests/database.sh "$build/installed/bin/hive-flatfile" duckdb
sh tests/database.sh "$build/installed/bin/hive-flatfile" postgres
```

For an isolated persistence test with DuckDB and PostgreSQL on PATH, run `sh tests/exact-sql.sh "$build/installed/bin/hive-flatfile"`. It creates a disposable local PostgreSQL cluster with TCP disabled.

## C++ interface

```cmake
find_package(HiveDBFlatfile 0.2.0 EXACT CONFIG REQUIRED)
target_link_libraries(my_loader PRIVATE HiveDB::flatfile)
```

```cpp
#include <hivedb/flatfile.hpp>

void convert(std::istream &input, std::ostream &output) {
  using namespace hivedb::flatfile;
  Mapping m;
  m.null_token = "\\N";
  m.columns = {{"recv_us", "ingress_ns", Type::us},
               {"source_ns", "exchange_ns", Type::ns},
               {"price", "price", Type::decimal}};
  m.skip = {"ticker"};
  const auto batch = read(input, m);
  write_sql(output, batch, Dialect::duckdb, "quotes");
}
```

Browse [the public API](include/hivedb/flatfile.hpp) for typed cell access and SQL output. The batch owns all strings and bytes. Its views remain valid for that batch's lifetime.

Copyright (c) 2026 QuanuX. AGPL-3.0-only. QuanuX does not accept outside contributions.
