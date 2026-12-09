#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::sql::BinaryExpr;
using kravidb::sql::BinaryOp;
using kravidb::sql::SelectStmt;
using kravidb::sql::SqlResult;
using kravidb::sql::ll1::TraceStep;

[[nodiscard]] auto parse(std::string_view text, const kravidb::sql::ll1::TraceCallback& trace = {})
    -> SqlResult<SelectStmt> {
  const auto tokens = kravidb::sql::tokenize(text);
  if (!tokens) {
    return std::unexpected{tokens.error()};
  }
  return kravidb::sql::parse_select_ll1(*tokens, trace);
}

}  // namespace

TEST(SqlSelectLl1, ParsesStarProjectionAndTable) {
  const auto statement = parse("SELECT * FROM estudiantes;");
  ASSERT_TRUE(statement.has_value());
  EXPECT_TRUE(statement->targets.empty());
  EXPECT_EQ(statement->table.name, "estudiantes");
  EXPECT_EQ(statement->where, nullptr);
}

TEST(SqlSelectLl1, ParsesProjectionAndCompoundWhere) {
  const auto statement =
      parse("SELECT nombre, edad FROM estudiantes WHERE edad >= 25 AND activo = true;");
  ASSERT_TRUE(statement.has_value());
  ASSERT_EQ(statement->targets.size(), 2);
  EXPECT_EQ(statement->targets.at(0).name, "nombre");
  EXPECT_EQ(statement->targets.at(1).name, "edad");
  ASSERT_NE(statement->where, nullptr);
  const auto& root = std::get<BinaryExpr>(statement->where->node);
  EXPECT_EQ(root.op, BinaryOp::and_);
  EXPECT_EQ(std::get<BinaryExpr>(root.left->node).op, BinaryOp::ge);
  EXPECT_EQ(std::get<BinaryExpr>(root.right->node).op, BinaryOp::eq);
}

TEST(SqlSelectLl1, EmitsTraceForEveryAction) {
  std::vector<TraceStep> steps;
  const auto statement = parse("SELECT id FROM t WHERE id = 1;",
                               [&steps](const TraceStep& step) { steps.push_back(step); });
  ASSERT_TRUE(statement.has_value());
  ASSERT_FALSE(steps.empty());
  EXPECT_EQ(steps.front().action, kravidb::sql::ll1::TraceAction::expand);
  EXPECT_EQ(steps.back().action, kravidb::sql::ll1::TraceAction::accept);
}

TEST(SqlSelectLl1, RejectsInvalidStatements) {
  EXPECT_FALSE(parse("SELECT FROM estudiantes;").has_value());
  EXPECT_FALSE(parse("SELECT * estudiantes;").has_value());
  EXPECT_FALSE(parse("SELECT * FROM estudiantes WHERE edad >= ;").has_value());
  EXPECT_FALSE(parse("INSERT INTO estudiantes VALUES (1);").has_value());
}

TEST(SqlSelectLl1, HandlesLongBooleanChains) {
  std::string text = "SELECT * FROM t WHERE ";
  constexpr int terms = 300;
  for (int index = 0; index < terms; ++index) {
    if (index != 0) {
      text += " AND ";
    }
    text += "a = 1";
  }
  text += ';';
  EXPECT_TRUE(parse(text).has_value());
}
