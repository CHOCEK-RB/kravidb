#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::storage::BufferPool;
using kravidb::storage::ClockSweepBufferPool;
using kravidb::storage::decode_row_id;
using kravidb::storage::encode_row_id;
using kravidb::storage::Field;
using kravidb::storage::HeapFile;
using kravidb::storage::MemoryPageSource;
using kravidb::storage::NoopWal;
using kravidb::storage::RelFileNode;
using kravidb::storage::RowID;
using kravidb::storage::RowLocation;
using kravidb::storage::Tuple;

constexpr RelFileNode test_relation{.tablespace = 1, .database = 2, .relation = 3};
constexpr std::size_t cache_frames = 8;
constexpr std::size_t long_text_bytes = 500;
constexpr std::int64_t persisted_id = 7;

[[nodiscard]] auto make_tuple(std::int64_t id, std::string name) -> Tuple {
  return Tuple{std::vector<Field>{id, std::move(name)}};
}

TEST(HeapFile, AppendsAndReadsTuples) {
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{cache_frames, source, wal};
  HeapFile heap{pool, source, test_relation};

  const auto first = heap.append(make_tuple(1, "Ana"));
  const auto second = heap.append(make_tuple(2, "Luis"));

  EXPECT_EQ(decode_row_id(first).page_id, 0U);
  EXPECT_EQ(decode_row_id(first).slot_id, 0U);
  EXPECT_EQ(decode_row_id(second).slot_id, 1U);
  EXPECT_EQ(heap.page_count(), 1U);

  const auto stored = heap.read(first);
  ASSERT_TRUE(stored.has_value());
  ASSERT_EQ(stored->fields().size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(stored->fields().at(0)), 1);
  EXPECT_EQ(std::get<std::string>(stored->fields().at(1)), "Ana");
}

TEST(HeapFile, ExtendsWhenTheLastPageIsFull) {
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{cache_frames, source, wal};
  HeapFile heap{pool, source, test_relation};

  constexpr std::size_t row_count = 100;
  for (std::size_t index = 0; index < row_count; ++index) {
    static_cast<void>(heap.append(
        make_tuple(static_cast<std::int64_t>(index), std::string(long_text_bytes, 'x'))));
  }

  EXPECT_GT(heap.page_count(), 1U);

  std::size_t seen = 0;
  heap.scan([&seen](RowID, const Tuple&) {
    ++seen;
    return true;
  });
  EXPECT_EQ(seen, row_count);
}

TEST(HeapFile, RejectsInvalidRowIds) {
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{cache_frames, source, wal};
  HeapFile heap{pool, source, test_relation};

  static_cast<void>(heap.append(make_tuple(1, "Ana")));

  const auto missing_page = encode_row_id(RowLocation{.page_id = 99, .slot_id = 0});
  const auto missing_slot = encode_row_id(RowLocation{.page_id = 0, .slot_id = 99});

  EXPECT_FALSE(heap.read(missing_page).has_value());
  EXPECT_FALSE(heap.read(missing_slot).has_value());
}

TEST(HeapFile, FlushesAndReadsFromANewPool) {
  MemoryPageSource source;
  NoopWal wal;
  {
    ClockSweepBufferPool pool{cache_frames, source, wal};
    HeapFile heap{pool, source, test_relation};
    static_cast<void>(heap.append(make_tuple(persisted_id, "persistente")));
    heap.flush();
  }

  ClockSweepBufferPool pool{cache_frames, source, wal};
  HeapFile heap{pool, source, test_relation};
  const auto row = heap.read(encode_row_id(RowLocation{.page_id = 0, .slot_id = 0}));

  ASSERT_TRUE(row.has_value());
  EXPECT_EQ(std::get<std::int64_t>(row->fields().at(0)), persisted_id);
  EXPECT_EQ(std::get<std::string>(row->fields().at(1)), "persistente");
}

}  // namespace
