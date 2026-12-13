module index.btree;

import std;

namespace kravidb::index {

BTree::BTree(int degree) : degree_{degree}, root_{create_node(true)} {}

BTree::BTree(BTree&& other) noexcept
    : degree_{other.degree_},
      pool_{std::move(other.pool_)},
      next_node_id_{other.next_node_id_},
      root_{std::exchange(other.root_, nullptr)},
      last_search_stats_{other.last_search_stats_},
      splits_in_last_insert_{other.splits_in_last_insert_},
      last_split_promoted_key_{other.last_split_promoted_key_},
      last_new_root_created_{other.last_new_root_created_} {}

auto BTree::operator=(BTree&& other) noexcept -> BTree& {
  if (this != &other) {
    degree_ = other.degree_;
    pool_ = std::move(other.pool_);
    next_node_id_ = other.next_node_id_;
    root_ = std::exchange(other.root_, nullptr);
    last_search_stats_ = other.last_search_stats_;
    splits_in_last_insert_ = other.splits_in_last_insert_;
    last_split_promoted_key_ = other.last_split_promoted_key_;
    last_new_root_created_ = other.last_new_root_created_;
  }
  return *this;
}

void BTree::clear() {
  pool_.clear();
  root_ = nullptr;
  root_ = create_node(true);
  last_search_stats_ = SearchStats{};
  splits_in_last_insert_ = 0;
  last_split_promoted_key_.reset();
  last_new_root_created_ = false;
}

auto BTree::empty() const noexcept -> bool {
  return root_ == nullptr || root_->is_empty();
}

auto BTree::height() const noexcept -> std::size_t {
  std::size_t levels = 0;
  for (const BTreeNode* node = root_; node != nullptr && !node->is_leaf();
       node = node->children().front()) {
    ++levels;
  }
  return levels;
}

auto BTree::search_with_stats(Key key) const -> SearchResult {
  SearchResult result{};
  const BTreeNode* node = root_;

  while (node != nullptr) {
    ++result.stats.node_accesses;

    const std::size_t index = node->lower_bound_index(key, result.stats.key_comparisons);

    if (index < node->key_count()) {
      ++result.stats.key_comparisons;
      if (node->keys().at(index) == key) {
        result.row_id = node->row_ids().at(index);
        return result;
      }
    }

    if (node->is_leaf() || index >= node->child_count()) {
      break;
    }
    node = node->children().at(index);
  }
  return result;
}

auto BTree::search(Key key) const -> std::optional<RowID> {
  const SearchResult result = search_with_stats(key);
  last_search_stats_ = result.stats;
  return result.row_id;
}

auto BTree::search_trace(Key key) const -> SearchTrace {
  SearchTrace trace{};
  const BTreeNode* node = root_;

  while (node != nullptr) {
    ++trace.stats.node_accesses;

    const std::size_t index = node->lower_bound_index(key, trace.stats.key_comparisons);
    const std::size_t count = node->key_count();
    const std::size_t last = count == 0 ? 0 : count - 1;
    const std::size_t checked = index >= count ? last : index;

    if (index < count) {
      ++trace.stats.key_comparisons;
      const Key probe = node->keys().at(index);
      if (probe == key) {
        trace.path.push_back(SearchPathStep{
            .node_id = node->id(),
            .key_index = checked,
            .comparison = SearchPathStep::Comparison::Equal,
        });
        trace.row_id = node->row_ids().at(index);
        return trace;
      }
      trace.path.push_back(SearchPathStep{
          .node_id = node->id(),
          .key_index = checked,
          .comparison =
              probe > key ? SearchPathStep::Comparison::Less : SearchPathStep::Comparison::Greater,
      });
    } else {
      trace.path.push_back(SearchPathStep{
          .node_id = node->id(),
          .key_index = checked,
          .comparison = SearchPathStep::Comparison::Greater,
      });
    }

    if (node->is_leaf() || index >= node->child_count()) {
      break;
    }
    node = node->children().at(index);
  }
  return trace;
}

void BTree::insert(Key key, RowID row_id) {
  splits_in_last_insert_ = 0;
  last_split_promoted_key_.reset();
  last_new_root_created_ = false;

  BTreeNode* old_root = root_;
  if (old_root->is_full()) {
    BTreeNode* new_root = create_node(false);
    root_ = new_root;
    new_root->children().push_back(old_root);
    split_child(new_root, 0, old_root);
    insert_non_full(new_root, key, row_id);
    last_new_root_created_ = true;
  } else {
    insert_non_full(old_root, key, row_id);
  }
}

auto BTree::last_insert_stats() const noexcept -> InsertStats {
  return InsertStats{
      .split_occurred = splits_in_last_insert_ > 0,
      .promoted_key = last_split_promoted_key_,
      .new_root_created = last_new_root_created_,
  };
}

auto BTree::insert_with_stats(Key key, RowID row_id) -> InsertStats {
  insert(key, row_id);
  return last_insert_stats();
}

auto BTree::bulk_insert(std::span<const std::pair<Key, RowID>> entries) -> BulkInsertStats {
  BulkInsertStats stats{.inserted = entries.size()};
  for (const auto& [key, row_id] : entries) {
    if (insert_with_stats(key, row_id).split_occurred) {
      ++stats.split_events;
    }
  }
  stats.height = height();
  return stats;
}

void BTree::split_child(BTreeNode* parent, std::size_t index, BTreeNode* child) {
  BTreeNode* new_child = create_node(child->is_leaf());
  const auto min_degree = static_cast<std::size_t>(degree_);
  const auto split_offset = static_cast<std::ptrdiff_t>(min_degree);

  new_child->keys().assign(child->keys().begin() + split_offset, child->keys().end());
  new_child->row_ids().assign(child->row_ids().begin() + split_offset, child->row_ids().end());

  if (!child->is_leaf()) {
    new_child->children().assign(child->children().begin() + split_offset, child->children().end());
  }

  const Key promoted_key = child->keys().at(min_degree - 1);
  const RowID promoted_row_id = child->row_ids().at(min_degree - 1);

  child->keys().resize(min_degree - 1);
  child->row_ids().resize(min_degree - 1);
  if (!child->is_leaf()) {
    child->children().resize(min_degree);
  }

  const auto key_offset = static_cast<std::ptrdiff_t>(index);
  const auto child_offset = static_cast<std::ptrdiff_t>(index + 1);
  parent->children().insert(parent->children().begin() + child_offset, new_child);
  parent->keys().insert(parent->keys().begin() + key_offset, promoted_key);
  parent->row_ids().insert(parent->row_ids().begin() + key_offset, promoted_row_id);

  ++splits_in_last_insert_;
  last_split_promoted_key_ = promoted_key;
}

void BTree::insert_non_full(BTreeNode* node, Key key, RowID row_id) {
  const auto position = std::ranges::upper_bound(node->keys(), key);
  auto index = static_cast<std::size_t>(std::distance(node->keys().begin(), position));

  if (node->is_leaf()) {
    const auto offset = static_cast<std::ptrdiff_t>(index);
    node->keys().insert(node->keys().begin() + offset, key);
    node->row_ids().insert(node->row_ids().begin() + offset, row_id);
    return;
  }

  BTreeNode* child = node->children().at(index);
  if (child->is_full()) {
    split_child(node, index, child);
    if (key > node->keys().at(index)) {
      ++index;
    }
  }
  insert_non_full(node->children().at(index), key, row_id);
}

auto BTree::create_node(bool leaf) -> BTreeNode* {
  pool_.push_back(std::make_unique<BTreeNode>(degree_, leaf, next_node_id_++));
  return pool_.back().get();
}

auto BTree::remove(Key /*key*/) -> bool {
  return false;
}

auto BTree::range_search(Key low, Key high) const -> std::vector<std::pair<Key, RowID>> {
  std::vector<std::pair<Key, RowID>> results;
  if (root_ == nullptr || low > high) {
    return results;
  }
  const auto walk = [&](const auto& self, const BTreeNode* node) -> void {
    if (node == nullptr) {
      return;
    }
    const auto& keys = node->keys();
    const auto& row_ids = node->row_ids();
    for (std::size_t idx = 0; idx < keys.size(); ++idx) {
      if (!node->is_leaf() && keys.at(idx) >= low) {
        self(self, node->children().at(idx));
      }
      if (keys.at(idx) >= low && keys.at(idx) <= high) {
        results.emplace_back(keys.at(idx), row_ids.at(idx));
      }
      if (keys.at(idx) > high) {
        return;
      }
    }
    if (!node->is_leaf()) {
      self(self, node->children().at(keys.size()));
    }
  };
  walk(walk, root_);
  return results;
}

}  // namespace kravidb::index
