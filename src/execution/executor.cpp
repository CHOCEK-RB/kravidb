/// \file
/// \brief Disk executor for the SELECT subset.

module execution.executor;

import std;
import sql.ast;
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
  return false;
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

}  // namespace

Executor::Executor(storage::BufferPool& pool, storage::PageSource& source)
    : pool_(pool), source_(source) {}

auto Executor::execute(const sql::SelectPlan& plan) -> ExecutionResult {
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

    storage::HeapFile heap{pool_, source_, storage::TableCatalog::rel_file_node(*plan.table)};
    heap.scan([&](storage::RowID, const storage::Tuple& tuple) -> bool {
      ++result.scanned;
      if (plan.where != nullptr && !to_boolean(evaluate(*plan.where, tuple))) {
        return true;
      }

      std::vector<storage::Field> row;
      row.reserve(plan.targets.size());
      for (const auto& target : plan.targets) {
        if (target.ordinal >= tuple.fields().size()) {
          throw std::runtime_error{"projected column is outside the tuple"};
        }
        row.push_back(tuple.fields().at(target.ordinal));
      }
      result.rows.push_back(std::move(row));
      return true;
    });

    const auto finished = std::chrono::steady_clock::now();
    result.elapsed_ms = std::chrono::duration<double, std::milli>(finished - started).count();
    return result;
  } catch (const std::exception& error) {
    return std::unexpected{ExecutionError{error.what()}};
  }
}

}  // namespace kravidb::execution
