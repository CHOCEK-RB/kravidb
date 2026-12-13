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

/// \brief Thread-safe catalog of user tables backed by a TSV metadata file.
class TableCatalog {
  public:
  TableCatalog() = default;
  TableCatalog(const TableCatalog&) = delete;
  auto operator=(const TableCatalog&) -> TableCatalog& = delete;
  TableCatalog(TableCatalog&& other) noexcept
      : tables_{std::move(other.tables_)},
        by_name_{std::move(other.by_name_)},
        next_relation_{other.next_relation_},
        path_{std::move(other.path_)} {}
  auto operator=(TableCatalog&& other) noexcept -> TableCatalog& {
    if (this != &other) {
      tables_ = std::move(other.tables_);
      by_name_ = std::move(other.by_name_);
      next_relation_ = other.next_relation_;
      path_ = std::move(other.path_);
    }
    return *this;
  }
  ~TableCatalog() = default;

  /// \brief Parses a catalog from TSV text.
  ///
  /// Each non-comment line is `table<TAB>relation<TAB>column:type[:pk]...`.
  [[nodiscard]] static auto parse(std::string_view text)
      -> std::expected<TableCatalog, std::string>;

  /// \brief Loads and parses a catalog file and binds it for persistence.
  [[nodiscard]] static auto load(const std::filesystem::path& path)
      -> std::expected<TableCatalog, std::string>;

  /// \brief Binds a file path so `create_table` persists updates atomically.
  auto bind_path(std::filesystem::path path) -> void {
    const std::unique_lock lock{*mutex_};
    path_ = std::move(path);
  }

  /// \brief Serializes the catalog to TSV text.
  [[nodiscard]] auto to_tsv() const -> std::string;

  /// \brief Writes the catalog atomically to `path`.
  [[nodiscard]] auto save(const std::filesystem::path& path) const
      -> std::expected<void, std::string>;

  /// \brief Registers a new table, assigning a fresh relation ID if `table.relation == 0`.
  ///
  /// Returns a stable pointer to the stored `TableMeta` (backed by `std::deque`),
  /// or an error string on duplicate name / invalid schema.
  [[nodiscard]] auto create_table(TableMeta table) -> std::expected<const TableMeta*, std::string>;

  /// \brief Looks up a table by name in O(1) average.
  [[nodiscard]] auto table(std::string_view name) const -> const TableMeta*;

  /// \brief Per-relation mutex that serializes write statements on one table.
  ///
  /// Covers the whole check-then-write sequence of an INSERT or DELETE, so page
  /// allocation and primary-key checks cannot interleave between sessions.
  [[nodiscard]] auto write_latch(std::uint32_t relation) -> std::mutex& {
    const std::lock_guard guard{latches_mutex_};
    auto& slot = write_latches_.try_emplace(relation, nullptr).first->second;
    if (slot == nullptr) {
      slot = std::make_unique<std::mutex>();
    }
    return *slot;
  }

  /// \brief Tables in catalog order.
  [[nodiscard]] auto tables() const noexcept -> const std::deque<TableMeta>& { return tables_; }

  /// \brief Physical relation identity of a table.
  [[nodiscard]] static auto rel_file_node(const TableMeta& table) noexcept -> RelFileNode {
    return RelFileNode{.tablespace = 1, .database = 1, .relation = table.relation};
  }

  private:
  [[nodiscard]] auto to_tsv_unlocked() const -> std::string;
  [[nodiscard]] auto save_unlocked(const std::filesystem::path& path) const
      -> std::expected<void, std::string>;

  std::deque<TableMeta> tables_;
  std::unordered_map<std::string, std::size_t> by_name_;
  std::uint32_t next_relation_{1};
  std::optional<std::filesystem::path> path_;
  mutable std::unique_ptr<std::shared_mutex> mutex_{std::make_unique<std::shared_mutex>()};
  std::mutex latches_mutex_;
  std::unordered_map<std::uint32_t, std::unique_ptr<std::mutex>> write_latches_;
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
    catalog.next_relation_ = std::max(catalog.next_relation_, table.relation + 1U);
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
  auto catalog = parse(text);
  if (catalog) {
    catalog->path_ = path;
  }
  return catalog;
}

