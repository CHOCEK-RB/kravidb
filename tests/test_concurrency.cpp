#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::execution::ExecutionContext;
using kravidb::execution::Executor;
using kravidb::execution::IndexManager;
using kravidb::sql::CreateTableStmt;
using kravidb::sql::DeleteStmt;
using kravidb::sql::InsertStmt;
using kravidb::sql::SelectStmt;
using kravidb::storage::ClockSweepBufferPool;
using kravidb::storage::MemoryPageSource;
using kravidb::storage::NoopWal;
using kravidb::storage::TableCatalog;
using kravidb::storage::TransactionManager;

constexpr std::size_t test_buffer_frames = 64;

[[nodiscard]] auto run_sql(std::string_view sql_text, TableCatalog& catalog, Executor& executor,
                           std::optional<kravidb::storage::TxID> active_xid = std::nullopt)
    -> std::expected<std::size_t, std::string> {
  const auto tokens = kravidb::sql::tokenize(sql_text);
  if (!tokens) {
    return std::unexpected{tokens.error().message};
  }
  auto parsed = kravidb::sql::parse_statement(*tokens);
  if (!parsed) {
    return std::unexpected{parsed.error().message};
  }
  if (const auto* create_stmt = std::get_if<CreateTableStmt>(&*parsed)) {
    auto res = executor.execute_create_table(*create_stmt);
    if (!res) {
      return std::unexpected{res.error().message};
    }
    return 0;
  }
  if (const auto* insert_stmt = std::get_if<InsertStmt>(&*parsed)) {
    auto res = executor.execute_insert(*insert_stmt, active_xid);
    if (!res) {
      return std::unexpected{res.error().message};
    }
    return *res;
  }
  if (auto* delete_stmt = std::get_if<DeleteStmt>(&*parsed)) {
    auto res = executor.execute_delete(*delete_stmt, active_xid);
    if (!res) {
      return std::unexpected{res.error().message};
    }
    return *res;
  }
  return std::unexpected{"unexpected statement type"};
}

[[nodiscard]] auto run_select(std::string_view sql_text, const TableCatalog& catalog,
                              Executor& executor) -> kravidb::execution::ExecutionResult {
  const auto tokens = kravidb::sql::tokenize(sql_text);
  if (!tokens) {
    return std::unexpected{kravidb::execution::ExecutionError{tokens.error().message}};
  }
  const auto parsed = kravidb::sql::parse_statement(*tokens);
  if (!parsed) {
    return std::unexpected{kravidb::execution::ExecutionError{parsed.error().message}};
  }
  const auto* select_stmt = std::get_if<SelectStmt>(&*parsed);
  if (select_stmt == nullptr) {
    return std::unexpected{kravidb::execution::ExecutionError{"expected SELECT"}};
  }
  const auto plan = kravidb::sql::analyze_select(*select_stmt, catalog);
  if (!plan) {
    return std::unexpected{kravidb::execution::ExecutionError{plan.error().message}};
  }
  return executor.execute(*plan, std::nullopt);
}

// Rows carry a long label so a batch spans several heap pages and exercises
// page allocation from concurrent sessions.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] auto bulk_insert(std::string_view table, std::int64_t from_id, std::int64_t count,
                               std::size_t label_size) -> std::string {
  const std::string label(label_size, 'x');
  std::string sql = "INSERT INTO " + std::string{table} + " VALUES ";
  for (std::int64_t offset = 0; offset < count; ++offset) {
    if (offset > 0) {
      sql += ", ";
    }
    sql += "(" + std::to_string(from_id + offset) + ", '" + label + "')";
  }
  sql += ';';
  return sql;
}

struct Fixture {
  TableCatalog catalog;
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{test_buffer_frames, source, wal};
  IndexManager indexes;
  TransactionManager tx_manager;
  ExecutionContext ctx{
      .catalog = &catalog, .indexes = &indexes, .tx_manager = &tx_manager, .wal = &wal};
};

TEST(Concurrency, SessionWritersAllocateDistinctPages) {
  constexpr int writers = 4;
  constexpr std::int64_t rows_per_writer = 60;
  constexpr std::size_t label_size = 256;

  Fixture fixture;
  Executor setup{fixture.pool, fixture.source, fixture.ctx};
  ASSERT_TRUE(
      run_sql("CREATE TABLE events (id INT PRIMARY KEY, payload VARCHAR);", fixture.catalog, setup)
          .has_value());

  std::atomic<int> failures{0};
  std::vector<std::thread> threads;
  threads.reserve(static_cast<std::size_t>(writers));
  for (int writer = 0; writer < writers; ++writer) {
    threads.emplace_back([&, writer] {
      Executor session{fixture.pool, fixture.source, fixture.ctx};
      const auto first = 1 + (static_cast<std::int64_t>(writer) * rows_per_writer);
      const auto result = run_sql(bulk_insert("events", first, rows_per_writer, label_size),
                                  fixture.catalog, session);
      if (!result.has_value()) {
        failures.fetch_add(1);
      }
    });
  }
  for (auto& thread : threads) {
    thread.join();
  }

  EXPECT_EQ(failures.load(), 0);
  const auto rows = run_select("SELECT id FROM events;", fixture.catalog, setup);
  ASSERT_TRUE(rows.has_value()) << rows.error().message;
  EXPECT_EQ(rows->rows.size(), static_cast<std::size_t>(writers) * rows_per_writer);
}

