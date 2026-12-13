/// \file
/// \brief Thread-safe B+tree implementation of the `Index` contract.

export module index.bplus_tree;

import std;
export import index.bplus_tree_node;
export import index.btree;
export import index.index;

export namespace kravidb::index {

/// \brief B+tree index with linked leaves, deletion, range scans and reader-writer locking.
///
/// Internal nodes hold separator keys only; every `(key, row_id)` pair lives in
/// leaf nodes linked in ascending key order. Read operations share a reader
/// latch and mutations take an exclusive latch.
class BPlusTree final : public Index {
  public:
  /// \brief Constructs an empty B+tree.
  /// \param degree Minimum degree `t`; must be >= 2.
  explicit BPlusTree(int degree = recommended_degree);

  BPlusTree(const BPlusTree&) = delete;
  auto operator=(const BPlusTree&) -> BPlusTree& = delete;
  BPlusTree(BPlusTree&& other) noexcept;
  auto operator=(BPlusTree&& other) noexcept -> BPlusTree&;
  ~BPlusTree() override = default;

  /// \brief Removes all entries and resets the tree to a single empty leaf.
  void clear() override;

  /// \brief True when the tree stores no entries.
  [[nodiscard]] auto empty() const noexcept -> bool override;

  /// \brief Total number of `(key, row_id)` entries stored.
  [[nodiscard]] auto size() const noexcept -> std::size_t;

  /// \brief Minimum degree `t` of the tree.
  [[nodiscard]] auto min_degree() const noexcept -> int { return degree_; }

  /// \brief Non-owning pointer to the root node (for tests and inspection).
  [[nodiscard]] auto root() const noexcept -> const BPlusTreeNode* { return root_; }

  /// \brief Non-owning pointer to the leftmost leaf (for tests and inspection).
  [[nodiscard]] auto first_leaf() const noexcept -> const BPlusTreeNode* { return first_leaf_; }

  /// \brief Height of the tree in number of levels (0 when empty).
  [[nodiscard]] auto height() const noexcept -> std::size_t;

  /// \brief Inserts `(key, row_id)` into the appropriate leaf, splitting as needed.
  void insert(Key key, RowID row_id) override;

  /// \brief Inserts `(key, row_id)` and returns structural split statistics.
  auto insert_with_stats(Key key, RowID row_id) -> InsertStats;

  /// \brief Inserts a batch of entries under one exclusive lock.
  auto bulk_insert(std::span<const std::pair<Key, RowID>> entries) -> BulkInsertStats;

  /// \brief Statistics of the last insertion performed.
  [[nodiscard]] auto last_insert_stats() const noexcept -> InsertStats override;

  /// \brief Searches for `key` and records search statistics.
  [[nodiscard]] auto search(Key key) const -> std::optional<RowID> override;

  /// \brief Searches for `key`, returning both the locator and counters.
  [[nodiscard]] auto search_with_stats(Key key) const -> SearchResult;

  /// \brief Removes one entry matching `key`, rebalancing on underflow.
  auto remove(Key key) -> bool override;

  /// \brief Removes the specific `(key, row_id)` entry, rebalancing on underflow.
  auto remove(Key key, RowID row_id) -> bool;

  /// \brief Returns all entries with `low <= key <= high` via leaf-chain scan.
  [[nodiscard]] auto range_search(Key low, Key high) const
      -> std::vector<std::pair<Key, RowID>> override;

  /// \brief Returns all entries in ascending key order by walking the leaf chain.
  [[nodiscard]] auto scan_all() const -> std::vector<std::pair<Key, RowID>>;

  /// \brief Atomically persists the built B+tree node structure to `path` with checksum.
  [[nodiscard]] auto save(const std::filesystem::path& path) const
      -> std::expected<void, std::string>;

  /// \brief Loads a checksum-verified B+tree directly from `path` without re-inserting.
  [[nodiscard]] static auto load(const std::filesystem::path& path)
      -> std::expected<BPlusTree, std::string>;

  /// \brief Statistics of the last search performed.
  [[nodiscard]] auto last_search_stats() const noexcept -> SearchStats override;

  /// \brief Resets the search statistics to zero.
  void reset_search_stats() noexcept override;

  private:
  struct PathStep {
    BPlusTreeNode* node{nullptr};
    std::size_t child_index{0};
  };

  int degree_;
  mutable std::shared_mutex latch_;
  std::vector<std::unique_ptr<BPlusTreeNode>> pool_;
  std::size_t next_node_id_{0};
  BPlusTreeNode* root_{nullptr};
  BPlusTreeNode* first_leaf_{nullptr};
  std::size_t entry_count_{0};
  mutable SearchStats last_search_stats_{};
  std::size_t splits_in_last_insert_{0};
  std::optional<Key> last_split_promoted_key_;
  bool last_new_root_created_{false};

  auto create_node(bool leaf) -> BPlusTreeNode*;
  auto insert_unlocked(std::pair<Key, RowID> entry) -> void;
  auto remove_unlocked(Key key, std::optional<RowID> target_row_id) -> bool;
  auto rebalance_after_remove(BPlusTreeNode* node, std::vector<PathStep>& path) -> void;
  auto find_leaf_with_path(Key key, std::vector<PathStep>& path, bool use_lower_bound) const
      -> BPlusTreeNode*;
  auto find_path_to_leaf(BPlusTreeNode* current, Key key, const BPlusTreeNode* target,
                         std::vector<PathStep>& path) const -> bool;
  auto search_unlocked(Key key, SearchStats& stats) const -> std::optional<RowID>;
  [[nodiscard]] auto height_unlocked() const noexcept -> std::size_t;
};

}  // namespace kravidb::index
