/// \file
/// \brief Volcano-based disk executor for SELECT, CREATE TABLE, INSERT and DELETE.

module execution.executor;

import std;
import sql.ast;
import sql.select_analyzer;
import storage.file_wal;
import storage.heap_file;
import storage.row_id;

namespace kravidb::execution {
namespace {

[[nodiscard]] auto as_double(const storage::Field& field) -> std::optional<double> {
  if (const auto* integer = std::get_if<std::int64_t>(&field)) {
    return static_cast<double>(*integer);
  }
  if (const auto* real = std::get_if<double>(&field)) {
    return *real;
  }
  return std::nullopt;
}

template <typename T>
[[nodiscard]] auto compare_values(const T& left, const T& right, sql::BinaryOp operation) -> bool {
  switch (operation) {
    case sql::BinaryOp::eq:
      return left == right;
    case sql::BinaryOp::ne:
      return left != right;
    case sql::BinaryOp::lt:
      return left < right;
    case sql::BinaryOp::le:
      return left <= right;
    case sql::BinaryOp::gt:
      return left > right;
    case sql::BinaryOp::ge:
      return left >= right;
    case sql::BinaryOp::and_:
    case sql::BinaryOp::or_:
    case sql::BinaryOp::is_null:
    case sql::BinaryOp::is_not_null:
      throw std::runtime_error{"unsupported comparison operator"};
  }
  throw std::runtime_error{"unsupported comparison operator"};
}

[[nodiscard]] auto compare(const storage::Field& left, const storage::Field& right,
                           sql::BinaryOp operation) -> bool {
  if (const auto* left_integer = std::get_if<std::int64_t>(&left)) {
    if (const auto* right_integer = std::get_if<std::int64_t>(&right)) {
      return compare_values(*left_integer, *right_integer, operation);
    }
  }

  const auto left_real = as_double(left);
  const auto right_real = as_double(right);
  if (left_real && right_real) {
    return compare_values(*left_real, *right_real, operation);
  }

  if (const auto* left_text = std::get_if<std::string>(&left)) {
    if (const auto* right_text = std::get_if<std::string>(&right)) {
      return compare_values(*left_text, *right_text, operation);
    }
  }

  if (const auto* left_boolean = std::get_if<bool>(&left)) {
    if (const auto* right_boolean = std::get_if<bool>(&right)) {
      return compare_values(*left_boolean, *right_boolean, operation);
    }
  }

  throw std::runtime_error{"comparison of incompatible types"};
}

[[nodiscard]] auto to_boolean(const storage::Field& field) -> bool {
  if (const auto* value = std::get_if<bool>(&field)) {
    return *value;
  }
  throw std::runtime_error{"expected a boolean expression"};
}

[[nodiscard]] auto evaluate(const sql::SelectExpr& expression, const storage::Tuple& tuple)
    -> storage::Field {
  switch (expression.kind) {
    case sql::SelectExprKind::column:
      if (expression.ordinal >= tuple.fields().size()) {
        throw std::runtime_error{"column ordinal is outside the tuple"};
      }
      return tuple.fields().at(expression.ordinal);
    case sql::SelectExprKind::literal:
      return expression.literal;
    case sql::SelectExprKind::binary:
      break;
  }

  if (expression.left == nullptr || expression.right == nullptr) {
    throw std::runtime_error{"incomplete binary expression"};
  }
  switch (expression.op) {
    case sql::BinaryOp::and_:
      return to_boolean(evaluate(*expression.left, tuple)) &&
             to_boolean(evaluate(*expression.right, tuple));
    case sql::BinaryOp::or_:
      return to_boolean(evaluate(*expression.left, tuple)) ||
             to_boolean(evaluate(*expression.right, tuple));
    default:
      return compare(evaluate(*expression.left, tuple), evaluate(*expression.right, tuple),
                     expression.op);
  }
}

struct KeyRange {
  index::Key low{std::numeric_limits<index::Key>::min()};
  index::Key high{std::numeric_limits<index::Key>::max()};
};

[[nodiscard]] auto flip_op(sql::BinaryOp op) -> sql::BinaryOp {
  switch (op) {
    case sql::BinaryOp::lt:
      return sql::BinaryOp::gt;
    case sql::BinaryOp::le:
      return sql::BinaryOp::ge;
    case sql::BinaryOp::gt:
      return sql::BinaryOp::lt;
    case sql::BinaryOp::ge:
      return sql::BinaryOp::le;
    default:
      return op;
  }
}

[[nodiscard]] auto range_for_comparison(sql::BinaryOp op, index::Key value)
    -> std::optional<KeyRange> {
  constexpr auto k_min = std::numeric_limits<index::Key>::min();
  constexpr auto k_max = std::numeric_limits<index::Key>::max();
  switch (op) {
    case sql::BinaryOp::eq:
      return KeyRange{.low = value, .high = value};
    case sql::BinaryOp::ge:
      return KeyRange{.low = value, .high = k_max};
    case sql::BinaryOp::gt:
      if (value == k_max) {
        return KeyRange{.low = 1, .high = 0};  // empty
      }
      return KeyRange{.low = value + 1, .high = k_max};
    case sql::BinaryOp::le:
      return KeyRange{.low = k_min, .high = value};
    case sql::BinaryOp::lt:
      if (value == k_min) {
        return KeyRange{.low = 1, .high = 0};  // empty
      }
      return KeyRange{.low = k_min, .high = value - 1};
    default:
      return std::nullopt;
  }
}

[[nodiscard]] auto extract_pk_range(const sql::SelectExpr* expr, std::uint16_t pk_ordinal)
    -> std::optional<KeyRange> {
  if (expr == nullptr || expr->kind != sql::SelectExprKind::binary) {
    return std::nullopt;
  }
  if (expr->op == sql::BinaryOp::and_) {
    const auto lhs = extract_pk_range(expr->left.get(), pk_ordinal);
    const auto rhs = extract_pk_range(expr->right.get(), pk_ordinal);
    if (lhs.has_value() && rhs.has_value()) {
      return KeyRange{
          .low = std::max(lhs->low, rhs->low),
          .high = std::min(lhs->high, rhs->high),
      };
    }
    return lhs.has_value() ? lhs : rhs;
  }
  if (expr->left == nullptr || expr->right == nullptr) {
    return std::nullopt;
  }

  if (expr->left->kind == sql::SelectExprKind::column && expr->left->ordinal == pk_ordinal &&
      expr->right->kind == sql::SelectExprKind::literal) {
    if (const auto* val = std::get_if<std::int64_t>(&expr->right->literal)) {
      return range_for_comparison(expr->op, *val);
    }
  }
  if (expr->right->kind == sql::SelectExprKind::column && expr->right->ordinal == pk_ordinal &&
      expr->left->kind == sql::SelectExprKind::literal) {
    if (const auto* val = std::get_if<std::int64_t>(&expr->left->literal)) {
      return range_for_comparison(flip_op(expr->op), *val);
    }
  }
  return std::nullopt;
}

[[nodiscard]] auto parse_column_type(std::string_view name) -> std::optional<storage::ColumnType> {
  std::string upper{name};
  std::ranges::transform(upper, upper.begin(), [](char ch) -> char {
    return static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  });
  if (upper == "INT" || upper == "INTEGER" || upper == "BIGINT") {
    return storage::ColumnType::Int;
  }
  if (upper == "FLOAT" || upper == "DOUBLE" || upper == "REAL") {
    return storage::ColumnType::Float;
  }
  if (upper == "VARCHAR" || upper == "TEXT" || upper == "STRING") {
    return storage::ColumnType::Varchar;
  }
  if (upper == "BOOLEAN" || upper == "BOOL") {
    return storage::ColumnType::Boolean;
  }
  return std::nullopt;
}

[[nodiscard]] auto convert_literal(const sql::Literal& lit, storage::ColumnType expected)
    -> std::expected<storage::Field, ExecutionError> {
  switch (expected) {
    case storage::ColumnType::Int:
      if (const auto* val = std::get_if<std::int64_t>(&lit.value)) {
        return storage::Field{*val};
      }
      return std::unexpected{ExecutionError{"expected INT literal"}};
    case storage::ColumnType::Float:
      if (const auto* val = std::get_if<std::int64_t>(&lit.value)) {
        return storage::Field{static_cast<double>(*val)};
      }
      if (const auto* dec = std::get_if<sql::DecimalLiteral>(&lit.value)) {
        try {
          return storage::Field{std::stod(dec->text)};
        } catch (const std::exception&) {
          return std::unexpected{ExecutionError{"invalid FLOAT literal '" + dec->text + "'"}};
        }
      }
      return std::unexpected{ExecutionError{"expected FLOAT literal"}};
    case storage::ColumnType::Varchar:
      if (const auto* text = std::get_if<std::string>(&lit.value)) {
        return storage::Field{*text};
      }
      return std::unexpected{ExecutionError{"expected VARCHAR string literal"}};
    case storage::ColumnType::Boolean:
      if (const auto* flag = std::get_if<bool>(&lit.value)) {
        return storage::Field{*flag};
      }
      return std::unexpected{ExecutionError{"expected BOOLEAN literal"}};
  }
  return std::unexpected{ExecutionError{"unsupported column type"}};
}

[[nodiscard]] auto make_visibility(const ExecutionContext& ctx,
                                   std::optional<storage::TxID> active_xid) -> VisibilityPredicate {
  if (ctx.tx_manager == nullptr) {
    return {};
  }
  const auto snapshot = ctx.tx_manager->take_snapshot(active_xid.value_or(storage::invalid_xid));
  const auto* tx_mgr = ctx.tx_manager;
  return [tx_mgr, snapshot](const storage::Tuple& tuple) -> bool {
    return tx_mgr->is_visible(tuple.xmin(), tuple.xmax(), snapshot);
  };
}

}  // namespace

Executor::Executor(storage::BufferPool& pool, storage::PageSource& source)
    : pool_(pool), source_(source) {}

Executor::Executor(storage::BufferPool& pool, storage::PageSource& source, ExecutionContext context)
    : pool_(pool), source_(source), context_(context) {}

auto Executor::execute(const sql::SelectPlan& plan, std::optional<storage::TxID> active_xid)
    -> ExecutionResult {
  if (plan.table == nullptr) {
    return std::unexpected{ExecutionError{"query has no table"}};
  }

  const auto started = std::chrono::steady_clock::now();
  try {
    ResultSet result;
    result.columns.reserve(plan.targets.size());
    for (const auto& target : plan.targets) {
      result.columns.push_back(ResultColumn{.name = target.name, .type = target.type});
    }

    const auto rel = storage::TableCatalog::rel_file_node(*plan.table);
    auto visibility = make_visibility(context_, active_xid);

    std::unique_ptr<Operator> scan;
    if (context_.indexes != nullptr) {
      const auto pk_ordinal = int_primary_key_ordinal(*plan.table);
      if (pk_ordinal.has_value()) {
        const auto pk_range = extract_pk_range(plan.where.get(), *pk_ordinal);
        if (pk_range.has_value()) {
          if (auto* tree =
                  context_.indexes->ensure_index(*plan.table, pool_, source_, context_.tx_manager);
              tree != nullptr) {
            scan = std::make_unique<IndexScanOperator>(
                *tree, pool_, source_, rel,
                IndexBounds{.low = pk_range->low, .high = pk_range->high}, visibility);
            result.used_index = true;
          }
        }
      }
    }
    if (scan == nullptr) {
      scan = std::make_unique<SeqScanOperator>(pool_, source_, rel, std::move(visibility));
    }

    std::unique_ptr<Operator> pipeline = std::move(scan);
    if (plan.where != nullptr) {
      const auto* where_expr = plan.where.get();
      pipeline = std::make_unique<FilterOperator>(
          std::move(pipeline), [where_expr](const storage::Tuple& tuple) -> bool {
            return to_boolean(evaluate(*where_expr, tuple));
          });
    }
    pipeline = std::make_unique<ProjectOperator>(std::move(pipeline), plan.targets);

    pipeline->open();
    while (auto row = pipeline->next()) {
      result.rows.push_back(row->tuple.fields());
    }
    result.scanned = pipeline->scanned_count();
    pipeline->close();

    const auto elapsed =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started);
    result.elapsed_ms = elapsed.count();
    return result;
  } catch (const std::exception& error) {
    return std::unexpected{ExecutionError{error.what()}};
  }
}

