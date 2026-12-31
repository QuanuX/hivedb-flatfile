# QuanuX HiveDB Flatfile 0.2.0

Map CSV or TSV to a typed C++ batch, a PostgreSQL or DuckDB SQL script, or one native HiveDB tick batch. The optional component runs offline and has no database or network dependency. The native HiveDB capture path is unchanged.

## Convert a market feed

```sh
set -eu
work=$(mktemp -d)
cat > "$work/feed.csv" <<'ROWS'
ticker,recv_us,source_ns,price,note
DEMO,10.200,9000,100.05,"quote, one"
DEMO,10.300,8800,100.01,\N
ROWS

hive-flatfile postgres "$work/feed.csv" --delimiter comma --null '\N' --table quotes \
  --column ticker=symbol:text --column recv_us=ingress_ns:us \
  --column source_ns=exchange_ns:ns --column price=value:scaled:2 \
  --column 'note=note:text?' > "$work/postgres.sql"

hive-flatfile ticks "$work/feed.csv" --delimiter comma --null '\N' \
  --column recv_us=ingress_ns:us --column source_ns=exchange_ns:ns \
  --column price=value:scaled:2 --skip ticker --skip note > "$work/ticks.csv"
```

Use `duckdb` in place of `postgres` to generate a DuckDB script. Each script creates a new table and inserts the complete batch in a transaction. Specify `--temporary` for session-local tables. The user executes the script in the intended database and schema. Set the SQL client to stop on the first error. Use a fresh output file and check the command's exit status before consuming it. Shell redirection can truncate an existing file before the converter starts.

With the 0.1.0 writer CLI installed, append the converted ticks to a fresh example file.

```sh
hive create "$work/quotes.hive" 101 7 370
hive append "$work/quotes.hive" 370 empty 41 "$work/ticks.csv"
hive verify "$work/quotes.hive"
hive scan "$work/quotes.hive"
```

The two rows remain in arrival order. The second quote carries the earlier exchange timestamp.

```text
1,10200,9000,10005
2,10300,8800,10001
```

The tick projection has exactly three required targets. Map `ingress_ns` and `exchange_ns` from clock units and `value` from `i64` or `scaled:N`. HiveDB receives a headerless four-integer CSV with a generated arrival sequence. For later batches, set `--first-seq` to the next arrival expected by the writer. Use a separate batch for each tick stream. This projection explicitly drops skipped fields. Retain the original feed and mapping when they form part of the evidence.

## Mapping contract

- Choose `--delimiter comma` or `--delimiter tab`. Supply one case-sensitive header row with unique, nonempty field names. Map each header once using `--column SOURCE=TARGET:TYPE` or mark it with `--skip SOURCE`. Source positions may vary. The mapped columns follow option order.
- Specify an unquoted null token with `--null MARKER`. Add `?` to a type to permit null. With `--null '\N'`, unquoted `\N` means null, quoted `"\N"` is a literal string and an empty text field remains empty. With `--null ''`, an unquoted empty field is null and `""` is present empty text.
- Use UTF-8, with an optional initial BOM, LF or CRLF boundaries, double quotes around escaped fields and doubled internal quotes. Quoted delimiters and embedded line endings are preserved. No trimming or inference takes place. Invalid UTF-8, embedded NULs, unmatched quotes, inconsistent widths and hidden extra columns fail conversion.
- SQL adds `arrival_seq`, an unsigned primary key starting at `--first-seq` (default 1), and `source_line`, the physical line on which the record started. Use `ORDER BY arrival_seq` on readback. Rejection diagnostics include the starting source line for row errors.
- Target identifiers must match `[a-z][a-z0-9_]{0,62}`. Generated and PostgreSQL system column names are reserved. The script quotes identifiers and constructs text and binary values from hexadecimal bytes. User data never supplies SQL expressions. Keep the mapping and original clock units with the output.
- Limits per conversion are 64 MiB of input, 1 MiB per logical record including its terminator, 256 input columns, 1,000,000 mapped cells and at least one data row. Tick output is limited to 32,768 rows per file. SQL output groups inserts in blocks of up to 1,024 rows. The complete batch is parsed and validated in memory before output begins.

| Type | Source | SQL value |
| --- | --- | --- |
| `text` | UTF-8 | TEXT |
| `hex` | Even-length hex without a prefix | BYTEA or BLOB |
| `i64` | Signed decimal integer | BIGINT |
| `u64` | Unsigned decimal integer | NUMERIC(20,0) or UBIGINT |
| `scaled:N` | Decimal with 0–18 configured places | Signed integer in units of 10⁻ᴺ |
| `s`, `ms`, `us`, `ns` | Numeric clock with explicit units | Signed integer nanoseconds |

Signed decimals accept an optional minus and at least one integer digit. Fractional precision cannot exceed the scale. Whitespace, exponents, rounding and overflow are rejected. The clock types allow 9, 6, 3 or 0 fractional places respectively.

## Build and test

Use CMake 3.31 or newer and a C++26 compiler. Provide `-DHIVE_CLI=/absolute/path/to/hive` to include the optional native round trip.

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
               {"price", "value", Type::scaled, 2}};
  m.skip = {"ticker", "note"};
  const auto batch = read(input, m);
  write_ticks(output, batch);
}
```

Browse [the public API](include/hivedb/flatfile.hpp) for typed cell access and SQL output. The batch owns all strings and bytes. Its views remain valid for that batch's lifetime.

Copyright (c) 2026 QuanuX. AGPL-3.0-only. QuanuX does not accept outside contributions.
