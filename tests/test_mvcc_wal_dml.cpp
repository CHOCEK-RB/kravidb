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
using kravidb::storage::DirectoryPageSource;
using kravidb::storage::FileWal;
using kravidb::storage::HeapFile;
using kravidb::storage::MemoryPageSource;
using kravidb::storage::NoopWal;
using kravidb::storage::TableCatalog;
using kravidb::storage::TransactionManager;

constexpr std::size_t test_buffer_frames = 64;

[[nodiscard]] auto run_sql(std::string_view sql_text, TableCatalog& catalog, Executor& executor,
                           std::optional<kravidb::storage::TxID> active_xid = std::nullopt,
                           const std::atomic<bool>* cancel_flag = nullptr)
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
    auto res = executor.execute_insert(*insert_stmt, active_xid, cancel_flag);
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
                              Executor& executor,
                              std::optional<kravidb::storage::TxID> active_xid = std::nullopt)
    -> kravidb::execution::ExecutionResult {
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
  return executor.execute(*plan, active_xid);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] auto build_bulk_insert_sql(std::string_view table, std::int64_t from_id,
                                         std::int64_t count) -> std::string {
  std::string sql = "INSERT INTO " + std::string{table} + " VALUES ";
  for (std::int64_t offset = 0; offset < count; ++offset) {
    if (offset > 0) {
      sql += ", ";
    }
    const auto row_id = from_id + offset;
    sql += "(" + std::to_string(row_id) + ", 'row_" + std::to_string(row_id) + "')";
  }
  sql += ';';
  return sql;
}

TEST(SqlDdlDml, CreateInsertSelectWithBPlusTreeAndDelete) {
  TableCatalog catalog;
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{test_buffer_frames, source, wal};
  IndexManager indexes;
  TransactionManager tx_manager;
  const ExecutionContext ctx{
      .catalog = &catalog,
      .indexes = &indexes,
      .tx_manager = &tx_manager,
      .wal = &wal,
  };
  Executor executor{pool, source, ctx};

  ASSERT_TRUE(run_sql("CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR, active BOOLEAN);",
                      catalog, executor)
                  .has_value());

  const auto inserted =
      run_sql("INSERT INTO users VALUES (1, 'Ana', true), (2, 'Luis', false), (3, 'Mia', true);",
              catalog, executor);
  ASSERT_TRUE(inserted.has_value()) << inserted.error();
  EXPECT_EQ(*inserted, 3U);

  // Duplicate PK must be rejected atomically.
  const auto dup =
      run_sql("INSERT INTO users VALUES (4, 'New', true), (2, 'Dup', false);", catalog, executor);
  EXPECT_FALSE(dup.has_value());

  // Point lookup uses Volcano IndexScanOperator over B+Tree.
  const auto point = run_select("SELECT id, name FROM users WHERE id = 2;", catalog, executor);
  ASSERT_TRUE(point.has_value()) << point.error().message;
  EXPECT_TRUE(point->used_index);
  ASSERT_EQ(point->rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(point->rows.at(0).at(1)), "Luis");

  // Range lookup uses B+Tree leaf chain.
  const auto range =
      run_select("SELECT id FROM users WHERE id >= 2 AND id <= 3;", catalog, executor);
  ASSERT_TRUE(range.has_value()) << range.error().message;
  EXPECT_TRUE(range->used_index);
  EXPECT_EQ(range->rows.size(), 2U);

  // DELETE removes row logically via MVCC xmax; row 4 from aborted batch is also absent.
  const auto deleted = run_sql("DELETE FROM users WHERE id = 2;", catalog, executor);
  ASSERT_TRUE(deleted.has_value()) << deleted.error();
  EXPECT_EQ(*deleted, 1U);

  const auto after = run_select("SELECT id FROM users;", catalog, executor);
  ASSERT_TRUE(after.has_value());
  ASSERT_EQ(after->rows.size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(after->rows.at(0).at(0)), 1);
  EXPECT_EQ(std::get<std::int64_t>(after->rows.at(1).at(0)), 3);
}