auto Executor::execute_create_table(const sql::CreateTableStmt& stmt)
    -> std::expected<std::string, ExecutionError> {
  if (context_.catalog == nullptr) {
    return std::unexpected{ExecutionError{"catalog is not attached to executor"}};
  }

  storage::TableMeta meta;
  meta.name = stmt.table.name;
  for (std::size_t idx = 0; idx < stmt.columns.size(); ++idx) {
    const auto& col_def = stmt.columns.at(idx);
    const auto col_type = parse_column_type(col_def.type_name.name);
    if (!col_type.has_value()) {
      return std::unexpected{
          ExecutionError{"unsupported column type '" + col_def.type_name.name + "'"}};
    }
    meta.columns.push_back(storage::ColumnMeta{
        .name = col_def.name.name,
        .ordinal = static_cast<std::uint16_t>(idx),
        .type = *col_type,
        .primary_key = col_def.primary_key,
    });
  }

  auto created = context_.catalog->create_table(std::move(meta));
  if (!created) {
    return std::unexpected{ExecutionError{created.error()}};
  }

  const auto rel = storage::TableCatalog::rel_file_node(**created);
  static_cast<void>(source_.block_count(rel, storage::Fork::main));
  if (context_.indexes != nullptr) {
    static_cast<void>(
        context_.indexes->ensure_index(**created, pool_, source_, context_.tx_manager));
    context_.indexes->persist((*created)->relation);
  }
  return (*created)->name;
}

