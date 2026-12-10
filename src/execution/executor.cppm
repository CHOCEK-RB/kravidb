/// \file
/// \brief Executes a typed SELECT plan over a disk-backed heap file.

export module execution.executor;

import std;
export import sql.select_query;
export import storage.buffer_pool;
export import storage.page_source;
export import storage.table_catalog;
export import storage.tuple;

export namespace kravidb::execution {

/// \brief One output column.
struct ResultColumn {
  std::string name;
  storage::ColumnType type{storage::ColumnType::Int};
};

/// \brief Materialized rows of one SELECT.
struct ResultSet {
  std::vector<ResultColumn> columns;
  std::vector<std::vector<storage::Field>> rows;
  std::size_t scanned{0};
  double elapsed_ms{0.0};
};

/// \brief Runtime failure while reading or evaluating a query.
struct ExecutionError {
  std::string message;
};

using ExecutionResult = std::expected<ResultSet, ExecutionError>;

/// \brief Runs SELECT plans against the relation files and the buffer pool.
class Executor {
  public:
  Executor(storage::BufferPool& pool, storage::PageSource& source);

  /// \brief Scans, filters and projects one plan.
  [[nodiscard]] auto execute(const sql::SelectPlan& plan) -> ExecutionResult;

  private:
  // NOLINTBEGIN(cppcoreguidelines-avoid-const-or-ref-data-members)
  storage::BufferPool& pool_;
  storage::PageSource& source_;
  // NOLINTEND(cppcoreguidelines-avoid-const-or-ref-data-members)
};

}  // namespace kravidb::execution
