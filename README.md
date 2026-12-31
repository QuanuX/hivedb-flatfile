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

This selection builds **HiveDBFlatfile 0.2.0** in the HiveDB rolling distribution. The RC4 bundle pairs the 0.2.0 extensions with the 0.1.0 native SDK. On Linux or macOS, provide CMake 3.31+, a C++26 toolchain and the [prerequisites below](#build-from-source).

```sh
conda create -n hivedb --override-channels -c QuanuX/label/rolling hivedb
conda activate hivedb
hive-plugins install --plugin flatfile
export PATH="$CONDA_PREFIX/opt/hivedb/0.2.0rc4/bin:$PATH"
```

The installer includes HiveDB dependencies. Supply external development libraries separately. Use the paths printed by the installer if your prefix or release changes. To select this frozen beta in a fresh environment, use `-c QuanuX/label/beta hivedb=0.2.0rc4` in place of the rolling channel and package above.

Map CSV or TSV to a typed C++ batch, a PostgreSQL or DuckDB SQL script, or one native HiveDB tick batch. The optional component runs offline and has no database or network dependency. The native HiveDB capture path is unchanged.

## Convert a market feed

This synthetic example changes price precision between rows and includes a late exchange timestamp. It creates SQL scripts in a fresh directory. Installation and conversion require no database server.

```sh
set -eu
work=$(mktemp -d)
cat > "$work/feed.csv" <<'ROWS'
ticker,recv_us,source_ns,price,note
DEMO,10.200,9000,100.005700,"quote, one"
DEMO,10.300,8800,100.005700031,\N
DEMO,10.400,9200,100.0057,unchanged value
ROWS

for engine in duckdb postgres
do
  hive-flatfile "$engine" "$work/feed.csv" --delimiter comma --null '\N' \
    --temporary --table quotes \
    --column ticker=symbol:text --column recv_us=ingress_ns:us \
    --column source_ns=exchange_ns:ns --column price=quoted_price:text \
    --column 'note=note:text?' > "$work/$engine.sql"
  cat >> "$work/$engine.sql" <<'SQL'
SELECT arrival_seq, exchange_ns, quoted_price, length(quoted_price)
FROM quotes
ORDER BY arrival_seq;
SQL
done
```

Run either generated script in a test session. The temporary table lasts for that session. Each script inserts the complete batch in a transaction and then reads back the price and its character count.

```sh
duckdb -batch -bail -noheader -list :memory: < "$work/duckdb.sql"
# Alternatively, connect psql to a disposable PostgreSQL database.
psql -XqAt -v ON_ERROR_STOP=1 -f "$work/postgres.sql"
```

Both queries return these rows in arrival order.

```text
1|9000|100.005700|10
2|8800|100.005700031|13
3|9200|100.0057|8
```

The two terminal zeros on the first price survive. The second quote stays in arrival position two despite its earlier exchange timestamp. Text columns preserve spelling. Use a separately validated numeric projection for numeric ordering or arithmetic.

### Optional integer tick projection

The RC4 `ticks` command emits a signed 64-bit integer value for the native fixed-width tick stream. Select this path only when your application requires integer units and keeps the original quoted field separately. The same integer can represent several different input spellings. An integer alone cannot recover which spelling the venue used.

Map exactly three required targets, `ingress_ns` and `exchange_ns` from clock units and `value` from `i64` or `scaled:N`. A chosen scale of 6 would reject the second price in this example. The converter rejects the whole batch before output if the configured scale or integer range cannot hold a value. It never rounds a quote to fit.

Tick output is a headerless four-integer CSV with a generated arrival sequence. For later batches, set `--first-seq` to the next arrival expected by the writer. Use a separate batch for each tick stream. A skipped field is omitted from the projection.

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

For scaled integers and clocks, signed decimals accept an optional minus and at least one integer digit. Fractional precision cannot exceed the scale. Whitespace, exponents, rounding and overflow are rejected. The clock types allow 9, 6, 3 or 0 fractional places respectively.

## Build from source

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
               {"price", "quoted_price", Type::text}};
  m.skip = {"ticker", "note"};
  const auto batch = read(input, m);
  write_sql(output, batch, Dialect::duckdb, "quotes", true);
}
```

Browse [the public API](include/hivedb/flatfile.hpp) for typed cell access and SQL output. The batch owns all strings and bytes. Its views remain valid for that batch's lifetime.

## Ownership and license

**Copyright © 2026 QuanuX.** QuanuX develops and maintains HiveDB and does not accept outside contributions.

QuanuX licenses this component under the [GNU Affero General Public License, version 3 only](LICENSE) (`AGPL-3.0-only`). See [NOTICE](NOTICE) for attribution.