auto Executor::execute_insert(const sql::InsertStmt& stmt, std::optional<storage::TxID> active_xid,
                              const std::atomic<bool>* cancel_flag)
    -> std::expected<std::size_t, ExecutionError> {
  if (context_.catalog == nullptr) {
    return std::unexpected{ExecutionError{"catalog is not attached to executor"}};
  }
  const auto* table = context_.catalog->table(stmt.table.name);
  if (table == nullptr) {
    return std::unexpected{ExecutionError{"table '" + stmt.table.name + "' does not exist"}};
  }
  const std::unique_lock write_guard{context_.catalog->write_latch(table->relation)};

  // Map supplied column list (or positional order) to table column ordinals.
  std::vector<std::uint16_t> column_order;
  if (stmt.columns.empty()) {
    column_order.reserve(table->columns.size());
    for (const auto& col : table->columns) {
      column_order.push_back(col.ordinal);
    }
  } else {
    if (stmt.columns.size() != table->columns.size()) {
      return std::unexpected{ExecutionError{"INSERT column list must specify every table column"}};
    }
    column_order.reserve(stmt.columns.size());
    std::unordered_set<std::uint16_t> seen;
    for (const auto& col_ident : stmt.columns) {
      const auto* col = table->column(col_ident.name);
      if (col == nullptr) {
        return std::unexpected{ExecutionError{"unknown column '" + col_ident.name + "'"}};
      }
      if (!seen.insert(col->ordinal).second) {
        return std::unexpected{ExecutionError{"duplicate column '" + col_ident.name + "'"}};
      }
      column_order.push_back(col->ordinal);
    }
  }

  const bool implicit_tx = !active_xid.has_value() && context_.tx_manager != nullptr;
  const storage::TxID xid = active_xid.has_value()
                                ? *active_xid
                                : (context_.tx_manager != nullptr ? context_.tx_manager->begin()
                                                                  : storage::bootstrap_xid);

  auto abort_if_implicit = [&]() -> void {
    if (implicit_tx) {
      if (context_.wal != nullptr) {
        const auto abort_lsn = context_.wal->insert(storage::make_tx_abort_record(xid));
        context_.wal->flush(abort_lsn);
      }
      context_.tx_manager->abort(xid);
    }
  };

  try {
    const auto rel = storage::TableCatalog::rel_file_node(*table);
    storage::HeapFile heap{pool_, source_, rel};
    const auto pk_ordinal = int_primary_key_ordinal(*table);
    index::BPlusTree* pk_index =
        context_.indexes != nullptr
            ? context_.indexes->ensure_index(*table, pool_, source_, context_.tx_manager)
            : nullptr;

    const auto visibility = make_visibility(context_, xid);
    // A key blocks an insert while its tuple may still become visible, so an
    // uncommitted insert or delete counts but an aborted one does not.
    const auto* tx_manager = context_.tx_manager;
    const auto key_conflict = [tx_manager, xid, &visibility](const storage::Tuple& tuple) -> bool {
      if (tx_manager == nullptr) {
        return !visibility || visibility(tuple);
      }
      if (tuple.xmax() == xid) {
        return false;  // Deleted by this transaction: the key is free again.
      }
      const auto may_be_live = [tx_manager](storage::TxID candidate) {
        return candidate != storage::invalid_xid &&
               tx_manager->state(candidate) != storage::TxState::aborted;
      };
      if (!may_be_live(tuple.xmin())) {
        return false;  // Inserter aborted: its row can never become visible.
      }
      if (tuple.xmax() == storage::invalid_xid) {
        return true;
      }
      return tx_manager->state(tuple.xmax()) != storage::TxState::committed;
    };
    std::unordered_set<index::Key> batch_pks;
    std::size_t inserted_count = 0;

    for (const auto& raw_row : stmt.rows) {
      if (cancel_flag != nullptr && cancel_flag->load(std::memory_order_acquire)) {
        abort_if_implicit();
        return std::unexpected{ExecutionError{"insert cancelled; transaction aborted"}};
      }
      if (raw_row.size() != column_order.size()) {
        abort_if_implicit();
        return std::unexpected{ExecutionError{"row value count does not match column count"}};
      }

      std::vector<storage::Field> fields(table->columns.size());
      for (std::size_t idx = 0; idx < raw_row.size(); ++idx) {
        const auto target_ordinal = column_order.at(idx);
        const auto& col = table->columns.at(target_ordinal);
        auto converted = convert_literal(raw_row.at(idx), col.type);
        if (!converted) {
          abort_if_implicit();
          return std::unexpected{converted.error()};
        }
        fields.at(target_ordinal) = std::move(*converted);
      }

      std::optional<index::Key> pk_value;
      if (pk_ordinal.has_value()) {
        pk_value = std::get<std::int64_t>(fields.at(*pk_ordinal));
        if (!batch_pks.insert(*pk_value).second) {
          abort_if_implicit();
          return std::unexpected{
              ExecutionError{"duplicate primary key " + std::to_string(*pk_value)}};
        }
        if (pk_index != nullptr) {
          const auto existing = pk_index->range_search(*pk_value, *pk_value);
          for (const auto& [existing_key, existing_row_id] : existing) {
            static_cast<void>(existing_key);
            const auto existing_tuple = heap.read(existing_row_id);
            if (existing_tuple.has_value() && key_conflict(*existing_tuple)) {
              abort_if_implicit();
              return std::unexpected{
                  ExecutionError{"duplicate primary key " + std::to_string(*pk_value)}};
            }
          }
        }
      }

      storage::Tuple tuple{std::move(fields), xid, storage::invalid_xid};
      const storage::RowID row_id = heap.append_mvcc(tuple);
      if (context_.wal != nullptr) {
        static_cast<void>(context_.wal->insert(
            storage::make_heap_insert_record(xid, table->relation, row_id, tuple)));
      }
      if (pk_index != nullptr && pk_value.has_value()) {
        pk_index->insert(*pk_value, row_id);
      }
      ++inserted_count;
    }

    if (implicit_tx) {
      if (context_.wal != nullptr) {
        const auto commit_lsn = context_.wal->insert(storage::make_tx_commit_record(xid));
        context_.wal->flush(commit_lsn);
      }
      context_.tx_manager->commit(xid);
      if (context_.indexes != nullptr) {
        context_.indexes->persist(table->relation);
      }
    }
    return inserted_count;
  } catch (const std::exception& error) {
    abort_if_implicit();
    return std::unexpected{ExecutionError{error.what()}};
  }
}