inline auto TableCatalog::to_tsv_unlocked() const -> std::string {
  auto type_text = [](ColumnType type) -> std::string_view {
    switch (type) {
      case ColumnType::Int:
        return "INT";
      case ColumnType::Float:
        return "FLOAT";
      case ColumnType::Varchar:
        return "VARCHAR";
      case ColumnType::Boolean:
        return "BOOLEAN";
    }
    return "INT";
  };

  std::string out;
  for (const auto& table : tables_) {
    out += table.name;
    out += '\t';
    out += std::to_string(table.relation);
    for (const auto& col : table.columns) {
      out += '\t';
      out += col.name;
      out += ':';
      out += type_text(col.type);
      if (col.primary_key) {
        out += ":pk";
      }
    }
    out += '\n';
  }
  return out;
}

inline auto TableCatalog::to_tsv() const -> std::string {
  const std::shared_lock lock{*mutex_};
  return to_tsv_unlocked();
}

inline auto TableCatalog::save_unlocked(const std::filesystem::path& path) const
    -> std::expected<void, std::string> {
  auto temp = path;
  temp += ".tmp";
  {
    std::ofstream output{temp, std::ios::binary | std::ios::trunc};
    if (!output) {
      return std::unexpected{"cannot open catalog temp file '" + temp.string() + "'"};
    }
    const auto text = to_tsv_unlocked();
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.flush();
    if (!output) {
      return std::unexpected{"failed writing catalog temp file '" + temp.string() + "'"};
    }
  }
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    return std::unexpected{"cannot replace catalog '" + path.string() + "': " + ec.message()};
  }
  return {};
}

inline auto TableCatalog::save(const std::filesystem::path& path) const
    -> std::expected<void, std::string> {
  const std::shared_lock lock{*mutex_};
  return save_unlocked(path);
}

inline auto TableCatalog::create_table(TableMeta table)
    -> std::expected<const TableMeta*, std::string> {
  const std::unique_lock lock{*mutex_};
  if (table.name.empty()) {
    return std::unexpected{"table name cannot be empty"};
  }
  if (by_name_.contains(table.name)) {
    return std::unexpected{"table '" + table.name + "' already exists"};
  }
  if (table.columns.empty()) {
    return std::unexpected{"table must have at least one column"};
  }

  table.column_index.clear();
  std::size_t primary_keys = 0;
  for (std::size_t idx = 0; idx < table.columns.size(); ++idx) {
    auto& col = table.columns.at(idx);
    if (col.name.empty()) {
      return std::unexpected{"column name cannot be empty"};
    }
    col.ordinal = static_cast<std::uint16_t>(idx);
    if (!table.column_index.try_emplace(col.name, col.ordinal).second) {
      return std::unexpected{"duplicate column '" + col.name + "'"};
    }
    if (col.primary_key) {
      ++primary_keys;
    }
  }
  if (primary_keys > 1) {
    return std::unexpected{"table has more than one primary key"};
  }

  if (table.relation == 0) {
    table.relation = next_relation_;
  }
  next_relation_ = std::max(next_relation_, table.relation + 1U);

  const auto position = tables_.size();
  by_name_.try_emplace(table.name, position);
  tables_.push_back(std::move(table));

  if (path_.has_value()) {
    if (auto saved = save_unlocked(*path_); !saved) {
      by_name_.erase(tables_.back().name);
      tables_.pop_back();
      return std::unexpected{saved.error()};
    }
  }
  return &tables_.at(position);
}

inline auto TableCatalog::table(std::string_view name) const -> const TableMeta* {
  const std::shared_lock lock{*mutex_};
  const auto position = by_name_.find(std::string{name});
  if (position == by_name_.end()) {
    return nullptr;
  }
  return &tables_.at(position->second);
}

}  // namespace kravidb::storage
