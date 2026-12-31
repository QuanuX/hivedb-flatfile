// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include <hivedb/flatfile.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <istream>
#include <map>
#include <ostream>
#include <set>
#include <stdexcept>
#include <utility>

namespace hivedb::flatfile {
namespace {
using Text = std::string_view;
using U = std::uint64_t;
using I = std::int64_t;
constexpr std::size_t max_bytes = 64ULL << 20, max_record = 1ULL << 20;
constexpr std::size_t max_columns = 256, max_cells = 1'000'000;

[[noreturn]] void invalid(Text message) {
  throw std::invalid_argument(std::string(message));
}
[[noreturn]] void reject(U line, Text message) {
  throw std::invalid_argument("line " + std::to_string(line) + ": " +
                              std::string(message));
}

// Reject overlong forms, surrogate code points, embedded NULs and incomplete
// sequences.
bool utf8(Text s) {
  std::size_t i = 0;
  while (i < s.size()) {
    unsigned a = static_cast<unsigned char>(s[i++]);
    if (!a)
      return false;
    if (a < 128)
      continue;
    if (a < 0xc2 || a > 0xf4)
      return false;
    const unsigned n = a < 0xe0 ? 1 : a < 0xf0 ? 2 : 3;
    if (s.size() - i < n)
      return false;
    const unsigned second = static_cast<unsigned char>(s[i]);
    if ((a == 0xe0 && second < 0xa0) || (a == 0xed && second >= 0xa0) ||
        (a == 0xf0 && second < 0x90) || (a == 0xf4 && second >= 0x90))
      return false;
    for (unsigned j = 0; j < n; ++j)
      if ((static_cast<unsigned char>(s[i++]) & 0xc0) != 0x80)
        return false;
  }
  return true;
}

struct Field {
  std::string value;
  bool quoted;
};

struct Input {
  Text data;
  U line = 1;