auto Executor::execute_delete(sql::DeleteStmt& stmt, std::optional<storage::TxID> active_xid)
    -> std::expected<std::size_t, ExecutionError> {
  if (context_.catalog == nullptr) {
    return std::unexpected{ExecutionError{"catalog is not attached to executor"}};
  }
  const auto* table = context_.catalog->table(stmt.table.name);
  if (table == nullptr) {
    return std::unexpected{ExecutionError{"table '" + stmt.table.name + "' does not exist"}};
  }
  const std::unique_lock write_guard{context_.catalog->write_latch(table->relation)};

  // Analyze WHERE clause using the existing SELECT semantic analyzer.
  std::unique_ptr<sql::SelectExpr> typed_where;
  if (stmt.where != nullptr) {
    sql::SelectStmt synthetic{
        .targets = {},
        .table = stmt.table,
        .where = std::move(stmt.where),
    };
    auto analyzed = sql::analyze_select(synthetic, *context_.catalog);
    stmt.where = std::move(synthetic.where);
    if (!analyzed) {
      return std::unexpected{ExecutionError{analyzed.error().message}};
    }
    typed_where = std::move(analyzed->where);
  }

  const bool implicit_tx = !active_xid.has_value() && context_.tx_manager != nullptr;
  const storage::TxID xid = active_xid.has_value()
                                ? *active_xid
                                : (context_.tx_manager != nullptr ? context_.tx_manager->begin()
                                                                  : storage::bootstrap_xid);

  auto abort_if_implicit = [&]() -> void {
    if (implicit_tx) {
      if (context_.wal != nullptr) {
        const auto abort_lsn = context_.wal->insert(storage::make_tx_abort_record(xid));
        context_.wal->flush(abort_lsn);
      }
      context_.tx_manager->abort(xid);
    }
  };

  try {
    const auto rel = storage::TableCatalog::rel_file_node(*table);
    auto visibility = make_visibility(context_, xid);
    const auto pk_ordinal = int_primary_key_ordinal(*table);
    index::BPlusTree* pk_index =
        context_.indexes != nullptr
            ? context_.indexes->ensure_index(*table, pool_, source_, context_.tx_manager)
            : nullptr;

    std::unique_ptr<Operator> scan;
    if (pk_index != nullptr && pk_ordinal.has_value()) {
      const auto pk_range = extract_pk_range(typed_where.get(), *pk_ordinal);
      if (pk_range.has_value()) {
        scan = std::make_unique<IndexScanOperator>(
            *pk_index, pool_, source_, rel,
            IndexBounds{.low = pk_range->low, .high = pk_range->high}, visibility);
      }
    }
    if (scan == nullptr) {
      scan = std::make_unique<SeqScanOperator>(pool_, source_, rel, std::move(visibility));
    }

    std::unique_ptr<Operator> pipeline = std::move(scan);
    if (typed_where != nullptr) {
      const auto* where_expr = typed_where.get();
      pipeline = std::make_unique<FilterOperator>(
          std::move(pipeline), [where_expr](const storage::Tuple& tuple) -> bool {
            return to_boolean(evaluate(*where_expr, tuple));
          });
    }

    std::vector<storage::RowID> to_delete;
    pipeline->open();
    while (auto row = pipeline->next()) {
      to_delete.push_back(row->row_id);
    }
    pipeline->close();

    storage::HeapFile heap{pool_, source_, rel};
    // The relation latch keeps this check and the marks below from interleaving,
    // so a concurrent deleter aborts the statement before any row is modified.
    const auto* tx_manager = context_.tx_manager;
    for (const storage::RowID row_id : to_delete) {
      const auto existing = heap.read(row_id);
      if (!existing.has_value()) {
        continue;
      }
      const auto blocker = existing->xmax();
      if (blocker == storage::invalid_xid || blocker == xid) {
        continue;
      }
      if (tx_manager != nullptr && tx_manager->state(blocker) == storage::TxState::aborted) {
        continue;
      }
      abort_if_implicit();
      return std::unexpected{ExecutionError{"write conflict deleting row; retry the transaction"}};
    }
    for (const storage::RowID row_id : to_delete) {
      storage::LSN lsn = storage::invalid_lsn;
      if (context_.wal != nullptr) {
        lsn = context_.wal->insert(storage::make_heap_delete_record(xid, table->relation, row_id));
      }
      static_cast<void>(heap.set_xmax(row_id, xid, lsn));
    }

    if (implicit_tx) {
      if (context_.wal != nullptr) {
        const auto commit_lsn = context_.wal->insert(storage::make_tx_commit_record(xid));
        context_.wal->flush(commit_lsn);
      }
      context_.tx_manager->commit(xid);
      if (context_.indexes != nullptr) {
        context_.indexes->persist(table->relation);
      }
    }
    return to_delete.size();
  } catch (const std::exception& error) {
    abort_if_implicit();
    return std::unexpected{ExecutionError{error.what()}};
  }
}

}  // namespace kravidb::execution
