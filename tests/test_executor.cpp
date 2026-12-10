/// \file
/// \brief Tests for the disk SELECT executor.

#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::execution::Executor;
using kravidb::sql::SelectPlan;
using kravidb::storage::ClockSweepBufferPool;
using kravidb::storage::Field;
using kravidb::storage::HeapFile;
using kravidb::storage::MemoryPageSource;
using kravidb::storage::NoopWal;
using kravidb::storage::TableCatalog;
using kravidb::storage::Tuple;

constexpr const char* catalog_text =
    "estudiantes\t1\tid:INT:pk\tnombre:VARCHAR\tedad:INT\tpromedio:FLOAT\tactivo:BOOLEAN\n";

constexpr std::int64_t ana_identifier = 1;
constexpr std::int64_t luis_identifier = 2;
constexpr std::int64_t marta_identifier = 3;
constexpr std::int64_t ana_age = 22;
constexpr std::int64_t luis_age = 19;
constexpr std::int64_t marta_age = 24;
constexpr double ana_average = 85.5;
constexpr double luis_average = 72.0;
constexpr double marta_average = 91.0;
constexpr std::size_t buffer_frames = 8;
constexpr std::size_t selected_columns = 2;
constexpr std::size_t star_columns = 5;
constexpr std::size_t matching_rows = 2;
constexpr std::size_t scanned_rows = 3;

[[nodiscard]] auto make_catalog() -> TableCatalog {
  auto parsed = TableCatalog::parse(catalog_text);
  EXPECT_TRUE(parsed.has_value());
  return std::move(*parsed);
}

[[nodiscard]] auto make_tuple(std::int64_t identifier, std::string name, std::int64_t age,
                              double average, bool active) -> Tuple {
  return Tuple{std::vector<Field>{identifier, std::move(name), age, average, active}};
}

void append_students(HeapFile& heap) {
  heap.append(make_tuple(ana_identifier, "Ana", ana_age, ana_average, true));
  heap.append(make_tuple(luis_identifier, "Luis", luis_age, luis_average, false));
  heap.append(make_tuple(marta_identifier, "Marta", marta_age, marta_average, true));
  heap.flush();
}

[[nodiscard]] auto analyze(const std::string& sql, const TableCatalog& catalog)
    -> kravidb::sql::SqlResult<SelectPlan> {
  const auto tokens = kravidb::sql::tokenize(sql);
  if (!tokens) {
    return std::unexpected{tokens.error()};
  }
  const auto statement = kravidb::sql::parse_select_ll1(*tokens);
  if (!statement) {
    return std::unexpected{statement.error()};
  }
  return kravidb::sql::analyze_select(*statement, catalog);
}

[[nodiscard]] auto run(const std::string& sql, const TableCatalog& catalog, Executor& executor)
    -> kravidb::execution::ExecutionResult {
  auto plan = analyze(sql, catalog);
  if (!plan) {
    return std::unexpected{kravidb::execution::ExecutionError{plan.error().message}};
  }
  return executor.execute(*plan);
}

class ExecutorTest : public ::testing::Test {
  public:
  ExecutorTest() : pool_(buffer_frames, source_, wal_) {}

  void seed() {
    const auto catalog = make_catalog();
    const auto* table = catalog.table("estudiantes");
    ASSERT_NE(table, nullptr);
    HeapFile heap{pool_, source_, TableCatalog::rel_file_node(*table)};
    append_students(heap);
  }

  [[nodiscard]] auto pool() -> ClockSweepBufferPool& { return pool_; }
  [[nodiscard]] auto source() -> MemoryPageSource& { return source_; }

  private:
  MemoryPageSource source_;
  NoopWal wal_;
  ClockSweepBufferPool pool_;
};

TEST_F(ExecutorTest, FiltersAndProjectsRows) {
  seed();
  const auto catalog = make_catalog();
  Executor executor{pool(), source()};

  const auto result = run("SELECT nombre, edad FROM estudiantes WHERE edad > 20 AND activo = TRUE;",
                          catalog, executor);
  ASSERT_TRUE(result.has_value()) << result.error().message;
  EXPECT_EQ(result->columns.size(), selected_columns);
  EXPECT_EQ(result->rows.size(), matching_rows);
  EXPECT_EQ(result->scanned, scanned_rows);
  EXPECT_EQ(std::get<std::string>(result->rows.at(0).at(0)), "Ana");
  EXPECT_EQ(std::get<std::int64_t>(result->rows.at(0).at(1)), ana_age);
  EXPECT_EQ(std::get<std::string>(result->rows.at(1).at(0)), "Marta");
}

TEST_F(ExecutorTest, ExpandsStarAndPromotesNumbers) {
  seed();
  const auto catalog = make_catalog();
  Executor executor{pool(), source()};

  const auto result = run("SELECT * FROM estudiantes WHERE promedio > 80;", catalog, executor);
  ASSERT_TRUE(result.has_value()) << result.error().message;
  EXPECT_EQ(result->columns.size(), star_columns);
  EXPECT_EQ(result->rows.size(), matching_rows);
  EXPECT_DOUBLE_EQ(std::get<double>(result->rows.at(0).at(3)), ana_average);
}

TEST_F(ExecutorTest, FiltersTextAndReturnsNoRows) {
  seed();
  const auto catalog = make_catalog();
  Executor executor{pool(), source()};

  const auto result = run("SELECT id FROM estudiantes WHERE nombre = 'Luis';", catalog, executor);
  ASSERT_TRUE(result.has_value()) << result.error().message;
  ASSERT_EQ(result->rows.size(), 1U);
  EXPECT_EQ(std::get<std::int64_t>(result->rows.at(0).at(0)), luis_identifier);

  const auto empty = run("SELECT id FROM estudiantes WHERE edad > 100;", catalog, executor);
  ASSERT_TRUE(empty.has_value()) << empty.error().message;
  EXPECT_TRUE(empty->rows.empty());
  EXPECT_EQ(empty->scanned, scanned_rows);
}

}  // namespace
