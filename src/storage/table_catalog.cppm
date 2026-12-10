/// \file
/// \brief Minimal table catalog loaded from a tab-separated metadata file.

export module storage.table_catalog;

import std;
export import storage.relation_file;

export namespace kravidb::storage {

/// \brief Logical column type exposed to the SQL front end.
enum class ColumnType : std::uint8_t {
  Int,
  Float,
  Varchar,
  Boolean,
};

/// \brief Metadata of one column.
struct ColumnMeta {
  std::string name;
  std::uint16_t ordinal{0};
  ColumnType type{ColumnType::Int};
  bool primary_key{false};
};

/// \brief Metadata of one table and its physical relation.
struct TableMeta {
  std::string name;
  std::uint32_t relation{0};
  std::vector<ColumnMeta> columns;
  std::unordered_map<std::string, std::uint16_t> column_index;

  /// \brief Looks up a column by name in O(1) average.
  [[nodiscard]] auto column(std::string_view column_name) const -> const ColumnMeta* {
    const auto position = column_index.find(std::string{column_name});
    if (position == column_index.end()) {
      return nullptr;
    }
    return &columns.at(position->second);
  }
};

/// \brief Immutable in-memory catalog of user tables.
class TableCatalog {
  public:
  /// \brief Parses a catalog from TSV text.
  ///
  /// Each non-comment line is `table<TAB>relation<TAB>column:type[:pk]...`.
  [[nodiscard]] static auto parse(std::string_view text)
      -> std::expected<TableCatalog, std::string>;

  /// \brief Loads and parses a catalog file.
  [[nodiscard]] static auto load(const std::filesystem::path& path)
      -> std::expected<TableCatalog, std::string>;

  /// \brief Looks up a table by name in O(1) average.
  [[nodiscard]] auto table(std::string_view name) const -> const TableMeta*;

  /// \brief Tables in catalog order.
  [[nodiscard]] auto tables() const noexcept -> const std::vector<TableMeta>& { return tables_; }

  /// \brief Physical relation identity of a table.
  [[nodiscard]] static auto rel_file_node(const TableMeta& table) noexcept -> RelFileNode {
    return RelFileNode{.tablespace = 1, .database = 1, .relation = table.relation};
  }

