/// \file
/// \brief Typed SELECT plan consumed by the disk executor.

export module sql.select_query;

import std;
export import sql.ast;
export import storage.table_catalog;
export import storage.tuple;

export namespace kravidb::sql {

/// \brief Kind of a typed expression node.
enum class SelectExprKind : std::uint8_t {
  column,
  literal,
  binary,
};

/// \brief Expression with resolved types and column ordinals.
struct SelectExpr {
  SelectExprKind kind{SelectExprKind::literal};
  storage::ColumnType type{storage::ColumnType::Int};
  std::uint16_t ordinal{0};
  storage::Field literal{};
  BinaryOp op{BinaryOp::eq};
  std::unique_ptr<SelectExpr> left;
  std::unique_ptr<SelectExpr> right;
};

/// \brief One projected column after `SELECT *` expansion.
struct SelectProjection {
  std::string name;
  std::uint16_t ordinal{0};
  storage::ColumnType type{storage::ColumnType::Int};
};

/// \brief Analyzed SELECT over one catalog table.
struct SelectPlan {
  const storage::TableMeta* table{nullptr};
  std::vector<SelectProjection> targets;
  std::unique_ptr<SelectExpr> where;
};

}  // namespace kravidb::sql
