#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::index::BPlusTree;
using kravidb::index::BPlusTreeNode;
using kravidb::index::Key;
using kravidb::index::RowID;

constexpr int minimum_degree = 2;
constexpr int medium_degree = 4;
constexpr std::uint64_t random_seed = 20261213ULL;

void expect_bplus_invariants(const BPlusTreeNode* node, int degree, bool is_root, std::size_t depth,
                             std::optional<std::size_t>& leaf_depth) {
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->min_degree(), degree);
  EXPECT_TRUE(node->has_valid_shape());
  EXPECT_LE(node->key_count(), node->max_keys());

  if (!is_root) {
    EXPECT_GE(node->key_count(), node->min_keys());
  }

  const auto& keys = node->keys();
  for (std::size_t idx = 0; idx + 1 < keys.size(); ++idx) {
    EXPECT_LE(keys.at(idx), keys.at(idx + 1));
  }

  if (node->is_leaf()) {
    if (!leaf_depth.has_value()) {
      leaf_depth = depth;
    } else {
      EXPECT_EQ(*leaf_depth, depth) << "all leaves must share the same depth";
    }
    EXPECT_EQ(node->key_count(), node->row_ids().size());
    EXPECT_EQ(node->child_count(), 0U);
  } else {
    EXPECT_TRUE(node->row_ids().empty());
    EXPECT_EQ(node->child_count(), node->key_count() + 1);
    for (const BPlusTreeNode* child : node->children()) {
      expect_bplus_invariants(child, degree, false, depth + 1, leaf_depth);
    }
  }
}

void verify_tree(const BPlusTree& tree, int degree) {
  std::optional<std::size_t> leaf_depth;
  expect_bplus_invariants(tree.root(), degree, true, 0, leaf_depth);

  // Verify doubly-linked leaf chain matches sorted order and size.
  std::size_t count = 0;
  const BPlusTreeNode* prev = nullptr;
  const BPlusTreeNode* leaf = tree.first_leaf();
  std::optional<Key> last_key;
  while (leaf != nullptr) {
    EXPECT_TRUE(leaf->is_leaf());
    EXPECT_EQ(leaf->prev(), prev);
    for (const Key key : leaf->keys()) {
      if (last_key.has_value()) {
        EXPECT_LE(*last_key, key);
      }
      last_key = key;
      ++count;
    }
    prev = leaf;
    leaf = leaf->next();
  }
  EXPECT_EQ(count, tree.size());
}

TEST(BPlusTreeBasic, RejectsInvalidDegreeAndStartsEmpty) {
  EXPECT_THROW(BPlusTree{1}, std::invalid_argument);
  const BPlusTree tree{minimum_degree};
  EXPECT_TRUE(tree.empty());
  EXPECT_EQ(tree.size(), 0U);
  EXPECT_EQ(tree.height(), 0U);
  EXPECT_EQ(tree.search(42), std::nullopt);
  EXPECT_TRUE(tree.range_search(0, 100).empty());
}

TEST(BPlusTreeBasic, InsertSplitAndSearchAtMinimumDegree) {
  constexpr Key total_keys = 30;
  constexpr Key row_multiplier = 10;
  BPlusTree tree{minimum_degree};
  for (Key key = 1; key <= total_keys; ++key) {
    tree.insert(key, static_cast<RowID>(key * row_multiplier));
    verify_tree(tree, minimum_degree);
  }

  EXPECT_EQ(tree.size(), static_cast<std::size_t>(total_keys));
  EXPECT_GT(tree.height(), 1U);
  for (Key key = 1; key <= total_keys; ++key) {
    EXPECT_EQ(tree.search(key), static_cast<RowID>(key * row_multiplier));
  }
  EXPECT_EQ(tree.search(0), std::nullopt);
  EXPECT_EQ(tree.search(total_keys + 1), std::nullopt);
}

TEST(BPlusTreeRange, RangeSearchWalksLeafChain) {
  constexpr Key limit = 100;
  constexpr Key first_expected = 22;
  BPlusTree tree{minimum_degree};
  for (Key key = 0; key < limit; key += 2) {
    tree.insert(key, static_cast<RowID>(key + 1));
  }

  const auto slice = tree.range_search(21, 35);
  ASSERT_EQ(slice.size(), 7U);
  Key expected = first_expected;
  for (const auto& [key, row_id] : slice) {
    EXPECT_EQ(key, expected);
    EXPECT_EQ(row_id, static_cast<RowID>(expected + 1));
    expected += 2;
  }
  EXPECT_TRUE(tree.range_search(50, 10).empty());
}

TEST(BPlusTreeDelete, RemovesBorrowingMergingAndShrinkingRoot) {
  BPlusTree tree{minimum_degree};
  constexpr Key total = 80;
  constexpr Key row_offset = 100;
  for (Key key = 0; key < total; ++key) {
    tree.insert(key, static_cast<RowID>(key + row_offset));
  }
  verify_tree(tree, minimum_degree);

  // Remove non-existent key.
  EXPECT_FALSE(tree.remove(total + 5));

  // Remove every key in pseudo-random order, checking invariants after every delete.
  std::vector<Key> order(static_cast<std::size_t>(total));
  std::ranges::iota(order, Key{0});
  // NOLINTNEXTLINE(bugprone-random-generator-seed, cert-msc32-c, cert-msc51-cpp)
  std::mt19937_64 rng{random_seed};
  std::ranges::shuffle(order, rng);

  for (const Key key : order) {
    EXPECT_TRUE(tree.remove(key)) << "failed to remove key " << key;
    EXPECT_EQ(tree.search(key), std::nullopt);
    verify_tree(tree, minimum_degree);
  }

  EXPECT_TRUE(tree.empty());
  EXPECT_EQ(tree.height(), 0U);
  EXPECT_TRUE(tree.scan_all().empty());
}