  private:
  std::vector<TableMeta> tables_;
  std::unordered_map<std::string, std::size_t> by_name_;
};

namespace detail {

[[nodiscard]] inline auto trim(std::string_view value) -> std::string_view {
  const auto first = value.find_first_not_of(" \t\r");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = value.find_last_not_of(" \t\r");
  return value.substr(first, last - first + 1);
}

[[nodiscard]] inline auto split(std::string_view value, char separator)
    -> std::vector<std::string_view> {
  std::vector<std::string_view> parts;
  std::size_t start = 0;
  while (true) {
    const auto position = value.find(separator, start);
    if (position == std::string_view::npos) {
      parts.push_back(value.substr(start));
      return parts;
    }
    parts.push_back(value.substr(start, position - start));
    start = position + 1;
  }
}

[[nodiscard]] inline auto parse_type(std::string_view text) -> std::optional<ColumnType> {
  std::string upper{text};
  std::ranges::transform(upper, upper.begin(), [](char character) -> char {
    return static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
  });
  if (upper == "INT") {
    return ColumnType::Int;
  }
  if (upper == "FLOAT") {
    return ColumnType::Float;
  }
  if (upper == "VARCHAR") {
    return ColumnType::Varchar;
  }
  if (upper == "BOOLEAN") {
    return ColumnType::Boolean;
  }
  return std::nullopt;
}

[[nodiscard]] inline auto parse_relation(std::string_view text) -> std::optional<std::uint32_t> {
  std::uint32_t value{0};
  const auto result = std::from_chars(text.begin(), text.end(), value);
  if (static_cast<int>(result.ec) != 0 || result.ptr != text.end() || value == 0) {
    return std::nullopt;
  }
  return value;
}

}  // namespace detail

inline auto TableCatalog::parse(std::string_view text) -> std::expected<TableCatalog, std::string> {
  TableCatalog catalog;
  std::unordered_set<std::uint32_t> relations;
  std::size_t line_number = 0;

  for (const auto& raw_line : detail::split(text, '\n')) {
    ++line_number;
    const auto line = detail::trim(raw_line);
    if (line.empty() || line.starts_with('#')) {
      continue;
    }

    const auto fields = detail::split(line, '\t');
    if (fields.size() < 3) {
      return std::unexpected{"line " + std::to_string(line_number) +
                             ": expected table, relation and at least one column"};
    }

    TableMeta table;
    table.name = std::string{fields.at(0)};
    if (table.name.empty()) {
      return std::unexpected{"line " + std::to_string(line_number) + ": empty table name"};
    }
    if (catalog.by_name_.contains(table.name)) {
      return std::unexpected{"line " + std::to_string(line_number) + ": duplicate table '" +
                             table.name + "'"};
    }

    const auto relation = detail::parse_relation(fields.at(1));
    if (!relation) {
      return std::unexpected{"line " + std::to_string(line_number) + ": invalid relation id '" +
                             std::string{fields.at(1)} + "'"};
    }
    if (!relations.insert(*relation).second) {
      return std::unexpected{"line " + std::to_string(line_number) + ": duplicate relation id " +
                             std::to_string(*relation)};
    }
    table.relation = *relation;

    std::uint16_t ordinal = 0;
    std::size_t primary_keys = 0;
    for (std::size_t index = 2; index < fields.size(); ++index) {
      const auto parts = detail::split(fields.at(index), ':');
      if (parts.size() < 2 || parts.size() > 3) {
        return std::unexpected{"line " + std::to_string(line_number) +
                               ": column must be name:TYPE[:pk]"};
      }

      ColumnMeta column;
      column.name = std::string{parts.at(0)};
      column.ordinal = ordinal;
      if (column.name.empty()) {
        return std::unexpected{"line " + std::to_string(line_number) + ": empty column name"};
      }
      if (table.column_index.contains(column.name)) {
        return std::unexpected{"line " + std::to_string(line_number) + ": duplicate column '" +
                               column.name + "'"};
      }

      const auto type = detail::parse_type(parts.at(1));
      if (!type) {
        return std::unexpected{"line " + std::to_string(line_number) + ": invalid type '" +
                               std::string{parts.at(1)} + "'"};
      }
      column.type = *type;

      if (parts.size() == 3) {
        if (parts.at(2) != "pk") {
          return std::unexpected{"line " + std::to_string(line_number) +
                                 ": expected 'pk' as column flag"};
        }
        column.primary_key = true;
        ++primary_keys;
      }

      if (!table.column_index.try_emplace(column.name, ordinal).second) {
        return std::unexpected{"line " + std::to_string(line_number) + ": duplicate column '" +
                               column.name + "'"};
      }
      table.columns.push_back(std::move(column));
      ++ordinal;
    }

    if (primary_keys > 1) {
      return std::unexpected{"line " + std::to_string(line_number) +
                             ": table has more than one primary key"};
    }

    const auto position = catalog.tables_.size();
    catalog.by_name_.try_emplace(table.name, position);
    catalog.tables_.push_back(std::move(table));
  }

  if (catalog.tables_.empty()) {
    return std::unexpected{"catalog is empty"};
  }
  return catalog;
}

inline auto TableCatalog::load(const std::filesystem::path& path)
    -> std::expected<TableCatalog, std::string> {
  std::ifstream input{path};
  if (!input) {
    return std::unexpected{"cannot open catalog '" + path.string() + "'"};
  }
  const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
  return parse(text);
}

inline auto TableCatalog::table(std::string_view name) const -> const TableMeta* {
  const auto position = by_name_.find(std::string{name});
  if (position == by_name_.end()) {
    return nullptr;
  }
  return &tables_.at(position->second);
}

}  // namespace kravidb::storage
