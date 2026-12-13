/// \file
/// \brief B+tree node (`BPlusTreeNode`) and its invariants.

export module index.bplus_tree_node;

import std;
export import index.btree_node;

export namespace kravidb::index {

/// \brief Node of a B+tree with minimum degree `t` (at most `2t - 1` keys).
///
/// Internal nodes store only separator keys and `keys + 1` child pointers.
/// Leaf nodes store `(key, row_id)` entries and form a doubly linked list via
/// `prev()` and `next()` for ordered range scans.
class BPlusTreeNode {
  public:
  /// \brief Creates an empty B+tree node.
  /// \param degree Minimum degree `t`; must be >= 2.
  /// \param leaf True for a leaf node, false for an internal node.
  /// \param id Stable identifier assigned by the owning tree.
  explicit BPlusTreeNode(int degree, bool leaf, std::size_t id = 0)
      : degree_{validate_degree(degree)}, is_leaf_{leaf}, id_{id} {
    keys_.reserve(max_keys() + 1);
    if (is_leaf_) {
      row_ids_.reserve(max_keys() + 1);
    } else {
      children_.reserve(max_children() + 1);
    }
  }

  BPlusTreeNode(const BPlusTreeNode&) = delete;
  auto operator=(const BPlusTreeNode&) -> BPlusTreeNode& = delete;
  BPlusTreeNode(BPlusTreeNode&&) = delete;
  auto operator=(BPlusTreeNode&&) -> BPlusTreeNode& = delete;
  ~BPlusTreeNode() = default;

  /// \brief Minimum degree `t` of the node.
  [[nodiscard]] auto min_degree() const noexcept -> int { return degree_; }

  /// \brief True when this node is a leaf.
  [[nodiscard]] auto is_leaf() const noexcept -> bool { return is_leaf_; }

  /// \brief Stable identifier of the node within its tree.
  [[nodiscard]] auto id() const noexcept -> std::size_t { return id_; }

  /// \brief Maximum number of keys in a steady-state node (`2t - 1`).
  [[nodiscard]] auto max_keys() const noexcept -> std::size_t {
    return (2 * static_cast<std::size_t>(degree_)) - 1;
  }

  /// \brief Minimum number of keys in a non-root node (`t - 1`).
  [[nodiscard]] auto min_keys() const noexcept -> std::size_t {
    return static_cast<std::size_t>(degree_) - 1;
  }

  /// \brief Maximum number of children in an internal node (`2t`).
  [[nodiscard]] auto max_children() const noexcept -> std::size_t {
    return 2 * static_cast<std::size_t>(degree_);
  }

  /// \brief Number of keys currently stored.
  [[nodiscard]] auto key_count() const noexcept -> std::size_t { return keys_.size(); }

  /// \brief Number of children currently stored (0 for leaves).
  [[nodiscard]] auto child_count() const noexcept -> std::size_t { return children_.size(); }

  /// \brief True when the node has no keys.
  [[nodiscard]] auto is_empty() const noexcept -> bool { return keys_.empty(); }

  /// \brief Checks steady-state structural invariants of this node.
  [[nodiscard]] auto has_valid_shape() const noexcept -> bool {
    if (keys_.size() > max_keys()) {
      return false;
    }
    if (is_leaf_) {
      return keys_.size() == row_ids_.size() && children_.empty();
    }
    return row_ids_.empty() && children_.size() == keys_.size() + 1 && next_ == nullptr &&
           prev_ == nullptr;
  }

  /// \brief First key index where `keys[i] >= key`.
  [[nodiscard]] auto lower_bound_index(Key key, std::size_t& comparisons) const -> std::size_t {
    const auto position =
        std::ranges::lower_bound(keys_, key, [&comparisons](Key lhs, Key rhs) -> bool {
          ++comparisons;
          return lhs < rhs;
        });
    return static_cast<std::size_t>(std::distance(keys_.begin(), position));
  }

  /// \brief First key index where `keys[i] > key` (internal-node routing).
  [[nodiscard]] auto upper_bound_index(Key key, std::size_t& comparisons) const -> std::size_t {
    const auto position =
        std::ranges::upper_bound(keys_, key, [&comparisons](Key lhs, Key rhs) -> bool {
          ++comparisons;
          return lhs < rhs;
        });
    return static_cast<std::size_t>(std::distance(keys_.begin(), position));
  }

  [[nodiscard]] auto keys() noexcept -> std::vector<Key>& { return keys_; }
  [[nodiscard]] auto keys() const noexcept -> const std::vector<Key>& { return keys_; }

  [[nodiscard]] auto row_ids() noexcept -> std::vector<RowID>& { return row_ids_; }
  [[nodiscard]] auto row_ids() const noexcept -> const std::vector<RowID>& { return row_ids_; }

  [[nodiscard]] auto children() noexcept -> std::vector<BPlusTreeNode*>& { return children_; }
  [[nodiscard]] auto children() const noexcept -> const std::vector<BPlusTreeNode*>& {
    return children_;
  }

  /// \brief Next leaf in ascending key order, or nullptr for internal nodes / rightmost leaf.
  [[nodiscard]] auto next() const noexcept -> BPlusTreeNode* { return next_; }
  auto set_next(BPlusTreeNode* node) noexcept -> void { next_ = node; }

  /// \brief Previous leaf in ascending key order, or nullptr for internal nodes / leftmost leaf.
  [[nodiscard]] auto prev() const noexcept -> BPlusTreeNode* { return prev_; }
  auto set_prev(BPlusTreeNode* node) noexcept -> void { prev_ = node; }

  private:
  int degree_;
  bool is_leaf_;
  std::size_t id_;
  std::vector<Key> keys_;
  std::vector<RowID> row_ids_;
  std::vector<BPlusTreeNode*> children_;
  BPlusTreeNode* next_{nullptr};
  BPlusTreeNode* prev_{nullptr};

  static auto validate_degree(int degree) -> int {
    if (degree < 2) {
      throw std::invalid_argument{"BPlusTreeNode: minimum degree t must be >= 2"};
    }
    return degree;
  }
};

}  // namespace kravidb::index
