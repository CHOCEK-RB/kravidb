/// \file
/// \brief Abstract syntax tree for the supported SELECT subset.

export module sql.ast;

import std;
export import sql.source;

export namespace kravidb::sql {

/// \brief SQL identifier and the position where it starts.
struct Identifier {
  std::string name;
  SourcePosition position;
};

/// \brief Exact decimal literal text, kept unparsed until analysis.
struct DecimalLiteral {
  std::string text;
};

/// \brief The SQL NULL literal.
struct NullLiteral {};

/// \brief Value of a literal before type analysis.
using LiteralValue = std::variant<std::int64_t, DecimalLiteral, std::string, NullLiteral, bool>;

/// \brief One literal and its source position.
struct Literal {
  LiteralValue value;
  SourcePosition position;
};

/// \brief Reference to a column by name.
struct ColumnRef {
  Identifier name;
};

/// \brief Binary and null-check operators.
enum class BinaryOp : std::uint8_t {
  eq,
  ne,
  lt,
  le,
  gt,
  ge,
  and_,
  or_,
  is_null,
  is_not_null,
};

struct Expr;

/// \brief Binary expression with owned child nodes.
///
/// `right` is null if and only if `op` is `is_null` or `is_not_null`.
struct BinaryExpr {
  BinaryOp op;
  SourcePosition position;
  std::unique_ptr<Expr> left;
  std::unique_ptr<Expr> right;

  BinaryExpr(BinaryOp operation, SourcePosition position, std::unique_ptr<Expr> left,
             std::unique_ptr<Expr> right);
  BinaryExpr(const BinaryExpr&) = delete;
  BinaryExpr(BinaryExpr&&) noexcept = default;
  auto operator=(const BinaryExpr&) -> BinaryExpr& = delete;
  auto operator=(BinaryExpr&&) noexcept -> BinaryExpr& = default;
  /// \brief Releases the subtree iteratively: long AND/OR chains are as deep as
  /// they are long, and recursive destruction would overflow the call stack.
  ~BinaryExpr();
};

/// \brief One SQL expression node.
struct Expr {
  using Node = std::variant<ColumnRef, Literal, BinaryExpr>;
  Node node;
};

/// \brief One SELECT statement.
struct SelectStmt {
  std::vector<Identifier> targets;  // empty = '*'
  Identifier table;
  std::unique_ptr<Expr> where;
};

/// \brief One column definition inside `CREATE TABLE`.
struct CreateColumnDef {
  Identifier name;
  Identifier type_name;
  bool primary_key{false};
};

/// \brief One `CREATE TABLE` statement.
struct CreateTableStmt {
  Identifier table;
  std::vector<CreateColumnDef> columns;
};

/// \brief One `INSERT INTO ... VALUES ...` statement (single or multi-row).
struct InsertStmt {
  Identifier table;
  std::vector<Identifier> columns;  // empty = positional match against table schema
  std::vector<std::vector<Literal>> rows;
};

/// \brief One `DELETE FROM ... [WHERE ...]` statement.
struct DeleteStmt {
  Identifier table;
  std::unique_ptr<Expr> where;
};

/// \brief Transaction control statement kind.
enum class TxStmtKind : std::uint8_t {
  begin,
  commit,
  rollback,
};

/// \brief Transaction control statement (`BEGIN`, `COMMIT`, `ROLLBACK`).
struct TxStmt {
  TxStmtKind kind{TxStmtKind::begin};
  SourcePosition position;
};

/// \brief Any parsed SQL statement supported by kravidb.
using Statement = std::variant<SelectStmt, CreateTableStmt, InsertStmt, DeleteStmt, TxStmt>;

BinaryExpr::BinaryExpr(BinaryOp operation, SourcePosition position, std::unique_ptr<Expr> left,
                       std::unique_ptr<Expr> right)
    : op{operation}, position{position}, left{std::move(left)}, right{std::move(right)} {
  const bool is_null_check = operation == BinaryOp::is_null || operation == BinaryOp::is_not_null;
  if (this->left == nullptr) {
    throw std::invalid_argument{"BinaryExpr: left must not be null"};
  }
  if ((this->right == nullptr) != is_null_check) {
    throw std::invalid_argument{"BinaryExpr: right must be null only for IS [NOT] NULL"};
  }
}

BinaryExpr::~BinaryExpr() {
  std::vector<std::unique_ptr<Expr>> pending;
  pending.push_back(std::move(left));
  pending.push_back(std::move(right));
  while (!pending.empty()) {
    auto expr = std::move(pending.back());
    pending.pop_back();
    if (expr == nullptr) {
      continue;
    }
    if (auto* binary = std::get_if<BinaryExpr>(&expr->node)) {
      // Detach the children first, so destroying this node is shallow.
      pending.push_back(std::move(binary->left));
      pending.push_back(std::move(binary->right));
    }
  }
}

}  // namespace kravidb::sql