TEST(MvccConcurrency, BulkInsertWithConcurrentSelectSeesConsistentSnapshots) {
  constexpr std::int64_t initial_rows = 50;
  constexpr std::int64_t bulk_rows = 400;
  constexpr int reader_threads = 4;

  TableCatalog catalog;
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{test_buffer_frames, source, wal};
  IndexManager indexes;
  TransactionManager tx_manager;
  const ExecutionContext ctx{
      .catalog = &catalog,
      .indexes = &indexes,
      .tx_manager = &tx_manager,
      .wal = &wal,
  };
  Executor setup_exec{pool, source, ctx};

  ASSERT_TRUE(
      run_sql("CREATE TABLE items (id INT PRIMARY KEY, label VARCHAR);", catalog, setup_exec)
          .has_value());
  ASSERT_TRUE(
      run_sql(build_bulk_insert_sql("items", 1, initial_rows), catalog, setup_exec).has_value());

  const std::string bulk_sql = build_bulk_insert_sql("items", initial_rows + 1, bulk_rows);
  std::atomic<bool> writer_done{false};
  std::atomic<bool> saw_partial_read{false};
  std::atomic<std::size_t> total_selects{0};

  std::thread writer{[&] {
    Executor writer_exec{pool, source, ctx};
    const auto res = run_sql(bulk_sql, catalog, writer_exec);
    EXPECT_TRUE(res.has_value()) << (res ? "" : res.error());
    writer_done.store(true, std::memory_order_release);
  }};

  std::vector<std::thread> readers;
  readers.reserve(static_cast<std::size_t>(reader_threads));
  for (int idx = 0; idx < reader_threads; ++idx) {
    readers.emplace_back([&] {
      Executor reader_exec{pool, source, ctx};
      while (!writer_done.load(std::memory_order_acquire)) {
        const auto res = run_select("SELECT id FROM items;", catalog, reader_exec);
        ASSERT_TRUE(res.has_value()) << res.error().message;
        const std::size_t count = res->rows.size();
        if (count != static_cast<std::size_t>(initial_rows) &&
            count != static_cast<std::size_t>(initial_rows + bulk_rows)) {
          saw_partial_read.store(true, std::memory_order_release);
        }
        ++total_selects;
      }
    });
  }

  writer.join();
  for (auto& reader : readers) {
    reader.join();
  }

  EXPECT_FALSE(saw_partial_read.load()) << "SELECT observed a partial/dirty bulk insert";
  EXPECT_GT(total_selects.load(), 0U);

  const auto final_res = run_select("SELECT id FROM items;", catalog, setup_exec);
  ASSERT_TRUE(final_res.has_value());
  EXPECT_EQ(final_res->rows.size(), static_cast<std::size_t>(initial_rows + bulk_rows));
}

TEST(MvccAbort, AbruptCancelMidBulkInsertRollsBackAtomically) {
  constexpr std::int64_t initial_rows = 10;
  constexpr std::int64_t bulk_rows = 200;

  TableCatalog catalog;
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{test_buffer_frames, source, wal};
  IndexManager indexes;
  TransactionManager tx_manager;
  const ExecutionContext ctx{
      .catalog = &catalog,
      .indexes = &indexes,
      .tx_manager = &tx_manager,
      .wal = &wal,
  };
  Executor executor{pool, source, ctx};

  ASSERT_TRUE(run_sql("CREATE TABLE logs (id INT PRIMARY KEY, msg VARCHAR);", catalog, executor)
                  .has_value());
  ASSERT_TRUE(
      run_sql(build_bulk_insert_sql("logs", 1, initial_rows), catalog, executor).has_value());

  std::atomic<bool> cancel_flag{true};
  const auto cancelled = run_sql(build_bulk_insert_sql("logs", initial_rows + 1, bulk_rows),
                                 catalog, executor, std::nullopt, &cancel_flag);
  EXPECT_FALSE(cancelled.has_value());

  const auto after = run_select("SELECT id FROM logs;", catalog, executor);
  ASSERT_TRUE(after.has_value());
  EXPECT_EQ(after->rows.size(), static_cast<std::size_t>(initial_rows));
}

