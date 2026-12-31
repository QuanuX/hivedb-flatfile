// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include <hivedb/flatfile.hpp>
#ifdef HIVEDB_FLATFILE_RECORDS
#include "records.hpp"
#endif

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

namespace {
using namespace hivedb::flatfile;
using Text = std::string_view;
constexpr auto help =
    "hive-flatfile postgres|duckdb|ticks FILE --delimiter comma|tab --null "
    "MARKER\n"
    "  --column SOURCE=TARGET:TYPE[?] ... [--skip SOURCE] ... [--first-seq N]\n"
    "  SQL requires --table NAME and permits --temporary\n"
#ifdef HIVEDB_FLATFILE_RECORDS
    "hive-flatfile records FILE --store DIR --file-id N --parent empty|ROOT "
    "--request-id N\n"
    "  Use the same delimiter, null and column options. Map ingress_ns, "
    "optional exchange_ns and decimal or text fields in position order.\n"
#endif
    "  Types: decimal, text, hex, i64, u64, scaled:N, s, ms, us, ns. "
    "Suffix ? permits nulls.\n"
    "  decimal keeps the exact quote, including its sign and trailing zeros.\n"
    "  ticks requires ingress_ns and exchange_ns clocks, and i64 or scaled:N "
    "value.\n";

template <class T> T number(Text text) {
  T value{};
  const auto end = text.data() + text.size();
  auto [p, ec] = std::from_chars(text.data(), end, value);
  if (p != end || ec != std::errc{})
    throw std::invalid_argument("invalid unsigned argument");
  return value;
}

Column column(Text spec) {
  const auto eq = spec.rfind('=');
  if (eq == Text::npos || eq == 0)
    throw std::invalid_argument("missing source or '='");
  const auto colon = spec.find(':', eq + 1);
  if (colon == Text::npos)
    throw std::invalid_argument("missing target type");
  Column c{std::string(spec.substr(0, eq)),
           std::string(spec.substr(eq + 1, colon - eq - 1)), Type::text};
  auto type = spec.substr(colon + 1);
  if (type.ends_with('?')) {
    type.remove_suffix(1);
    c.nullable = true;
  }
  if (type == "text")
    c.type = Type::text;
  else if (type == "decimal")
    c.type = Type::decimal;
  else if (type == "hex")
    c.type = Type::hex;
  else if (type == "i64")
    c.type = Type::i64;
  else if (type == "u64")
    c.type = Type::u64;
  else if (type == "s")
    c.type = Type::s;
  else if (type == "ms")
    c.type = Type::ms;
  else if (type == "us")
    c.type = Type::us;
  else if (type == "ns")
    c.type = Type::ns;
  else if (type.starts_with("scaled:")) {
    c.type = Type::scaled;
    c.scale = number<unsigned>(type.substr(7));
  } else
    throw std::invalid_argument("unknown column type");
  return c;
}
} // namespace

int main(int argc, char **argv) try {
  if (argc == 2 && Text(argv[1]) == "--help") {
    std::cout << help;
    return 0;
  }
  if (argc < 3)
    throw std::invalid_argument(help);
  Text command = argv[1];
  const bool ticks = command == "ticks";
  const bool sql = command == "postgres" || command == "duckdb";
  const bool records = command == "records";
  if (!ticks && !sql && !records)
    throw std::invalid_argument(help);
#ifdef HIVEDB_FLATFILE_RECORDS
  RecordDestination dest;
#else
  if (records)
    throw std::invalid_argument("records requires a full HiveDB 0.1.0 SDK build");
#endif
  Mapping mapping;
  Text table;
  std::set<Text> seen;
  for (int i = 3; i < argc; ++i) {
    const Text option = argv[i];
    if (option != "--column" && option != "--skip" &&
        !seen.insert(option).second)
      throw std::invalid_argument("duplicate option");
    if (option == "--temporary" && sql)
      continue;
    if (++i == argc)
      throw std::invalid_argument("option missing a value");
    const Text value = argv[i];
    if (option == "--delimiter") {
      if (value == "comma")
        mapping.delimiter = ',';
      else if (value == "tab")
        mapping.delimiter = '\t';
      else
        throw std::invalid_argument("expected comma or tab");
    } else if (option == "--null")
      mapping.null_token = value;
    else if (option == "--table" && sql)
      table = value;
#ifdef HIVEDB_FLATFILE_RECORDS
    else if (records && option == "--store")
      dest.store = value;
    else if (records && option == "--file-id")
      dest.file = number<std::uint64_t>(value);
    else if (records && option == "--request-id")
      dest.request = number<std::uint64_t>(value);
    else if (records && option == "--parent")
      dest.parent = value == "empty" ? hivedb::Digest{}
                                     : hivedb::parse_digest(value);
#endif
    else if (option == "--first-seq" && !records)
      mapping.first_arrival = number<std::uint64_t>(value);
    else if (option == "--column")
      mapping.columns.push_back(column(value));
    else if (option == "--skip")
      mapping.skip.emplace_back(value);
    else
      throw std::invalid_argument("unknown option for this conversion");
  }
  if (!seen.contains("--delimiter") || !mapping.null_token ||
      (sql && table.empty()))
    throw std::invalid_argument(help);
  const std::filesystem::path path(argv[2]);
  if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path)))
    throw std::invalid_argument("expected a regular input file");
  std::ifstream input(path, std::ios::binary);
  if (!input)
    throw std::runtime_error("cannot open input file");
  const auto data = read(input, mapping);
  if (ticks)
    write_ticks(std::cout, data);
#ifdef HIVEDB_FLATFILE_RECORDS
  else if (records)
    dest.append(data, std::cout);
#endif
  else
    write_sql(std::cout, data,
              command == "postgres" ? Dialect::postgres : Dialect::duckdb,
              table, seen.contains("--temporary"));
  if (!std::cout.flush())
    throw std::runtime_error("could not flush output");
  return 0;
} catch (const std::exception &error) {
  std::cerr << "hive-flatfile: " << error.what() << '\n';
  return 1;
}
