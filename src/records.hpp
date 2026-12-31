// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <hivedb/flatfile.hpp>
#include <hivedb/records.hpp>
#include <filesystem>
#include <ostream>
#include <stdexcept>

namespace {
struct RecordDestination {
  std::filesystem::path store;
  std::uint64_t file{}, request{};
  std::optional<hivedb::Digest> parent;

  void append(const hivedb::flatfile::Batch &data, std::ostream &out) const {
    using hivedb::flatfile::Type;
    if (store.empty() || !file || !request || !parent)
      throw std::invalid_argument(
          "records requires --store, --file-id, --parent and --request-id");
    if (data.rows().empty() || data.rows().size() > hivedb::max_batch_rows)
      throw std::invalid_argument("expected 1..32768 records");

    std::optional<std::size_t> ingress, exchange;
    std::vector<std::size_t> positions;
    const auto columns = data.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
      const auto &c = columns[i];
      const bool clock = c.type == Type::ns || c.type == Type::us ||
                         c.type == Type::ms || c.type == Type::s;
      if (c.target == "ingress_ns" || c.target == "exchange_ns") {
        if (!clock || (c.target == "ingress_ns" && c.nullable))
          throw std::invalid_argument("invalid record clock mapping");
        (c.target == "ingress_ns" ? ingress : exchange) = i;
      } else if (c.type == Type::decimal || c.type == Type::text) {
        positions.push_back(i);
      } else {
        throw std::invalid_argument("record fields require decimal or text");
      }
    }
    if (!ingress || positions.empty())
      throw std::invalid_argument("map ingress_ns and at least one record field");

    // Record payloads are views. Keep their storage stable until the entire
    // validated batch has been submitted as a single idempotent request.
    std::vector<std::string> payloads;
    std::vector<hivedb::Record> records;
    payloads.reserve(data.rows().size());
    records.reserve(data.rows().size());
    std::vector<hivedb::WideField> fields;
    fields.reserve(positions.size());
    for (const auto &row : data.rows()) {
      fields.clear();
      for (std::size_t i = 0; i < positions.size(); ++i) {
        const auto &value = row.values[positions[i]];
        if (const auto *s = std::get_if<std::string>(&value))
          fields.push_back({i + 1, *s});
      }
      std::optional<std::int64_t> exchange_ns;
      if (exchange) {
        if (const auto *ns = std::get_if<std::int64_t>(&row.values[*exchange]))
          exchange_ns = *ns;
      }
      payloads.push_back(hivedb::encode_wide(positions.size(), fields));
      records.push_back({hivedb::RecordKind::wide,
                         std::get<std::int64_t>(row.values[*ingress]),
                         exchange_ns, payloads.back()});
    }
    const auto r = hivedb::append_records(store, file, *parent, request, records);
    out << "committed file_id=" << file << " request_id=" << request
        << " generation=" << r.generation << " first_seq=" << r.first_seq
        << " last_seq=" << r.last_seq << " root=" << hivedb::hex(r.root)
        << '\n';
  }
};
} // namespace
