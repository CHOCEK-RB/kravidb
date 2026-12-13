/// \file
/// \brief Implementation of `BPlusTree`.

module index.bplus_tree;

import std;

namespace kravidb::index {

BPlusTree::BPlusTree(int degree) : degree_{degree}, root_{create_node(true)}, first_leaf_{root_} {}

BPlusTree::BPlusTree(BPlusTree&& other) noexcept
    : degree_{other.degree_},
      pool_{std::move(other.pool_)},
      next_node_id_{other.next_node_id_},
      root_{other.root_},
      first_leaf_{other.first_leaf_},
      entry_count_{other.entry_count_},
      last_search_stats_{other.last_search_stats_},
      splits_in_last_insert_{other.splits_in_last_insert_},
      last_split_promoted_key_{other.last_split_promoted_key_},
      last_new_root_created_{other.last_new_root_created_} {
  other.root_ = nullptr;
  other.first_leaf_ = nullptr;
  other.entry_count_ = 0;
  other.next_node_id_ = 0;
}

auto BPlusTree::operator=(BPlusTree&& other) noexcept -> BPlusTree& {
  if (this != &other) {
    degree_ = other.degree_;
    pool_ = std::move(other.pool_);
    next_node_id_ = other.next_node_id_;
    root_ = other.root_;
    first_leaf_ = other.first_leaf_;
    entry_count_ = other.entry_count_;
    last_search_stats_ = other.last_search_stats_;
    splits_in_last_insert_ = other.splits_in_last_insert_;
    last_split_promoted_key_ = other.last_split_promoted_key_;
    last_new_root_created_ = other.last_new_root_created_;
    other.root_ = nullptr;
    other.first_leaf_ = nullptr;
    other.entry_count_ = 0;
    other.next_node_id_ = 0;
  }
  return *this;
}

void BPlusTree::clear() {
  const std::unique_lock lock{latch_};
  pool_.clear();
  next_node_id_ = 0;
  root_ = create_node(true);
  first_leaf_ = root_;
  entry_count_ = 0;
  last_search_stats_ = SearchStats{};
  splits_in_last_insert_ = 0;
  last_split_promoted_key_.reset();
  last_new_root_created_ = false;
}

auto BPlusTree::empty() const noexcept -> bool {
  const std::shared_lock lock{latch_};
  return entry_count_ == 0;
}

auto BPlusTree::size() const noexcept -> std::size_t {
  const std::shared_lock lock{latch_};
  return entry_count_;
}

auto BPlusTree::height_unlocked() const noexcept -> std::size_t {
  if (entry_count_ == 0 || root_ == nullptr) {
    return 0;
  }
  std::size_t levels = 1;
  const BPlusTreeNode* current = root_;
  while (!current->is_leaf()) {
    current = current->children().at(0);
    ++levels;
  }
  return levels;
}

auto BPlusTree::height() const noexcept -> std::size_t {
  const std::shared_lock lock{latch_};
  return height_unlocked();
}

auto BPlusTree::last_insert_stats() const noexcept -> InsertStats {
  const std::shared_lock lock{latch_};
  return InsertStats{
      .split_occurred = splits_in_last_insert_ > 0,
      .promoted_key = last_split_promoted_key_,
      .new_root_created = last_new_root_created_,
  };
}

auto BPlusTree::last_search_stats() const noexcept -> SearchStats {
  const std::shared_lock lock{latch_};
  return last_search_stats_;
}

void BPlusTree::reset_search_stats() noexcept {
  const std::unique_lock lock{latch_};
  last_search_stats_ = SearchStats{};
}

void BPlusTree::insert(Key key, RowID row_id) {
  const std::unique_lock lock{latch_};
  insert_unlocked({key, row_id});
}

auto BPlusTree::insert_with_stats(Key key, RowID row_id) -> InsertStats {
  const std::unique_lock lock{latch_};
  insert_unlocked({key, row_id});
  return InsertStats{
      .split_occurred = splits_in_last_insert_ > 0,
      .promoted_key = last_split_promoted_key_,
      .new_root_created = last_new_root_created_,
  };
}

auto BPlusTree::bulk_insert(std::span<const std::pair<Key, RowID>> entries) -> BulkInsertStats {
  const std::unique_lock lock{latch_};
  BulkInsertStats stats;
  for (const auto& entry : entries) {
    insert_unlocked(entry);
    ++stats.inserted;
    if (splits_in_last_insert_ > 0) {
      ++stats.split_events;
    }
  }
  stats.height = height_unlocked();
  return stats;
}

auto BPlusTree::search(Key key) const -> std::optional<RowID> {
  const std::shared_lock lock{latch_};
  SearchStats stats;
  const auto result = search_unlocked(key, stats);
  last_search_stats_ = stats;
  return result;
}

auto BPlusTree::search_with_stats(Key key) const -> SearchResult {
  const std::shared_lock lock{latch_};
  SearchStats stats;
  const auto result = search_unlocked(key, stats);
  last_search_stats_ = stats;
  return SearchResult{.row_id = result, .stats = stats};
}

auto BPlusTree::remove(Key key) -> bool {
  const std::unique_lock lock{latch_};
  return remove_unlocked(key, std::nullopt);
}

auto BPlusTree::remove(Key key, RowID row_id) -> bool {
  const std::unique_lock lock{latch_};
  return remove_unlocked(key, row_id);
}

auto BPlusTree::range_search(Key low, Key high) const -> std::vector<std::pair<Key, RowID>> {
  const std::shared_lock lock{latch_};
  std::vector<std::pair<Key, RowID>> results;
  if (entry_count_ == 0 || root_ == nullptr || low > high) {
    return results;
  }

  std::vector<PathStep> ignored_path;
  const BPlusTreeNode* leaf = find_leaf_with_path(low, ignored_path, true);
  while (leaf != nullptr) {
    const auto& keys = leaf->keys();
    const auto& row_ids = leaf->row_ids();
    std::size_t comparisons = 0;
    std::size_t idx = leaf->lower_bound_index(low, comparisons);
    for (; idx < keys.size(); ++idx) {
      if (keys.at(idx) > high) {
        return results;
      }
      results.emplace_back(keys.at(idx), row_ids.at(idx));
    }
    leaf = leaf->next();
  }
  return results;
}

auto BPlusTree::scan_all() const -> std::vector<std::pair<Key, RowID>> {
  const std::shared_lock lock{latch_};
  std::vector<std::pair<Key, RowID>> results;
  results.reserve(entry_count_);
  const BPlusTreeNode* leaf = first_leaf_;
  while (leaf != nullptr) {
    const auto& keys = leaf->keys();
    const auto& row_ids = leaf->row_ids();
    for (std::size_t idx = 0; idx < keys.size(); ++idx) {
      results.emplace_back(keys.at(idx), row_ids.at(idx));
    }
    leaf = leaf->next();
  }
  return results;
}

auto BPlusTree::create_node(bool leaf) -> BPlusTreeNode* {
  pool_.push_back(std::make_unique<BPlusTreeNode>(degree_, leaf, next_node_id_++));
  return pool_.back().get();
}

auto BPlusTree::find_leaf_with_path(Key key, std::vector<PathStep>& path,
                                    bool use_lower_bound) const -> BPlusTreeNode* {
  path.clear();
  BPlusTreeNode* current = root_;
  while (current != nullptr && !current->is_leaf()) {
    std::size_t comparisons = 0;
    const std::size_t child_index = use_lower_bound ? current->lower_bound_index(key, comparisons)
                                                    : current->upper_bound_index(key, comparisons);
    path.push_back(PathStep{.node = current, .child_index = child_index});
    current = current->children().at(child_index);
  }
  return current;
}

auto BPlusTree::search_unlocked(Key key, SearchStats& stats) const -> std::optional<RowID> {
  if (entry_count_ == 0 || root_ == nullptr) {
    return std::nullopt;
  }

  const BPlusTreeNode* current = root_;
  while (!current->is_leaf()) {
    ++stats.node_accesses;
    const std::size_t child_index = current->upper_bound_index(key, stats.key_comparisons);
    current = current->children().at(child_index);
  }

  ++stats.node_accesses;
  const std::size_t pos = current->lower_bound_index(key, stats.key_comparisons);
  if (pos < current->key_count() && current->keys().at(pos) == key) {
    return current->row_ids().at(pos);
  }

  // Handle duplicates that spanned a leaf split and were deleted from the right leaf.
  const BPlusTreeNode* prev = current->prev();
  if (prev != nullptr && !prev->is_empty() && prev->keys().back() == key) {
    ++stats.node_accesses;
    const std::size_t prev_pos = prev->lower_bound_index(key, stats.key_comparisons);
    if (prev_pos < prev->key_count() && prev->keys().at(prev_pos) == key) {
      return prev->row_ids().at(prev_pos);
    }
  }
  return std::nullopt;
}

auto BPlusTree::insert_unlocked(std::pair<Key, RowID> entry) -> void {
  const auto [key, row_id] = entry;
  splits_in_last_insert_ = 0;
  last_split_promoted_key_.reset();
  last_new_root_created_ = false;

  if (root_ == nullptr) {
    root_ = create_node(true);
    first_leaf_ = root_;
  }

  std::vector<PathStep> path;
  BPlusTreeNode* leaf = find_leaf_with_path(key, path, false);

  std::size_t comparisons = 0;
  const std::size_t insert_pos = leaf->upper_bound_index(key, comparisons);
  const auto offset = static_cast<std::ptrdiff_t>(insert_pos);
  leaf->keys().insert(leaf->keys().begin() + offset, key);
  leaf->row_ids().insert(leaf->row_ids().begin() + offset, row_id);
  ++entry_count_;

  if (leaf->key_count() <= leaf->max_keys()) {
    return;
  }

  // Split overflowing leaf (2t entries -> t left, t right) and copy up right's first key.
  BPlusTreeNode* right_leaf = create_node(true);
  const auto split_at = static_cast<std::size_t>(degree_);
  const auto split_offset = static_cast<std::ptrdiff_t>(split_at);

  right_leaf->keys().assign(leaf->keys().begin() + split_offset, leaf->keys().end());
  right_leaf->row_ids().assign(leaf->row_ids().begin() + split_offset, leaf->row_ids().end());
  leaf->keys().resize(split_at);
  leaf->row_ids().resize(split_at);

  right_leaf->set_next(leaf->next());
  right_leaf->set_prev(leaf);
  if (leaf->next() != nullptr) {
    leaf->next()->set_prev(right_leaf);
  }
  leaf->set_next(right_leaf);

  Key promoted = right_leaf->keys().front();
  BPlusTreeNode* left_child = leaf;
  BPlusTreeNode* right_child = right_leaf;
  ++splits_in_last_insert_;
  last_split_promoted_key_ = promoted;

  while (true) {
    if (path.empty()) {
      BPlusTreeNode* new_root = create_node(false);
      new_root->keys().push_back(promoted);
      new_root->children().push_back(left_child);
      new_root->children().push_back(right_child);
      root_ = new_root;
      last_new_root_created_ = true;
      return;
    }

    const PathStep parent_step = path.back();
    path.pop_back();
    BPlusTreeNode* parent = parent_step.node;
    const auto key_off = static_cast<std::ptrdiff_t>(parent_step.child_index);
    const auto child_off = static_cast<std::ptrdiff_t>(parent_step.child_index + 1);

    parent->keys().insert(parent->keys().begin() + key_off, promoted);
    parent->children().insert(parent->children().begin() + child_off, right_child);

    if (parent->key_count() <= parent->max_keys()) {
      return;
    }

    // Split overflowing internal node (2t keys -> t left, 1 pushed up, t - 1 right).
    BPlusTreeNode* right_internal = create_node(false);
    const Key push_up = parent->keys().at(split_at);
    const auto right_keys_off = static_cast<std::ptrdiff_t>(split_at + 1);
    const auto right_children_off = static_cast<std::ptrdiff_t>(split_at + 1);

    right_internal->keys().assign(parent->keys().begin() + right_keys_off, parent->keys().end());
    right_internal->children().assign(parent->children().begin() + right_children_off,
                                      parent->children().end());
    parent->keys().resize(split_at);
    parent->children().resize(split_at + 1);

    promoted = push_up;
    left_child = parent;
    right_child = right_internal;
    ++splits_in_last_insert_;
    last_split_promoted_key_ = promoted;
  }
}

auto BPlusTree::find_path_to_leaf(BPlusTreeNode* current, Key key, const BPlusTreeNode* target,
                                  std::vector<PathStep>& path) const -> bool {
  if (current == nullptr) {
    return false;
  }
  if (current->is_leaf()) {
    return current == target;
  }
  std::size_t comparisons = 0;
  const std::size_t lo = current->lower_bound_index(key, comparisons);
  const std::size_t hi = current->upper_bound_index(key, comparisons);
  for (std::size_t idx = lo; idx <= hi; ++idx) {
    path.push_back(PathStep{.node = current, .child_index = idx});
    if (find_path_to_leaf(current->children().at(idx), key, target, path)) {
      return true;
    }
    path.pop_back();
  }
  return false;
}

auto BPlusTree::remove_unlocked(Key key, std::optional<RowID> target_row_id) -> bool {
  if (entry_count_ == 0 || root_ == nullptr) {
    return false;
  }

  std::vector<PathStep> path;
  BPlusTreeNode* leaf = find_leaf_with_path(key, path, false);

  auto find_in_leaf = [&](const BPlusTreeNode* candidate) -> std::optional<std::size_t> {
    std::size_t comparisons = 0;
    std::size_t idx = candidate->lower_bound_index(key, comparisons);
    while (idx < candidate->key_count() && candidate->keys().at(idx) == key) {
      if (!target_row_id.has_value() || candidate->row_ids().at(idx) == *target_row_id) {
        return idx;
      }
      ++idx;
    }
    return std::nullopt;
  };

  auto match = find_in_leaf(leaf);
  if (!match.has_value()) {
    // Walk the duplicate key run starting from the leftmost leaf that can hold `key`.
    leaf = find_leaf_with_path(key, path, true);
    bool walked = false;
    while (leaf != nullptr) {
      match = find_in_leaf(leaf);
      if (match.has_value()) {
        break;
      }
      if (!leaf->is_empty() && leaf->keys().back() > key) {
        return false;
      }
      leaf = leaf->next();
      walked = true;
    }
    if (!match.has_value() || leaf == nullptr) {
      return false;
    }
    if (walked) {
      path.clear();
      if (!find_path_to_leaf(root_, key, leaf, path)) {
        return false;
      }
    }
  }

  const auto erase_offset = static_cast<std::ptrdiff_t>(*match);
  leaf->keys().erase(leaf->keys().begin() + erase_offset);
  leaf->row_ids().erase(leaf->row_ids().begin() + erase_offset);
  --entry_count_;

  rebalance_after_remove(leaf, path);
  return true;
}

auto BPlusTree::rebalance_after_remove(BPlusTreeNode* node, std::vector<PathStep>& path) -> void {
  while (true) {
    if (node == root_) {
      if (!root_->is_leaf() && root_->is_empty()) {
        root_ = root_->children().at(0);
      }
      return;
    }

    if (node->key_count() >= node->min_keys()) {
      return;
    }

    const PathStep parent_step = path.back();
    path.pop_back();
    BPlusTreeNode* parent = parent_step.node;
    const std::size_t child_idx = parent_step.child_index;

    // 1. Try borrowing from left sibling.
    if (child_idx > 0) {
      BPlusTreeNode* left = parent->children().at(child_idx - 1);
      if (left->key_count() > left->min_keys()) {
        if (node->is_leaf()) {
          node->keys().insert(node->keys().begin(), left->keys().back());
          node->row_ids().insert(node->row_ids().begin(), left->row_ids().back());
          left->keys().pop_back();
          left->row_ids().pop_back();
          parent->keys().at(child_idx - 1) = node->keys().front();
        } else {
          node->keys().insert(node->keys().begin(), parent->keys().at(child_idx - 1));
          node->children().insert(node->children().begin(), left->children().back());
          parent->keys().at(child_idx - 1) = left->keys().back();
          left->keys().pop_back();
          left->children().pop_back();
        }
        return;
      }
    }

    // 2. Try borrowing from right sibling.
    if (child_idx + 1 < parent->child_count()) {
      BPlusTreeNode* right = parent->children().at(child_idx + 1);
      if (right->key_count() > right->min_keys()) {
        if (node->is_leaf()) {
          node->keys().push_back(right->keys().front());
          node->row_ids().push_back(right->row_ids().front());
          right->keys().erase(right->keys().begin());
          right->row_ids().erase(right->row_ids().begin());
          parent->keys().at(child_idx) = right->keys().front();
        } else {
          node->keys().push_back(parent->keys().at(child_idx));
          node->children().push_back(right->children().front());
          parent->keys().at(child_idx) = right->keys().front();
          right->keys().erase(right->keys().begin());
          right->children().erase(right->children().begin());
        }
        return;
      }
    }

    // 3. Merge with a sibling and continue upward if parent underflows.
    std::size_t sep_idx = 0;
    BPlusTreeNode* left = nullptr;
    BPlusTreeNode* right = nullptr;
    if (child_idx > 0) {
      sep_idx = child_idx - 1;
      left = parent->children().at(child_idx - 1);
      right = node;
    } else {
      sep_idx = child_idx;
      left = node;
      right = parent->children().at(child_idx + 1);
    }

    if (left->is_leaf()) {
      left->keys().insert(left->keys().end(), right->keys().begin(), right->keys().end());
      left->row_ids().insert(left->row_ids().end(), right->row_ids().begin(),
                             right->row_ids().end());
      left->set_next(right->next());
      if (right->next() != nullptr) {
        right->next()->set_prev(left);
      }
    } else {
      left->keys().push_back(parent->keys().at(sep_idx));
      left->keys().insert(left->keys().end(), right->keys().begin(), right->keys().end());
      left->children().insert(left->children().end(), right->children().begin(),
                              right->children().end());
    }

    const auto sep_off = static_cast<std::ptrdiff_t>(sep_idx);
    const auto right_child_off = static_cast<std::ptrdiff_t>(sep_idx + 1);
    parent->keys().erase(parent->keys().begin() + sep_off);
    parent->children().erase(parent->children().begin() + right_child_off);

    node = parent;
  }
}

namespace {

constexpr std::uint32_t bplus_file_magic = 0x5844494BU;  // "KIDX"
constexpr std::uint32_t bplus_file_version = 1;
constexpr std::uint32_t bplus_fnv_offset = 0x811C9DC5U;
constexpr std::uint32_t bplus_fnv_prime = 0x01000193U;
constexpr std::uint64_t null_node_index = std::numeric_limits<std::uint64_t>::max();

template <typename T>
auto write_pod(std::vector<std::byte>& out, T value) -> void {
  const auto bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
  out.insert(out.end(), bytes.begin(), bytes.end());
}

template <typename T>
[[nodiscard]] auto read_pod(std::span<const std::byte> input, std::size_t& offset)
    -> std::optional<T> {
  if (input.size() < offset || input.size() - offset < sizeof(T)) {
    return std::nullopt;
  }
  std::array<std::byte, sizeof(T)> bytes{};
  std::ranges::copy(input.subspan(offset, sizeof(T)), bytes.begin());
  offset += sizeof(T);
  return std::bit_cast<T>(bytes);
}

[[nodiscard]] auto fnv1a_32(std::span<const std::byte> data) noexcept -> std::uint32_t {
  std::uint32_t hash = bplus_fnv_offset;
  for (const std::byte raw : data) {
    hash ^= std::to_integer<std::uint32_t>(raw);
    hash *= bplus_fnv_prime;
  }
  return hash;
}

}  // namespace

auto BPlusTree::save(const std::filesystem::path& path) const -> std::expected<void, std::string> {
  std::vector<std::byte> payload;
  {
    const std::shared_lock lock{latch_};

    // Collect only reachable nodes in BFS order so merged/unused pool nodes are compacted away.
    std::vector<const BPlusTreeNode*> live_nodes;
    std::unordered_map<const BPlusTreeNode*, std::uint64_t> node_to_idx;
    if (root_ != nullptr) {
      std::deque<const BPlusTreeNode*> queue;
      queue.push_back(root_);
      while (!queue.empty()) {
        const BPlusTreeNode* current = queue.front();
        queue.pop_front();
        const auto idx = static_cast<std::uint64_t>(live_nodes.size());
        node_to_idx.try_emplace(current, idx);
        live_nodes.push_back(current);
        if (!current->is_leaf()) {
          for (const BPlusTreeNode* child : current->children()) {
            queue.push_back(child);
          }
        }
      }
    }

    auto index_of = [&](const BPlusTreeNode* ptr) -> std::uint64_t {
      if (ptr == nullptr) {
        return null_node_index;
      }
      const auto found = node_to_idx.find(ptr);
      return found == node_to_idx.end() ? null_node_index : found->second;
    };

    write_pod(payload, static_cast<std::int32_t>(degree_));
    write_pod(payload, static_cast<std::uint64_t>(entry_count_));
    write_pod(payload, static_cast<std::uint64_t>(live_nodes.size()));
    write_pod(payload, index_of(root_));
    write_pod(payload, index_of(first_leaf_));

    for (const BPlusTreeNode* node : live_nodes) {
      write_pod(payload, static_cast<std::uint8_t>(node->is_leaf() ? 1 : 0));
      write_pod(payload, static_cast<std::uint64_t>(node->id()));
      write_pod(payload, static_cast<std::uint64_t>(node->key_count()));
      for (const Key key : node->keys()) {
        write_pod(payload, key);
      }
      if (node->is_leaf()) {
        for (const RowID row_id : node->row_ids()) {
          write_pod(payload, row_id);
        }
        write_pod(payload, index_of(node->next()));
        write_pod(payload, index_of(node->prev()));
      } else {
        write_pod(payload, static_cast<std::uint64_t>(node->child_count()));
        for (const BPlusTreeNode* child : node->children()) {
          write_pod(payload, index_of(child));
        }
      }
    }
  }

  std::vector<std::byte> file_bytes;
  file_bytes.reserve((4 * sizeof(std::uint32_t)) + payload.size());
  write_pod(file_bytes, bplus_file_magic);
  write_pod(file_bytes, bplus_file_version);
  write_pod(file_bytes, static_cast<std::uint32_t>(payload.size()));
  write_pod(file_bytes, fnv1a_32(payload));
  file_bytes.insert(file_bytes.end(), payload.begin(), payload.end());

  if (path.has_parent_path()) {
    std::error_code mkdir_ec;
    std::filesystem::create_directories(path.parent_path(), mkdir_ec);
  }
  auto temp = path;
  temp += ".tmp";
  {
    std::ofstream output{temp, std::ios::binary | std::ios::trunc};
    if (!output) {
      return std::unexpected{"cannot open index temp file '" + temp.string() + "'"};
    }
    output.write(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        reinterpret_cast<const char*>(file_bytes.data()),
        static_cast<std::streamsize>(file_bytes.size()));
    output.flush();
    if (!output) {
      return std::unexpected{"failed writing index file '" + temp.string() + "'"};
    }
  }
  std::error_code rename_ec;
  std::filesystem::rename(temp, path, rename_ec);
  if (rename_ec) {
    return std::unexpected{"cannot commit index file '" + path.string() +
                           "': " + rename_ec.message()};
  }
  return {};
}

auto BPlusTree::load(const std::filesystem::path& path) -> std::expected<BPlusTree, std::string> {
  std::ifstream input{path, std::ios::binary};
  if (!input) {
    return std::unexpected{"cannot open index file '" + path.string() + "'"};
  }
  std::vector<char> raw_chars{std::istreambuf_iterator<char>{input},
                              std::istreambuf_iterator<char>{}};
  const auto bytes = std::as_bytes(std::span<const char>{raw_chars});

  std::size_t offset = 0;
  const auto magic = read_pod<std::uint32_t>(bytes, offset);
  const auto version = read_pod<std::uint32_t>(bytes, offset);
  const auto payload_len = read_pod<std::uint32_t>(bytes, offset);
  const auto expected_crc = read_pod<std::uint32_t>(bytes, offset);
  if (!magic || !version || !payload_len || !expected_crc) {
    return std::unexpected{"truncated index header"};
  }
  if (*magic != bplus_file_magic || *version != bplus_file_version) {
    return std::unexpected{"unsupported index file magic or version"};
  }
  if (bytes.size() - offset != *payload_len) {
    return std::unexpected{"index payload size mismatch"};
  }

  const auto payload = bytes.subspan(offset, *payload_len);
  if (fnv1a_32(payload) != *expected_crc) {
    return std::unexpected{"index file checksum mismatch"};
  }

  std::size_t pos = 0;
  const auto degree = read_pod<std::int32_t>(payload, pos);
  const auto entry_count = read_pod<std::uint64_t>(payload, pos);
  const auto node_count = read_pod<std::uint64_t>(payload, pos);
  const auto root_idx = read_pod<std::uint64_t>(payload, pos);
  const auto first_leaf_idx = read_pod<std::uint64_t>(payload, pos);
  if (!degree || *degree < 2 || !entry_count || !node_count || !root_idx || !first_leaf_idx) {
    return std::unexpected{"corrupted index metadata"};
  }

  struct RawNode {
    bool is_leaf{false};
    std::uint64_t node_id{0};
    std::vector<Key> keys;
    std::vector<RowID> row_ids;
    std::vector<std::uint64_t> child_indices;
    std::uint64_t next_idx{null_node_index};
    std::uint64_t prev_idx{null_node_index};
  };

  std::vector<RawNode> raw_nodes;
  raw_nodes.reserve(static_cast<std::size_t>(*node_count));
  std::uint64_t max_id = 0;

  for (std::uint64_t idx = 0; idx < *node_count; ++idx) {
    const auto leaf_flag = read_pod<std::uint8_t>(payload, pos);
    const auto node_id = read_pod<std::uint64_t>(payload, pos);
    const auto key_count = read_pod<std::uint64_t>(payload, pos);
    if (!leaf_flag || !node_id || !key_count) {
      return std::unexpected{"truncated index node"};
    }
    max_id = std::max(max_id, *node_id);

    RawNode raw;
    raw.is_leaf = (*leaf_flag != 0);
    raw.node_id = *node_id;
    raw.keys.reserve(static_cast<std::size_t>(*key_count));
    for (std::uint64_t k_idx = 0; k_idx < *key_count; ++k_idx) {
      const auto key = read_pod<Key>(payload, pos);
      if (!key) {
        return std::unexpected{"truncated index keys"};
      }
      raw.keys.push_back(*key);
    }

    if (raw.is_leaf) {
      raw.row_ids.reserve(static_cast<std::size_t>(*key_count));
      for (std::uint64_t r_idx = 0; r_idx < *key_count; ++r_idx) {
        const auto row_id = read_pod<RowID>(payload, pos);
        if (!row_id) {
          return std::unexpected{"truncated index row_ids"};
        }
        raw.row_ids.push_back(*row_id);
      }
      const auto next_idx = read_pod<std::uint64_t>(payload, pos);
      const auto prev_idx = read_pod<std::uint64_t>(payload, pos);
      if (!next_idx || !prev_idx) {
        return std::unexpected{"truncated leaf links"};
      }
      raw.next_idx = *next_idx;
      raw.prev_idx = *prev_idx;
    } else {
      const auto child_count = read_pod<std::uint64_t>(payload, pos);
      if (!child_count) {
        return std::unexpected{"truncated child count"};
      }
      raw.child_indices.reserve(static_cast<std::size_t>(*child_count));
      for (std::uint64_t c_idx = 0; c_idx < *child_count; ++c_idx) {
        const auto child_idx = read_pod<std::uint64_t>(payload, pos);
        if (!child_idx || *child_idx >= *node_count) {
          return std::unexpected{"invalid child index in index file"};
        }
        raw.child_indices.push_back(*child_idx);
      }
    }
    raw_nodes.push_back(std::move(raw));
  }

  BPlusTree tree{*degree};
  tree.pool_.clear();
  tree.pool_.reserve(raw_nodes.size());
  for (const auto& raw : raw_nodes) {
    tree.pool_.push_back(std::make_unique<BPlusTreeNode>(*degree, raw.is_leaf,
                                                         static_cast<std::size_t>(raw.node_id)));
  }

  for (std::size_t idx = 0; idx < raw_nodes.size(); ++idx) {
    auto* node = tree.pool_.at(idx).get();
    const auto& raw = raw_nodes.at(idx);
    node->keys() = raw.keys;
    if (raw.is_leaf) {
      node->row_ids() = raw.row_ids;
      if (raw.next_idx != null_node_index) {
        if (raw.next_idx >= tree.pool_.size()) {
          return std::unexpected{"invalid next leaf index"};
        }
        node->set_next(tree.pool_.at(static_cast<std::size_t>(raw.next_idx)).get());
      }
      if (raw.prev_idx != null_node_index) {
        if (raw.prev_idx >= tree.pool_.size()) {
          return std::unexpected{"invalid prev leaf index"};
        }
        node->set_prev(tree.pool_.at(static_cast<std::size_t>(raw.prev_idx)).get());
      }
    } else {
      node->children().reserve(raw.child_indices.size());
      for (const std::uint64_t child_idx : raw.child_indices) {
        node->children().push_back(tree.pool_.at(static_cast<std::size_t>(child_idx)).get());
      }
    }
    if (!node->has_valid_shape()) {
      return std::unexpected{"loaded index node violates B+tree invariants"};
    }
  }

  if (*root_idx >= tree.pool_.size() || *first_leaf_idx >= tree.pool_.size()) {
    return std::unexpected{"invalid root or first_leaf index"};
  }
  tree.root_ = tree.pool_.at(static_cast<std::size_t>(*root_idx)).get();
  tree.first_leaf_ = tree.pool_.at(static_cast<std::size_t>(*first_leaf_idx)).get();
  tree.entry_count_ = static_cast<std::size_t>(*entry_count);
  tree.next_node_id_ = static_cast<std::size_t>(max_id + 1U);
  return tree;
}

}  // namespace kravidb::index
