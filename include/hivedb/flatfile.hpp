// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace hivedb::flatfile {
// decimal stores the validated source spelling in std::string. Append new
// enumerators to keep the original mapping codes stable.
enum class Type { text, hex, i64, u64, scaled, ns, us, ms, s, decimal };
enum class Dialect { postgres, duckdb };

struct Column {
  std::string source, target;
  Type type;
  unsigned scale =
      0; // Decimal places stored as integer units, Type::scaled only.
  bool nullable = false;
};

struct Mapping {
  std::vector<Column> columns;
  std::vector<std::string> skip;
  char delimiter = ',';
  std::optional<std::string> null_token;
  std::uint64_t first_arrival = 1;
};

// One unquoted null marker maps to monostate. Empty text and empty bytes are
// values.
using Bytes = std::vector<std::uint8_t>;
using Cell = std::variant<std::monostate, std::int64_t, std::uint64_t,
                          std::string, Bytes>;
struct Row {
  std::uint64_t arrival_seq, source_line;
  std::vector<Cell> values;
};

class Batch {
public:
  [[nodiscard]] std::span<const Column> columns() const & noexcept {
    return columns_;
  }
  [[nodiscard]] std::span<const Row> rows() const & noexcept { return rows_; }
  std::span<const Column> columns() const && = delete;
  std::span<const Row> rows() const && = delete;

private:
  Batch() = default;
  friend Batch read(std::istream &, const Mapping &);
  std::vector<Column> columns_;
  std::vector<Row> rows_;
};

// A complete bounded file is validated before a batch can be emitted.
[[nodiscard]] Batch read(std::istream &input, const Mapping &mapping);
void write_sql(std::ostream &out, const Batch &batch, Dialect dialect,
               std::string_view table, bool temporary = false);
void write_ticks(std::ostream &out, const Batch &batch);
} // namespace hivedb::flatfile