TEST(BPlusTreeDelete, RemovesSpecificRowIdAmongDuplicates) {
  constexpr Key dup_key = 7;
  constexpr RowID dup_count = 12;
  BPlusTree tree{minimum_degree};
  for (RowID row = 1; row <= dup_count; ++row) {
    tree.insert(dup_key, row);
  }
  verify_tree(tree, minimum_degree);

  EXPECT_TRUE(tree.remove(dup_key, 5));
  EXPECT_FALSE(tree.remove(dup_key, 999));
  verify_tree(tree, minimum_degree);

  const auto remaining = tree.range_search(dup_key, dup_key);
  ASSERT_EQ(remaining.size(), 11U);
  for (const auto& [key, row_id] : remaining) {
    EXPECT_EQ(key, dup_key);
    EXPECT_NE(row_id, 5U);
  }
}

TEST(BPlusTreeStress, RandomizedInsertRangeAndDelete) {
  constexpr std::size_t total = 5'000;
  BPlusTree tree{medium_degree};

  std::vector<Key> keys(total);
  std::ranges::iota(keys, Key{0});
  // NOLINTNEXTLINE(bugprone-random-generator-seed, cert-msc32-c, cert-msc51-cpp)
  std::mt19937_64 rng{random_seed};
  std::ranges::shuffle(keys, rng);

  for (const Key key : keys) {
    tree.insert(key, static_cast<RowID>(key + 1));
  }
  verify_tree(tree, medium_degree);

  // Delete first half.
  for (std::size_t idx = 0; idx < total / 2; ++idx) {
    ASSERT_TRUE(tree.remove(keys.at(idx)));
  }
  verify_tree(tree, medium_degree);

  for (std::size_t idx = 0; idx < total / 2; ++idx) {
    EXPECT_EQ(tree.search(keys.at(idx)), std::nullopt);
  }
  for (std::size_t idx = total / 2; idx < total; ++idx) {
    EXPECT_EQ(tree.search(keys.at(idx)), static_cast<RowID>(keys.at(idx) + 1));
  }
}

TEST(BPlusTreeConcurrency, ConcurrentReadersAndWriter) {
  BPlusTree tree{medium_degree};
  constexpr Key initial = 1'000;
  for (Key key = 0; key < initial; ++key) {
    tree.insert(key, static_cast<RowID>(key + 1));
  }

  std::atomic<bool> done{false};
  std::thread writer{[&] {
    for (Key key = initial; key < initial * 2; ++key) {
      tree.insert(key, static_cast<RowID>(key + 1));
    }
    done.store(true, std::memory_order_release);
  }};

  std::vector<std::thread> readers;
  constexpr int reader_count = 4;
  constexpr Key probe_stride = 17;
  readers.reserve(static_cast<std::size_t>(reader_count));
  for (int idx = 0; idx < reader_count; ++idx) {
    readers.emplace_back([&] {
      while (!done.load(std::memory_order_acquire)) {
        for (Key key = 0; key < initial; key += probe_stride) {
          EXPECT_EQ(tree.search(key), static_cast<RowID>(key + 1));
        }
        const auto range = tree.range_search(100, 150);
        EXPECT_EQ(range.size(), 51U);
      }
    });
  }

  writer.join();
  for (auto& reader : readers) {
    reader.join();
  }
  EXPECT_EQ(tree.size(), static_cast<std::size_t>(initial * 2));
  verify_tree(tree, medium_degree);
}

TEST(BPlusTreePersistence, SaveAndLoadPreservesExactTreeStructure) {
  constexpr Key total_keys = 120;
  constexpr Key deleted_limit = 20;
  const auto path = std::filesystem::temp_directory_path() / "kravidb_test_bplus.idx";
  std::filesystem::remove(path);

  BPlusTree original{minimum_degree};
  for (Key key = 0; key < total_keys; ++key) {
    original.insert(key, static_cast<RowID>(key + 1));
  }
  for (Key key = 0; key < deleted_limit; ++key) {
    ASSERT_TRUE(original.remove(key));
  }
  verify_tree(original, minimum_degree);

  const auto saved = original.save(path);
  ASSERT_TRUE(saved.has_value()) << saved.error();

  auto loaded = BPlusTree::load(path);
  ASSERT_TRUE(loaded.has_value()) << loaded.error();
  EXPECT_EQ(loaded->min_degree(), original.min_degree());
  EXPECT_EQ(loaded->height(), original.height());
  EXPECT_EQ(loaded->size(), original.size());
  verify_tree(*loaded, minimum_degree);

  EXPECT_EQ(loaded->scan_all(), original.scan_all());
  EXPECT_EQ(loaded->range_search(40, 60), original.range_search(40, 60));

  // Corrupting a byte must fail checksum verification.
  {
    constexpr std::streamoff corrupt_offset = 20;
    std::fstream corrupt{path, std::ios::binary | std::ios::in | std::ios::out};
    corrupt.seekp(corrupt_offset);
    corrupt.put('X');
  }
  EXPECT_FALSE(BPlusTree::load(path).has_value());
  std::filesystem::remove(path);
}

}  // namespace
