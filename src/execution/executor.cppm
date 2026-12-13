/// \file
/// \brief Volcano-based executor for SELECT, CREATE TABLE, INSERT and DELETE with MVCC & WAL.

export module execution.executor;

import std;
export import execution.index_manager;
export import execution.volcano;
export import sql.ast;
export import sql.select_query;
export import storage.buffer_pool;
export import storage.page_source;
export import storage.table_catalog;
export import storage.transaction;
export import storage.tuple;
export import storage.wal;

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
  bool used_index{false};
};

/// \brief Runtime failure while reading, modifying or evaluating a query.
struct ExecutionError {
  std::string message;
};

using ExecutionResult = std::expected<ResultSet, ExecutionError>;

/// \brief Optional engine services attached to an `Executor` for DML/DDL, indexing, MVCC & WAL.
struct ExecutionContext {
  storage::TableCatalog* catalog{nullptr};
  IndexManager* indexes{nullptr};
  storage::TransactionManager* tx_manager{nullptr};
  storage::Wal* wal{nullptr};
};

/// \brief Runs SELECT, CREATE TABLE, INSERT and DELETE plans via the Volcano model.
class Executor {
  public:
  Executor(storage::BufferPool& pool, storage::PageSource& source);
  Executor(storage::BufferPool& pool, storage::PageSource& source, ExecutionContext context);

  /// \brief Executes a typed SELECT using Volcano operators (`IndexScan`/`SeqScan` -> `Filter` ->
  /// `Project`).
  [[nodiscard]] auto execute(const sql::SelectPlan& plan,
                             std::optional<storage::TxID> active_xid = std::nullopt)
      -> ExecutionResult;

  /// \brief Executes `CREATE TABLE`, registering the schema and initializing its relation & index.
  [[nodiscard]] auto execute_create_table(const sql::CreateTableStmt& stmt)
      -> std::expected<std::string, ExecutionError>;

  /// \brief Executes single-row or bulk `INSERT INTO ... VALUES ...` atomically with MVCC + WAL.
  [[nodiscard]] auto execute_insert(const sql::InsertStmt& stmt,
                                    std::optional<storage::TxID> active_xid = std::nullopt,
                                    const std::atomic<bool>* cancel_flag = nullptr)
      -> std::expected<std::size_t, ExecutionError>;

  /// \brief Executes `DELETE FROM ... [WHERE ...]` via Volcano scan + MVCC `xmax` + WAL.
  [[nodiscard]] auto execute_delete(sql::DeleteStmt& stmt,
                                    std::optional<storage::TxID> active_xid = std::nullopt)
      -> std::expected<std::size_t, ExecutionError>;

  /// \brief Access to the attached execution context.
  [[nodiscard]] auto context() const noexcept -> const ExecutionContext& { return context_; }

  private:
  // NOLINTBEGIN(cppcoreguidelines-avoid-const-or-ref-data-members)
  storage::BufferPool& pool_;
  storage::PageSource& source_;
  // NOLINTEND(cppcoreguidelines-avoid-const-or-ref-data-members)
  ExecutionContext context_{};
};

}  // namespace kravidb::execution