  std::vector<Field> next(char delim) {
    std::vector<Field> fields;
    const auto start = line;
    const auto bytes = data.size();
    auto consume = [&]() {
      if (bytes - data.size() >= max_record)
        reject(start, "record size limit");
      const char c = data.front();
      data.remove_prefix(1);
      if (c == '\n')
        ++line;
      return c;
    };
    for (;;) {
      if (fields.size() == max_columns)
        reject(start, "too many columns");
      auto &field = fields.emplace_back(std::string{}, data.starts_with('"'));
      auto &value = field.value;
      if (field.quoted) {
        consume();
        for (;;) {
          if (data.empty())
            reject(start, "unterminated quoted field");
          char c = consume();
          if (c == '"') {
            if (!data.starts_with('"'))
              break;
            consume();
          }
          value.push_back(c);
        }
      } else {
        while (!data.empty() && data.front() != delim && data.front() != '\n' &&
               data.front() != '\r') {
          const char c = consume();
          if (c == '"')
            reject(start, "quote inside unquoted field");
          value.push_back(c);
        }
      }
      if (!utf8(value))
        reject(start, "invalid UTF-8 or NUL");
      if (data.empty())
        return fields;
      const char boundary = consume();
      if (boundary == delim)
        continue;
      if (boundary == '\n')
        return fields;
      if (boundary == '\r' && data.starts_with('\n')) {
        consume();
        return fields;
      }
      reject(start, "expected delimiter or LF/CRLF record boundary");
    }
  }
};

void identifier(Text name) {
  if (name.empty() || name.size() > 63 || name.front() < 'a' ||
      name.front() > 'z' ||
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") !=
          Text::npos)
    invalid("expected lowercase SQL identifier (1..63 characters)");
}

// Check syntax without converting a coefficient, exponent or sign. The
// original field (including insignificant zeroes) is the durable value.
bool decimal(Text s) {
  auto sign = [&] {
    if (s.starts_with('+') || s.starts_with('-'))
      s.remove_prefix(1);
  };
  auto digits = [&] {
    const auto before = s.size();
    while (!s.empty() && s.front() >= '0' && s.front() <= '9')
      s.remove_prefix(1);
    return before != s.size();
  };
  sign();
  const bool whole = digits();
  if (s.starts_with('.')) {
    s.remove_prefix(1);
    if (!digits() && !whole)
      return false;
  } else if (!whole) {
    return false;
  }
  if (s.starts_with('e') || s.starts_with('E')) {
    s.remove_prefix(1);
    sign();
    if (!digits())
      return false;
  }
  return s.empty();
}

void validate(const Mapping &m) {
  if (!m.first_arrival || (m.delimiter != ',' && m.delimiter != '\t') ||
      !m.null_token || !utf8(*m.null_token) ||
      m.null_token->find_first_of("\"\n\r") != Text::npos ||
      m.null_token->find(m.delimiter) != Text::npos)
    invalid("invalid mapping, delimiter, first arrival or null marker");
  if (m.columns.empty() || m.columns.size() + m.skip.size() > max_columns)
    invalid("expected 1..256 mapped or skipped columns");
  std::set<Text> names{"arrival_seq", "source_line", "tableoid", "xmin",
                       "cmin",        "xmax",        "cmax",     "ctid"};
  for (const auto &c : m.columns) {
    identifier(c.target);
    if (!names.insert(c.target).second)
      invalid("reserved or repeated target");
    if (c.type == Type::decimal && decimal(*m.null_token))
      invalid("a decimal quote cannot be the null marker");
    if (c.type < Type::text || c.type > Type::decimal || c.scale > 18 ||
        (c.type != Type::scaled && c.scale))
      invalid("invalid column type or scale");
  }
}

std::vector<std::size_t> bind(const Mapping &m,
                              const std::vector<Field> &header) {
  std::map<Text, std::size_t> available;
  for (std::size_t i = 0; i < header.size(); ++i) {
    const auto &name = header[i].value;
    if (name.empty() || !available.emplace(name, i).second)
      reject(1, "empty or duplicate source name");
  }
  const auto take = [&](Text name) {
    auto node = available.extract(name);
    if (node.empty())
      reject(1, "missing or repeated source mapping");
    return node.mapped();
  };
  std::vector<std::size_t> positions;
  for (const auto &c : m.columns)
    positions.push_back(take(c.source));
  for (const auto &ignored : m.skip)
    take(ignored);
  if (!available.empty())
    reject(1, "unmapped source column");
  return positions;
}

unsigned places(const Column &c) {
  switch (c.type) {
  case Type::s:
    return 9;
  case Type::ms:
    return 6;
  case Type::us:
    return 3;
  case Type::scaled:
    return c.scale;
  default:
    return 0;
  }
}

// Parse the decimal representation directly. Neither floating point nor
// implicit rounding is permitted for nanoseconds or the signed tick projection.
I integer(Text text, unsigned scale) {
  const bool negative = text.starts_with('-');
  if (negative)
    text.remove_prefix(1);
  const U limit = U(INT64_MAX) + U(negative);
  const auto dot = text.find('.');
  auto whole = text.substr(0, dot);
  auto fraction = dot == Text::npos ? Text{} : text.substr(dot + 1);
  if (whole.empty() || (dot != Text::npos && fraction.empty()) ||
      fraction.size() > scale)
    invalid("invalid precision");
  U magnitude = 0;
  auto digit = [&](char c) {
    if (c < '0' || c > '9')
      invalid("expected a decimal number");
    const U value = c - '0';
    if (magnitude > (limit - value) / 10)
      invalid("signed 64-bit overflow");
    magnitude = magnitude * 10 + value;
  };
  for (char c : whole)
    digit(c);
  for (char c : fraction)
    digit(c);
  for (auto i = fraction.size(); i < scale; ++i)
    digit('0');
  if (magnitude > U(INT64_MAX))
    return INT64_MIN;
  return negative ? -static_cast<I>(magnitude) : static_cast<I>(magnitude);
}

unsigned nibble(char ch) {
  if (ch >= '0' && ch <= '9')
    return ch - '0';
  if (ch >= 'a' && ch <= 'f')
    return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F')
    return ch - 'A' + 10;
  invalid("invalid hexadecimal byte");
}
Cell convert(const Column &column, Field &field, Text null_token) {
  const auto &value = field.value;
  if (!field.quoted && value == null_token) {
    if (!column.nullable)
      invalid("null in a required field");
    return std::monostate{};
  }
  switch (column.type) {
  case Type::decimal:
    if (!decimal(value))
      invalid("expected a decimal quote");
    return std::move(field.value);
  case Type::text:
    return std::move(field.value);
  case Type::hex: {
    Bytes bytes;
    if (value.size() % 2)
      invalid("odd-length hexadecimal field");
    bytes.reserve(value.size() / 2);
    for (std::size_t i = 0; i < value.size(); i += 2)
      bytes.push_back(static_cast<std::uint8_t>(nibble(value[i]) * 16 +
                                                nibble(value[i + 1])));
    return bytes;
  }
  case Type::u64: {
    U n = 0;
    const auto end = value.data() + value.size();
    auto [p, error] = std::from_chars(value.data(), end, n);
    if (p != end || error != std::errc{})
      invalid("expected an unsigned 64-bit integer");
    return n;
  }
  default:
    return integer(value, places(column));
  }
}

std::string sql_type(Type type, bool pg) {
  switch (type) {
  case Type::decimal:
  case Type::text:
    return "TEXT";
  case Type::hex:
    return pg ? "BYTEA" : "BLOB";
  case Type::u64:
    return pg ? "NUMERIC(20,0)" : "UBIGINT";
  default:
    return "BIGINT";
  }
}

std::string encoded(Text bytes, bool text, bool pg) {
  // Neither raw input bytes nor user-supplied SQL expressions enter the script.
  constexpr char digits[] = "0123456789abcdef";
  std::string sql;
  if (text)
    sql += pg ? "convert_from(" : "decode(";
  sql += pg ? "decode('" : "unhex('";
  for (unsigned char byte : bytes) {
    sql.push_back(digits[byte >> 4]);
    sql.push_back(digits[byte & 15]);
  }
  sql += pg ? "','hex')" : "')";
  if (text)
    sql += pg ? ",'UTF8')" : ")";
  return sql;
}

std::string sql_value(const Cell &cell, bool pg) {
  if (const auto n = std::get_if<I>(&cell))
    return std::to_string(*n);
  if (const auto n = std::get_if<U>(&cell))
    return std::to_string(*n);
  if (const auto s = std::get_if<std::string>(&cell))
    return encoded(*s, true, pg);
  if (const auto bytes = std::get_if<Bytes>(&cell))
    return encoded(bytes->empty()
                       ? Text{}
                       : Text(reinterpret_cast<const char *>(bytes->data()),
                              bytes->size()),
                   false, pg);
  return "NULL";
}
void emit(std::ostream &out, Text value) {
  out.write(value.data(), static_cast<std::streamsize>(value.size()));
  if (!out)
    throw std::runtime_error("output error");
}
} // namespace

Batch read(std::istream &stream, const Mapping &m) {
  validate(m);
  std::string bytes;
  std::array<char, 65536> block;
  while (stream.read(block.data(), block.size()) || stream.gcount()) {
    const auto size = static_cast<std::size_t>(stream.gcount());
    if (size > max_bytes - bytes.size())
      invalid("file exceeds 64 MiB");
    bytes.append(block.data(), size);
  }
  if (!stream.eof() || stream.bad())
    throw std::runtime_error("input error");
  Input input{bytes};
  if (input.data.starts_with("\xef\xbb\xbf"))
    input.data.remove_prefix(3);
  if (input.data.empty())
    reject(1, "missing header");
  const auto header = input.next(m.delimiter);
  auto positions = bind(m, header);
  Batch batch;
  batch.columns_ = m.columns;
  while (!input.data.empty()) {
    const U line = input.line;
    if (batch.rows_.size() == max_cells / positions.size())
      reject(line, "mapped cell limit");
    if (batch.rows_.size() > UINT64_MAX - m.first_arrival)
      reject(line, "arrival sequence overflow");
    auto fields = input.next(m.delimiter);
    if (fields.size() != header.size())
      reject(line, "source width does not match header");
    Row row{m.first_arrival + batch.rows_.size(), line, {}};
    row.values.reserve(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
      try {
        row.values.push_back(
            convert(m.columns[i], fields[positions[i]], *m.null_token));
      } catch (const std::invalid_argument &e) {
        reject(line, m.columns[i].target + ": " + e.what());
      }
    }
    batch.rows_.push_back(std::move(row));
  }
  if (batch.rows_.empty())
    reject(input.line, "no data rows");
  return batch;
}

void write_sql(std::ostream &out, const Batch &batch, Dialect dialect,
               Text table, bool temporary) {
  identifier(table);
  if (dialect != Dialect::postgres && dialect != Dialect::duckdb)
    invalid("unknown dialect");
  if (batch.rows().empty())
    invalid("empty batch");
  const bool pg = dialect == Dialect::postgres;
  const std::string name = "\"" + std::string(table) + "\"";
  std::string schema = "BEGIN TRANSACTION;\nCREATE ";
  if (temporary)
    schema += "TEMPORARY ";
  schema += "TABLE " + name + " (\n  \"arrival_seq\" " +
            sql_type(Type::u64, pg) +
            " PRIMARY KEY,\n  \"source_line\" BIGINT NOT NULL";
  for (const auto &c : batch.columns())
    schema += ",\n  \"" + c.target + "\" " + sql_type(c.type, pg) +
              (c.nullable ? "" : " NOT NULL");
  emit(out, schema + "\n);\n");
  std::size_t count = 0, size = 0;
  for (const auto &r : batch.rows()) {
    if (count >= 1024 || size >= (1ULL << 20)) {
      emit(out, ";\n");
      count = size = 0;
    }
    if (!count)
      emit(out, "INSERT INTO " + name + " VALUES\n");
    else
      emit(out, ",\n");
    std::string tuple = "(" + std::to_string(r.arrival_seq) + "," +
                        std::to_string(r.source_line);
    for (const auto &value : r.values)
      tuple += "," + sql_value(value, pg);
    tuple += ")";
    emit(out, tuple);
    ++count;
    size += tuple.size();
  }
  emit(out, ";\nCOMMIT;\n");
}

void write_ticks(std::ostream &out, const Batch &batch) {
  if (batch.rows().empty() || batch.rows().size() > 32768)
    invalid("expected 1..32768 ticks");
  const auto cols = batch.columns();
  for (const auto &c : cols)
    if (c.type == Type::decimal)
      invalid("integer ticks cannot preserve a decimal quote. Use records or SQL");
  if (cols.size() != 3)
    invalid("expected three tick columns");
  std::array<std::size_t, 3> positions{};
  for (std::size_t i = 0; i < cols.size(); ++i) {
    auto &c = cols[i];
    bool clock = c.type == Type::ns || c.type == Type::us ||
                 c.type == Type::ms || c.type == Type::s;
    if (c.nullable)
      invalid("tick fields must be required");
    if (c.target == "ingress_ns" && clock)
      positions[0] = i;
    else if (c.target == "exchange_ns" && clock)
      positions[1] = i;
    else if (c.target == "value" &&
             (c.type == Type::i64 || c.type == Type::scaled))
      positions[2] = i;
    else
      invalid("expected clock fields ingress_ns, exchange_ns and signed value");
  }
  for (const auto &r : batch.rows()) {
    auto text = std::to_string(r.arrival_seq);
    for (auto pos : positions)
      text += "," + std::to_string(std::get<I>(r.values[pos]));
    emit(out, text + "\n");
  }
}
} // namespace hivedb::flatfile