TEST(FileWalRecovery, RecoversCommittedAndHidesUncommittedAfterCrash) {
  constexpr std::int64_t committed_rows = 20;
  constexpr std::int64_t uncommitted_rows = 15;

  const auto temp_dir = std::filesystem::temp_directory_path() / "kravidb_test_wal_recovery";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  // Phase 1: commit 20 rows, then simulate an abrupt crash during a 15-row uncommitted insert.
  {
    TableCatalog catalog;
    catalog.bind_path(temp_dir / "catalog.tsv");
    DirectoryPageSource source{temp_dir};
    FileWal wal{temp_dir / "wal.log"};
    ClockSweepBufferPool pool{test_buffer_frames, source, wal};
    IndexManager indexes;
    TransactionManager tx_manager;
    const ExecutionContext ctx{
        .catalog = &catalog,
        .indexes = &indexes,
        .tx_manager = &tx_manager,
        .wal = &wal,
    };
    Executor executor{pool, source, ctx};

    ASSERT_TRUE(
        run_sql("CREATE TABLE events (id INT PRIMARY KEY, body VARCHAR);", catalog, executor)
            .has_value());
    ASSERT_TRUE(
        run_sql(build_bulk_insert_sql("events", 1, committed_rows), catalog, executor).has_value());

    // Start an explicit transaction, insert 15 rows, flush dirty heap pages to disk,
    // and never commit (simulating SIGKILL / power loss mid-INSERT).
    const auto crashed_xid = tx_manager.begin();
    ASSERT_TRUE(run_sql(build_bulk_insert_sql("events", committed_rows + 1, uncommitted_rows),
                        catalog, executor, crashed_xid)
                    .has_value());
    pool.flush_all();
    wal.flush(std::numeric_limits<kravidb::storage::LSN>::max());
    wal.close();

    // Append corrupted torn tail bytes to wal.log to verify checksum stops cleanly.
    std::ofstream corrupt{temp_dir / "wal.log", std::ios::binary | std::ios::app};
    const std::string garbage = "TORN_TAIL_BYTES";
    corrupt.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
  }

  // Phase 2: restart from disk, run WAL recovery, rebuild B+Tree, and verify visibility.
  {
    auto catalog = TableCatalog::load(temp_dir / "catalog.tsv");
    ASSERT_TRUE(catalog.has_value()) << catalog.error();
    DirectoryPageSource source{temp_dir};
    FileWal wal{temp_dir / "wal.log"};
    ClockSweepBufferPool pool{test_buffer_frames, source, wal};
    TransactionManager tx_manager;

    const auto stats = kravidb::storage::recover_from_wal(wal, tx_manager, pool, source);
    EXPECT_EQ(stats.committed_txs, 1U);
    EXPECT_EQ(stats.aborted_txs, 1U);

    IndexManager indexes;
    indexes.rebuild_all(*catalog, pool, source, tx_manager);

    const ExecutionContext ctx{
        .catalog = &*catalog,
        .indexes = &indexes,
        .tx_manager = &tx_manager,
        .wal = &wal,
    };
    Executor executor{pool, source, ctx};

    const auto all = run_select("SELECT id FROM events;", *catalog, executor);
    ASSERT_TRUE(all.has_value()) << all.error().message;
    EXPECT_EQ(all->rows.size(), static_cast<std::size_t>(committed_rows));

    const auto hit = run_select("SELECT id FROM events WHERE id = 15;", *catalog, executor);
    ASSERT_TRUE(hit.has_value());
    EXPECT_TRUE(hit->used_index);
    EXPECT_EQ(hit->rows.size(), 1U);

    const auto miss = run_select("SELECT id FROM events WHERE id = 25;", *catalog, executor);
    ASSERT_TRUE(miss.has_value());
    EXPECT_TRUE(miss->rows.empty());
  }

  std::filesystem::remove_all(temp_dir);
}