TEST(Concurrency, UncommittedDuplicatePrimaryKeyIsRejected) {
  Fixture fixture;
  Executor executor{fixture.pool, fixture.source, fixture.ctx};
  ASSERT_TRUE(
      run_sql("CREATE TABLE items (id INT PRIMARY KEY, label VARCHAR);", fixture.catalog, executor)
          .has_value());
  ASSERT_TRUE(
      run_sql("INSERT INTO items VALUES (1, 'seed');", fixture.catalog, executor).has_value());

  const auto first = fixture.tx_manager.begin();
  Executor first_session{fixture.pool, fixture.source, fixture.ctx};
  ASSERT_TRUE(
      run_sql("INSERT INTO items VALUES (2, 'first');", fixture.catalog, first_session, first)
          .has_value());

  const auto second = fixture.tx_manager.begin();
  Executor second_session{fixture.pool, fixture.source, fixture.ctx};
  const auto duplicate =
      run_sql("INSERT INTO items VALUES (2, 'second');", fixture.catalog, second_session, second);
  EXPECT_FALSE(duplicate.has_value());
  fixture.tx_manager.abort(second);

  ASSERT_TRUE(
      run_sql("INSERT INTO items VALUES (3, 'other');", fixture.catalog, first_session, first)
          .has_value());
  fixture.tx_manager.commit(first);

  const auto rows = run_select("SELECT id FROM items;", fixture.catalog, executor);
  ASSERT_TRUE(rows.has_value()) << rows.error().message;
  EXPECT_EQ(rows->rows.size(), 3U);
}

TEST(Concurrency, ConcurrentDeleteOfTheSameRowConflicts) {
  Fixture fixture;
  Executor executor{fixture.pool, fixture.source, fixture.ctx};
  ASSERT_TRUE(
      run_sql("CREATE TABLE items (id INT PRIMARY KEY, label VARCHAR);", fixture.catalog, executor)
          .has_value());
  ASSERT_TRUE(
      run_sql("INSERT INTO items VALUES (1, 'seed');", fixture.catalog, executor).has_value());

  const auto first = fixture.tx_manager.begin();
  Executor first_session{fixture.pool, fixture.source, fixture.ctx};
  ASSERT_TRUE(run_sql("DELETE FROM items WHERE id = 1;", fixture.catalog, first_session, first)
                  .has_value());

  const auto second = fixture.tx_manager.begin();
  Executor second_session{fixture.pool, fixture.source, fixture.ctx};
  const auto conflict =
      run_sql("DELETE FROM items WHERE id = 1;", fixture.catalog, second_session, second);
  EXPECT_FALSE(conflict.has_value());
  fixture.tx_manager.abort(second);

  fixture.tx_manager.commit(first);
  const auto rows = run_select("SELECT id FROM items;", fixture.catalog, executor);
  ASSERT_TRUE(rows.has_value()) << rows.error().message;
  EXPECT_TRUE(rows->rows.empty());
}

TEST(Concurrency, PrimaryKeyIsReusableAfterCommittedDelete) {
  Fixture fixture;
  Executor executor{fixture.pool, fixture.source, fixture.ctx};
  ASSERT_TRUE(
      run_sql("CREATE TABLE items (id INT PRIMARY KEY, label VARCHAR);", fixture.catalog, executor)
          .has_value());
  ASSERT_TRUE(
      run_sql("INSERT INTO items VALUES (1, 'one');", fixture.catalog, executor).has_value());
  ASSERT_TRUE(run_sql("DELETE FROM items WHERE id = 1;", fixture.catalog, executor).has_value());
  const auto reinserted =
      run_sql("INSERT INTO items VALUES (1, 'again');", fixture.catalog, executor);
  ASSERT_TRUE(reinserted.has_value()) << reinserted.error();

  const auto rows = run_select("SELECT id FROM items;", fixture.catalog, executor);
  ASSERT_TRUE(rows.has_value()) << rows.error().message;
  ASSERT_EQ(rows->rows.size(), 1U);
  EXPECT_EQ(std::get<std::int64_t>(rows->rows.at(0).at(0)), 1);
}

}  // namespace
