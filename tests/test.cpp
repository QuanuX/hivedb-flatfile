// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include <hivedb/flatfile.hpp>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace hivedb::flatfile;
using I = std::int64_t;
using U = std::uint64_t;

void check(bool ok) {
  if (!ok)
    throw std::runtime_error("flatfile assertion failed");
}
template <class F> void reject(F fn, std::string_view fragment) {
  try {
    fn();
  } catch (const std::invalid_argument &e) {
    if (std::string_view(e.what()).find(fragment) != std::string_view::npos)
      return;
    throw;
  }
  throw std::runtime_error("expected rejection");
}

Mapping mapping() {
  Mapping m;
  m.columns = {{"val", "value", Type::scaled, 2},
               {"source", "exchange_ns", Type::ms},
               {"received", "ingress_ns", Type::s}};
  m.first_arrival = 42;
  m.null_token = "NA";
  return m;
}

Batch parse(std::string_view text, const Mapping &m) {
  std::istringstream in{std::string(text)};
  return read(in, m);
}
} // namespace

int main() try {
  // This path must not pass through a numeric parser, even when the
  // exponent or the number of significant digits exceeds machine ranges.
  Mapping quotes;
  quotes.null_token = "\\N";
  quotes.columns = {{"px", "price", Type::decimal, 0, true}};
  for (const std::string &value : std::vector<std::string>{
           "100.005700", "1.0", "1.00", "-0.00000", "+00013.00000000000009",
           ".00001", "1.", "1.2300e-002", "-9E+999999999999999999999",
           std::string(1024, '9') + ".0010",
           "0." + std::string((1 << 20) - 4, '0') + "7"}) {
    const auto data = parse("px\n" + value + "\n", quotes);
    check(std::get<std::string>(data.rows()[0].values[0]) == value);
  }
  const auto exact = parse("px\n\"+01.200\"\n\\N\n", quotes);
  check(std::get<std::string>(exact.rows()[0].values[0]) == "+01.200");
  check(std::holds_alternative<std::monostate>(exact.rows()[1].values[0]));
  for (const auto dialect : {Dialect::duckdb, Dialect::postgres}) {
    std::ostringstream script;
    write_sql(script, exact, dialect, "quotes");
    check(script.str().contains("\"price\" TEXT"));
    check(script.str().contains("2b30312e323030"));
  }
  for (const auto bad : {"", " ", "+", "e1", "3e+", "3e2.1", "-.", "1.2.3",
                         "NaN", "1 ", " 0", "1_1", "0xff", "\"\\N\""})
    reject([&] { parse(std::string("px\n") + bad + "\n", quotes); },
           "line 2: price");
  reject([&] { parse("px\n0." + std::string(1 << 20, '3'), quotes); },
         "record size");
  quotes.null_token = "0.0000";
  reject([&] { parse("px\n0.0000", quotes); }, "null marker");
  quotes.null_token = "NA";
  quotes.columns[0].scale = 2;
  reject([&] { parse("px\n1.00", quotes); }, "scale");

  auto m = mapping();
  const std::string data =
      "\xef\xbb\xbfsource,received,val\r\n"
      "1.000001,-9223372036.854775808,92233720368547758.07\r\n"
      "-2,9223372036.854775807,-92233720368547758.08";
  const auto batch = parse(data, m);
  check(batch.columns().size() == 3 && batch.rows().size() == 2);
  check(std::get<I>(batch.rows()[0].values[2]) == INT64_MIN);
  check(std::get<I>(batch.rows()[1].values[2]) == INT64_MAX);
  std::ostringstream csv;
  write_ticks(csv, batch);
  check(csv.str() == "42,-9223372036854775808,1000001,9223372036854775807\n"
                     "43,9223372036854775807,-2000000,-9223372036854775808\n");
  for (const std::string token :
       {"1.234", "2.", "1.2.0", "2e4", "1 2", "1-2", "NA", "-.2", "", "1E3",
        "92233720368547758.08", "-92233720368547758.09"})
    reject([&] { parse("source,received,val\n1,2," + token, m); },
           "line 2: value");
  reject([&] { parse("source,received,val\n1,9223372036.854775808,0", m); },
         "line 2: ingress_ns");
  reject([&] { parse("source,received,val\n1,-9223372036.854775809,0", m); },
         "line 2: ingress_ns");
  reject([&] { parse("source,received,val\n1,2,3\n4,\"5\n6\",7", m); },
         "line 3: ingress_ns");
  reject([&] { parse("source,received,val\n1,2,3\r4,5,6", m); }, "line 2:");
  reject([&] { parse("source,received,val\n1,2,\"3\"x", m); }, "line 2:");
  reject([&] { parse("source,received,val\n1,2,\"3", m); }, "line 2:");
  reject([&] { parse("source,received,val\n1,2,3\"", m); }, "line 2:");
  reject([&] { parse("source,received,val\n1,2", m); }, "line 2:");
  reject([&] { parse("source,received,val\n", m); }, "no data");
  reject([&] { parse("source,received,val,val\n1,2,3,4", m); },
         "duplicate source");
  reject([&] { parse("source,received,val,extra\n1,2,3,x", m); }, "unmapped");
  m.first_arrival = UINT64_MAX;
  reject([&] { parse(data, m); }, "line 3: arrival sequence");
  m = mapping();
  m.columns[0].target = "arrival_seq";
  reject([&] { parse(data, m); }, "reserved");
  m = mapping();
  m.columns[0].source = "received";
  reject([&] { parse(data, m); }, "repeated source");
  m = mapping();
  m.columns[0].scale = 19;
  reject([&] { parse(data, m); }, "scale");
  m = mapping();
  m.columns[0].nullable = true;
  const auto nullable = parse(data, m);
  std::ostringstream out;
  reject([&] { write_ticks(out, nullable); }, "required");
  reject([&] { write_sql(out, batch, Dialect::postgres, "a;drop"); },
         "identifier");
  check(out.str().empty());
  m.columns = {{"A", "label", Type::text, 0, true},
               {"B", "packet", Type::hex, 0, true},
               {"C", "seq", Type::u64}};
  m.skip = {"D"};
  m.delimiter = '\t';
  auto mixed =
      parse("D\tB\tC\tA\nx\t00ff\t18446744073709551615\t\"a\t\"\"b\r\nc\"\n"
            "y\tNA\t1\tNA\nz\t\t2\t\"NA\"",
            m);
  const auto rows = mixed.rows();
  check(rows[0].source_line == 2 && rows[1].source_line == 4 &&
        rows[2].source_line == 5);
  check(std::get<std::string>(rows[0].values[0]) == "a\t\"b\r\nc");
  check(std::get<Bytes>(rows[0].values[1]) == Bytes{0, 255});
  check(std::get<U>(rows[0].values[2]) == UINT64_MAX);
  check(std::holds_alternative<std::monostate>(rows[1].values[0]));
  check(std::holds_alternative<std::monostate>(rows[1].values[1]));
  check(std::get<std::string>(rows[2].values[0]) == "NA");
  check(std::get<Bytes>(rows[2].values[1]).empty());
  reject([&] { parse("A\tB\tC\tD\nx\t11\t18446744073709551616\tz", m); },
         "line 2: seq");
  reject([&] { parse("A\tB\tC\tD\nx\t0x\t4\tz", m); }, "line 2: packet");
  reject([&] { parse("A\tB\tC\tD\nx\taa0\t4\tz", m); }, "line 2: packet");
  for (const std::string bad :
       {"\xc0\x80", "\xed\xa0\x80", "\xff", "\xe2\x82", "\xf4\x90\x80\x80"})
    reject([&] { parse("A\tB\tC\tD\n" + bad + "\t00\t5\tz", m); },
           "line 2: invalid UTF");
  m.null_token = "";
  const auto empty = parse("A\tB\tC\tD\n\"\"\t\t5\tx", m);
  check(std::get<std::string>(empty.rows()[0].values[0]).empty());
  check(std::holds_alternative<std::monostate>(empty.rows()[0].values[1]));
  for (auto dialect : {Dialect::postgres, Dialect::duckdb}) {
    std::ostringstream sql;
    write_sql(sql, mixed, dialect, "trades");
    check(sql.str().find("18446744073709551615") != std::string::npos);
    check(sql.str().find("610922620d0a63") != std::string::npos);
    check(sql.str().find(dialect == Dialect::postgres ? "BYTEA" : "BLOB") !=
          std::string::npos);
    check(sql.str().ends_with(";\nCOMMIT;\n"));
  }
  std::string many = "source,received,val\n";
  for (unsigned i = 0; i < 32769; ++i)
    many += "1,2,3\n";
  const auto large = parse(many, mapping());
  reject([&] { write_ticks(out, large); }, "32768");
  write_sql(out, large, Dialect::postgres, "prices");
  check(out.str().find(";\nINSERT INTO \"prices\" VALUES") !=
        std::string::npos);
  reject(
      [&] {
        parse("source,received,val\n1,2," + std::string(1 << 20, '0'),
              mapping());
      },
      "record size");
  std::cout << "Flatfile type, precision, ordering, grammar and boundary "
               "checks passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