TEST(FileWalRecovery, RedoesCommittedInsertMissingFromHeapPages) {
  constexpr std::int64_t durable_id = 99;
  const auto temp_dir = std::filesystem::temp_directory_path() / "kravidb_test_wal_redo";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  {
    FileWal wal{temp_dir / "wal.log"};
    TransactionManager tx_manager;
    const auto xid = tx_manager.begin();
    const kravidb::storage::Tuple tuple{
        {kravidb::storage::Field{durable_id}, kravidb::storage::Field{std::string{"durable"}}},
        xid,
        kravidb::storage::invalid_xid,
    };
    static_cast<void>(wal.insert(kravidb::storage::make_heap_insert_record(xid, 1, 0, tuple)));
    const auto commit_lsn = wal.insert(kravidb::storage::make_tx_commit_record(xid));
    wal.flush(commit_lsn);
    wal.close();
  }

  {
    DirectoryPageSource source{temp_dir};
    FileWal wal{temp_dir / "wal.log"};
    ClockSweepBufferPool pool{test_buffer_frames, source, wal};
    TransactionManager tx_manager;

    const auto stats = kravidb::storage::recover_from_wal(wal, tx_manager, pool, source);
    EXPECT_EQ(stats.committed_txs, 1U);
    EXPECT_EQ(stats.redone_inserts, 1U);

    HeapFile heap{pool, source,
                  kravidb::storage::RelFileNode{.tablespace = 1, .database = 1, .relation = 1}};
    std::size_t found = 0;
    heap.scan([&](kravidb::storage::RowID, const kravidb::storage::Tuple& row) -> bool {
      if (std::get<std::int64_t>(row.fields().at(0)) == durable_id) {
        ++found;
      }
      return true;
    });
    EXPECT_EQ(found, 1U);
  }

  std::filesystem::remove_all(temp_dir);
}

TEST(IndexPersistence, PersistsBPlusTreeToDiskAndReloadsOnRestart) {
  constexpr std::int64_t row_count = 60;
  const auto temp_dir = std::filesystem::temp_directory_path() / "kravidb_test_idx_persist";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  std::uint32_t relation_id = 0;
  {
    TableCatalog catalog;
    catalog.bind_path(temp_dir / "catalog.tsv");
    DirectoryPageSource source{temp_dir};
    FileWal wal{temp_dir / "wal.log"};
    ClockSweepBufferPool pool{test_buffer_frames, source, wal};
    IndexManager indexes;
    indexes.bind_directory(temp_dir);
    TransactionManager tx_manager;
    const ExecutionContext ctx{
        .catalog = &catalog,
        .indexes = &indexes,
        .tx_manager = &tx_manager,
        .wal = &wal,
    };
    Executor executor{pool, source, ctx};

    ASSERT_TRUE(
        run_sql("CREATE TABLE products (id INT PRIMARY KEY, title VARCHAR);", catalog, executor)
            .has_value());
    ASSERT_TRUE(
        run_sql(build_bulk_insert_sql("products", 1, row_count), catalog, executor).has_value());
    pool.flush_all();
    wal.close();

    const auto* meta = catalog.table("products");
    ASSERT_NE(meta, nullptr);
    relation_id = meta->relation;
    const auto idx_file = indexes.index_path(relation_id);
    ASSERT_TRUE(idx_file.has_value());
    EXPECT_TRUE(std::filesystem::exists(*idx_file));
  }

  // Clean restart: IndexManager loads the saved B+Tree directly from `<relation>.idx`.
  {
    auto catalog = TableCatalog::load(temp_dir / "catalog.tsv");
    ASSERT_TRUE(catalog.has_value()) << catalog.error();
    DirectoryPageSource source{temp_dir};
    FileWal wal{temp_dir / "wal.log"};
    ClockSweepBufferPool pool{test_buffer_frames, source, wal};
    TransactionManager tx_manager;
    static_cast<void>(kravidb::storage::recover_from_wal(wal, tx_manager, pool, source));

    IndexManager indexes;
    indexes.bind_directory(temp_dir);
    const auto stats = indexes.load_or_rebuild_all(*catalog, pool, source, tx_manager, false);
    EXPECT_EQ(stats.loaded_from_disk, 1U);
    EXPECT_EQ(stats.rebuilt_from_heap, 0U);

    const ExecutionContext ctx{
        .catalog = &*catalog,
        .indexes = &indexes,
        .tx_manager = &tx_manager,
        .wal = &wal,
    };
    Executor executor{pool, source, ctx};

    const auto hit =
        run_select("SELECT id, title FROM products WHERE id = 42;", *catalog, executor);
    ASSERT_TRUE(hit.has_value()) << hit.error().message;
    EXPECT_TRUE(hit->used_index);
    ASSERT_EQ(hit->rows.size(), 1U);
    EXPECT_EQ(std::get<std::string>(hit->rows.at(0).at(1)), "row_42");
  }

  std::filesystem::remove_all(temp_dir);
}

}  // namespace
