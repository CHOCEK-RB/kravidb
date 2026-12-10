#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::storage::ColumnType;
using kravidb::storage::TableCatalog;

constexpr std::string_view valid_catalog =
    "# table\trelation\tcolumns\n"
    "estudiantes\t1\tid:INT:pk\tnombre:VARCHAR\tedad:INT\tpromedio:FLOAT\tactivo:BOOLEAN\n"
    "cursos\t2\tid:INT:pk\tnombre:VARCHAR\tcreditos:INT\n";

TEST(TableCatalog, ParsesTablesAndColumns) {
  const auto catalog = TableCatalog::parse(valid_catalog);
  ASSERT_TRUE(catalog.has_value());
  ASSERT_EQ(catalog->tables().size(), 2U);

  const auto* students = catalog->table("estudiantes");
  ASSERT_NE(students, nullptr);
  EXPECT_EQ(students->relation, 1U);
  ASSERT_EQ(students->columns.size(), 5U);
  EXPECT_EQ(students->columns.at(0).type, ColumnType::Int);
  EXPECT_TRUE(students->columns.at(0).primary_key);
  EXPECT_EQ(students->columns.at(1).type, ColumnType::Varchar);
  EXPECT_EQ(students->columns.at(3).type, ColumnType::Float);
  EXPECT_EQ(students->columns.at(4).type, ColumnType::Boolean);
  const auto* age = students->column("edad");
  ASSERT_NE(age, nullptr);
  EXPECT_EQ(age->ordinal, 2U);
}

TEST(TableCatalog, LooksUpUnknownTable) {
  const auto catalog = TableCatalog::parse(valid_catalog);
  ASSERT_TRUE(catalog.has_value());
  EXPECT_EQ(catalog->table("no_existe"), nullptr);
}

TEST(TableCatalog, ResolvesRelationNode) {
  const auto catalog = TableCatalog::parse(valid_catalog);
  ASSERT_TRUE(catalog.has_value());
  const auto* courses = catalog->table("cursos");
  ASSERT_NE(courses, nullptr);
  const auto node = catalog->rel_file_node(*courses);
  EXPECT_EQ(node.tablespace, 1U);
  EXPECT_EQ(node.database, 1U);
  EXPECT_EQ(node.relation, 2U);
}

TEST(TableCatalog, RejectsDuplicateTable) {
  const auto catalog = TableCatalog::parse(
      "estudiantes\t1\tid:INT\n"
      "estudiantes\t2\tid:INT\n");
  EXPECT_FALSE(catalog.has_value());
}

TEST(TableCatalog, RejectsInvalidColumnType) {
  const auto catalog = TableCatalog::parse("estudiantes\t1\tid:TEXT\n");
  EXPECT_FALSE(catalog.has_value());
}

TEST(TableCatalog, RejectsMultiplePrimaryKeys) {
  const auto catalog = TableCatalog::parse("estudiantes\t1\tid:INT:pk\totro:INT:pk\n");
  EXPECT_FALSE(catalog.has_value());
}

TEST(TableCatalog, RejectsDuplicateRelation) {
  const auto catalog = TableCatalog::parse(
      "estudiantes\t1\tid:INT\n"
      "cursos\t1\tid:INT\n");
  EXPECT_FALSE(catalog.has_value());
}

}  // namespace
