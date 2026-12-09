#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::sql::SqlResult;

constexpr std::string_view catalog_text =
    "estudiantes\t1\tid:INT:pk\tnombre:VARCHAR\tedad:INT\tpromedio:FLOAT\tactivo:BOOLEAN\n";

auto make_catalog() -> kravidb::storage::TableCatalog {
  auto parsed = kravidb::storage::TableCatalog::parse(catalog_text);
  return std::move(parsed.value());
}

auto analyze(std::string_view sql, const kravidb::storage::TableCatalog& catalog)
    -> SqlResult<kravidb::sql::SelectPlan> {
  auto tokens = kravidb::sql::tokenize(sql);
  if (!tokens) {
    return std::unexpected(tokens.error());
  }
  auto statement = kravidb::sql::parse_select_ll1(*tokens);
  if (!statement) {
    return std::unexpected(statement.error());
  }
  return kravidb::sql::analyze_select(*statement, catalog);
}

}  // namespace

TEST(SelectAnalyzer, ExpandsStarInCatalogOrder) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT * FROM estudiantes;", catalog);
  ASSERT_TRUE(query.has_value());

  ASSERT_EQ(query->targets.size(), 5U);
  EXPECT_EQ(query->targets.at(0).name, "id");
  EXPECT_EQ(query->targets.at(1).name, "nombre");
  EXPECT_EQ(query->targets.at(4).name, "activo");
  EXPECT_EQ(query->targets.at(0).ordinal, 0);
  EXPECT_EQ(query->targets.at(4).ordinal, 4);
  EXPECT_EQ(query->targets.at(3).type, kravidb::storage::ColumnType::Float);
  EXPECT_EQ(query->targets.at(4).type, kravidb::storage::ColumnType::Boolean);
  EXPECT_EQ(query->table->name, "estudiantes");
  EXPECT_EQ(query->where, nullptr);
}

TEST(SelectAnalyzer, ResolvesSelectProjectionAndCompoundWhere) {
  const auto catalog = make_catalog();
  const auto query =
      analyze("SELECT nombre, edad FROM estudiantes WHERE edad > 18 AND activo = TRUE;", catalog);
  ASSERT_TRUE(query.has_value());

  ASSERT_EQ(query->targets.size(), 2U);
  EXPECT_EQ(query->targets.at(0).name, "nombre");
  EXPECT_EQ(query->targets.at(1).name, "edad");

  ASSERT_NE(query->where, nullptr);
  EXPECT_EQ(query->where->kind, kravidb::sql::SelectExprKind::binary);
  EXPECT_EQ(query->where->type, kravidb::storage::ColumnType::Boolean);
  EXPECT_EQ(query->where->op, kravidb::sql::BinaryOp::and_);

  ASSERT_NE(query->where->left, nullptr);
  EXPECT_EQ(query->where->left->op, kravidb::sql::BinaryOp::gt);
  ASSERT_NE(query->where->right, nullptr);
  EXPECT_EQ(query->where->right->op, kravidb::sql::BinaryOp::eq);
}

TEST(SelectAnalyzer, AllowsNumericPromotion) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT id FROM estudiantes WHERE promedio > 90;", catalog);
  ASSERT_TRUE(query.has_value());
  ASSERT_NE(query->where, nullptr);

  EXPECT_EQ(query->where->left->type, kravidb::storage::ColumnType::Float);
  EXPECT_EQ(query->where->right->type, kravidb::storage::ColumnType::Int);
  EXPECT_EQ(query->where->type, kravidb::storage::ColumnType::Boolean);
}

TEST(SelectAnalyzer, AcceptsVarcharComparison) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT id FROM estudiantes WHERE nombre = 'Ana';", catalog);
  ASSERT_TRUE(query.has_value());
  ASSERT_NE(query->where, nullptr);
  EXPECT_EQ(query->where->type, kravidb::storage::ColumnType::Boolean);
}

TEST(SelectAnalyzer, RejectsUnknownTable) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT id FROM desconocida;", catalog);
  ASSERT_FALSE(query.has_value());
  EXPECT_EQ(query.error().sqlstate, kravidb::sql::sqlstate::undefined_table);
}

TEST(SelectAnalyzer, RejectsUnknownColumn) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT apellido FROM estudiantes;", catalog);
  ASSERT_FALSE(query.has_value());
  EXPECT_EQ(query.error().sqlstate, kravidb::sql::sqlstate::undefined_column);
}

TEST(SelectAnalyzer, RejectsDuplicateSelectProjection) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT id, id FROM estudiantes;", catalog);
  ASSERT_FALSE(query.has_value());
  EXPECT_EQ(query.error().sqlstate, kravidb::sql::sqlstate::duplicate_column);
}

TEST(SelectAnalyzer, RejectsIncompatibleComparison) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT id FROM estudiantes WHERE nombre > 100;", catalog);
  ASSERT_FALSE(query.has_value());
  EXPECT_EQ(query.error().sqlstate, kravidb::sql::sqlstate::datatype_mismatch);
}

TEST(SelectAnalyzer, RejectsNonBooleanConjunction) {
  const auto catalog = make_catalog();
  const auto query = analyze("SELECT id FROM estudiantes WHERE id AND activo;", catalog);
  ASSERT_FALSE(query.has_value());
  EXPECT_EQ(query.error().sqlstate, kravidb::sql::sqlstate::datatype_mismatch);
}

TEST(SelectAnalyzer, RejectsNullLiteralAndPredicate) {
  const auto catalog = make_catalog();

  const auto null_literal = analyze("SELECT id FROM estudiantes WHERE id = NULL;", catalog);
  ASSERT_FALSE(null_literal.has_value());
  EXPECT_EQ(null_literal.error().sqlstate, kravidb::sql::sqlstate::feature_not_supported);

  const auto is_null = analyze("SELECT id FROM estudiantes WHERE id IS NULL;", catalog);
  ASSERT_FALSE(is_null.has_value());
  EXPECT_EQ(is_null.error().sqlstate, kravidb::sql::sqlstate::feature_not_supported);
}
