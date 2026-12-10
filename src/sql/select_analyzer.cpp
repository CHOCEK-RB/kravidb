module sql.select_analyzer;

import std;
import sql.ast;
import sql.error;
import sql.select_query;
import storage.table_catalog;
import storage.tuple;

namespace kravidb::sql {
namespace {

using storage::ColumnType;
using storage::Field;
using storage::TableMeta;

[[nodiscard]] auto make_error(std::string sqlstate, std::string message, SourcePosition position)
    -> SqlError {
  return SqlError{
      .sqlstate = std::move(sqlstate), .message = std::move(message), .position = position};
}

[[nodiscard]] auto is_numeric(ColumnType type) noexcept -> bool {
  return type == ColumnType::Int || type == ColumnType::Float;
}

[[nodiscard]] auto parse_decimal(std::string_view text) -> std::optional<double> {
  double value{0.0};
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  const auto* begin = text.data();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  const auto* end = text.data() + text.size();
  const auto result = std::from_chars(begin, end, value, std::chars_format::general);
  if (static_cast<int>(result.ec) != 0 || result.ptr != end) {
    return std::nullopt;
  }
  return value;
}

struct TypedLiteral {
  Field value;
  ColumnType type{ColumnType::Int};
};

[[nodiscard]] auto convert_literal(const Literal& literal) -> SqlResult<TypedLiteral> {
  if (const auto* value = std::get_if<std::int64_t>(&literal.value)) {
    return TypedLiteral{.value = Field{*value}, .type = ColumnType::Int};
  }
  if (const auto* text = std::get_if<std::string>(&literal.value)) {
    return TypedLiteral{.value = Field{*text}, .type = ColumnType::Varchar};
  }
  if (const auto* decimal = std::get_if<DecimalLiteral>(&literal.value)) {
    const auto value = parse_decimal(decimal->text);
    if (!value) {
      return std::unexpected{make_error(std::string{sqlstate::numeric_value_out_of_range},
                                        "invalid decimal literal '" + decimal->text + "'",
                                        literal.position)};
    }
    return TypedLiteral{.value = Field{*value}, .type = ColumnType::Float};
  }
  if (const auto* boolean = std::get_if<bool>(&literal.value)) {
    return TypedLiteral{.value = Field{*boolean}, .type = ColumnType::Boolean};
  }
  return std::unexpected{make_error(std::string{sqlstate::feature_not_supported},
                                    "NULL literals are outside the supported subset",
                                    literal.position)};
}

[[nodiscard]] auto make_literal(const Literal& literal) -> SqlResult<std::unique_ptr<SelectExpr>> {
  auto converted = convert_literal(literal);
  if (!converted) {
    return std::unexpected{converted.error()};
  }
  auto expression = std::make_unique<SelectExpr>();
  expression->kind = SelectExprKind::literal;
  expression->type = converted->type;
  expression->literal = std::move(converted->value);
  return expression;
}

[[nodiscard]] auto make_column(const ColumnRef& column, const TableMeta& table)
    -> SqlResult<std::unique_ptr<SelectExpr>> {
  const auto* metadata = table.column(column.name.name);
  if (metadata == nullptr) {
    return std::unexpected{
        make_error(std::string{sqlstate::undefined_column},
                   "column '" + column.name.name + "' does not exist in table '" + table.name + "'",
                   column.name.position)};
  }
  auto expression = std::make_unique<SelectExpr>();
  expression->kind = SelectExprKind::column;
  expression->type = metadata->type;
  expression->ordinal = metadata->ordinal;
  return expression;
}

[[nodiscard]] auto binary_result_type(BinaryOp op, ColumnType left, ColumnType right,
                                      SourcePosition position) -> SqlResult<ColumnType> {
  if (op == BinaryOp::and_ || op == BinaryOp::or_) {
    if (left != ColumnType::Boolean || right != ColumnType::Boolean) {
      return std::unexpected{make_error(std::string{sqlstate::datatype_mismatch},
                                        "AND/OR require BOOLEAN operands", position)};
    }
    return ColumnType::Boolean;
  }

  if (is_numeric(left) && is_numeric(right)) {
    return ColumnType::Boolean;
  }
  if (left == right) {
    return ColumnType::Boolean;
  }
  return std::unexpected{make_error(std::string{sqlstate::datatype_mismatch},
                                    "incompatible operand types in comparison", position)};
}

[[nodiscard]] auto analyze_expr(const Expr& expression, const TableMeta& table)
    -> SqlResult<std::unique_ptr<SelectExpr>> {
  if (const auto* column = std::get_if<ColumnRef>(&expression.node)) {
    return make_column(*column, table);
  }
  if (const auto* literal = std::get_if<Literal>(&expression.node)) {
    return make_literal(*literal);
  }

  const auto* binary = std::get_if<BinaryExpr>(&expression.node);
  if (binary == nullptr) {
    return std::unexpected{make_error(std::string{sqlstate::internal_error},
                                      "unknown expression node", SourcePosition{})};
  }
  if (binary->op == BinaryOp::is_null || binary->op == BinaryOp::is_not_null) {
    return std::unexpected{make_error(std::string{sqlstate::feature_not_supported},
                                      "IS NULL is outside the supported subset", binary->position)};
  }
  if (binary->left == nullptr || binary->right == nullptr) {
    return std::unexpected{make_error(std::string{sqlstate::internal_error},
                                      "binary expression without both operands", binary->position)};
  }

  auto left = analyze_expr(*binary->left, table);
  if (!left) {
    return std::unexpected{left.error()};
  }
  auto right = analyze_expr(*binary->right, table);
  if (!right) {
    return std::unexpected{right.error()};
  }

  const auto result =
      binary_result_type(binary->op, (*left)->type, (*right)->type, binary->position);
  if (!result) {
    return std::unexpected{result.error()};
  }

  auto node = std::make_unique<SelectExpr>();
  node->kind = SelectExprKind::binary;
  node->type = *result;
  node->op = binary->op;
  node->left = std::move(*left);
  node->right = std::move(*right);
  return node;
}

}  // namespace

auto analyze_select(const SelectStmt& statement, const storage::TableCatalog& catalog)
    -> SqlResult<SelectPlan> {
  const auto* table = catalog.table(statement.table.name);
  if (table == nullptr) {
    return std::unexpected{make_error(std::string{sqlstate::undefined_table},
                                      "table '" + statement.table.name + "' does not exist",
                                      statement.table.position)};
  }

  SelectPlan query;
  query.table = table;

  if (statement.targets.empty()) {
    for (const auto& column : table->columns) {
      query.targets.push_back(
          SelectProjection{.name = column.name, .ordinal = column.ordinal, .type = column.type});
    }
  } else {
    std::unordered_set<std::uint16_t> seen;
    for (const auto& target : statement.targets) {
      const auto* column = table->column(target.name);
      if (column == nullptr) {
        return std::unexpected{
            make_error(std::string{sqlstate::undefined_column},
                       "column '" + target.name + "' does not exist in table '" + table->name + "'",
                       target.position)};
      }
      if (!seen.insert(column->ordinal).second) {
        return std::unexpected{make_error(
            std::string{sqlstate::duplicate_column},
            "column '" + column->name + "' is projected more than once", target.position)};
      }
      query.targets.push_back(
          SelectProjection{.name = column->name, .ordinal = column->ordinal, .type = column->type});
    }
  }

  if (statement.where != nullptr) {
    auto where = analyze_expr(*statement.where, *table);
    if (!where) {
      return std::unexpected{where.error()};
    }
    if ((*where)->type != ColumnType::Boolean) {
      return std::unexpected{make_error(std::string{sqlstate::datatype_mismatch},
                                        "WHERE must evaluate to BOOLEAN", SourcePosition{})};
    }
    query.where = std::move(*where);
  }

  return query;
}

}  // namespace kravidb::sql
