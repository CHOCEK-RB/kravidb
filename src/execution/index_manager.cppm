/// \file
/// \brief Per-table B+tree index registry with disk persistence (`.idx`) and recovery rebuild.

export module execution.index_manager;

import std;
export import index.bplus_tree;
export import storage.buffer_pool;
export import storage.heap_file;
export import storage.page_source;
export import storage.table_catalog;
export import storage.transaction;

export namespace kravidb::execution {

/// \brief Summary of startup index loading vs. heap rebuild.
struct IndexBootstrapStats {
  std::size_t loaded_from_disk{0};
  std::size_t rebuilt_from_heap{0};
};

/// \brief Finds the column ordinal of an `INT PRIMARY KEY`, if the table has one.
[[nodiscard]] inline auto int_primary_key_ordinal(const storage::TableMeta& table) noexcept
    -> std::optional<std::uint16_t> {
  for (const auto& col : table.columns) {
    if (col.primary_key && col.type == storage::ColumnType::Int) {
      return col.ordinal;
    }
  }
  return std::nullopt;
}

/// \brief Thread-safe registry mapping relation IDs to their primary-key B+trees.
///
/// When bound to a data directory via `bind_directory`, each relation's B+tree is
/// persisted to `<dir>/<relation>.idx` and reloaded directly on clean restarts.
class IndexManager {
  public:
  IndexManager() = default;
  IndexManager(const IndexManager&) = delete;
  auto operator=(const IndexManager&) -> IndexManager& = delete;
  IndexManager(IndexManager&&) = delete;
  auto operator=(IndexManager&&) -> IndexManager& = delete;
  ~IndexManager() = default;

  /// \brief Binds a directory where `<relation>.idx` files are saved and loaded.
  auto bind_directory(std::filesystem::path directory) -> void {
    const std::unique_lock lock{mutex_};
    directory_ = std::move(directory);
  }

  /// \brief Path of the on-disk `.idx` file for `relation`, if a directory is bound.
  [[nodiscard]] auto index_path(std::uint32_t relation) const
      -> std::optional<std::filesystem::path> {
    const std::shared_lock lock{mutex_};
    if (!directory_.has_value()) {
      return std::nullopt;
    }
    return *directory_ / (std::to_string(relation) + ".idx");
  }

  /// \brief Persists the B+tree for `relation` to disk if a directory is bound.
  auto persist(std::uint32_t relation) const -> void {
    const std::shared_lock lock{mutex_};
    if (!directory_.has_value()) {
      return;
    }
    const auto found = indexes_.find(relation);
    if (found == indexes_.end() || found->second == nullptr) {
      return;
    }
    const auto file = *directory_ / (std::to_string(relation) + ".idx");
    if (const auto saved = found->second->save(file); !saved) {
      std::cerr << "index save warning: " << saved.error() << '\n';
    }
  }

  /// \brief Persists every loaded B+tree to disk if a directory is bound.
  auto persist_all() const -> void {
    const std::shared_lock lock{mutex_};
    if (!directory_.has_value()) {
      return;
    }
    for (const auto& [relation, tree] : indexes_) {
      if (tree != nullptr) {
        const auto file = *directory_ / (std::to_string(relation) + ".idx");
        if (const auto saved = tree->save(file); !saved) {
          std::cerr << "index save warning: " << saved.error() << '\n';
        }
      }
    }
  }

  /// \brief Returns the B+tree for `table`, loading `.idx` from disk or building from heap.
  ///
  /// Returns `nullptr` if `table` has no `INT PRIMARY KEY`.
  [[nodiscard]] auto ensure_index(const storage::TableMeta& table, storage::BufferPool& pool,
                                  storage::PageSource& source,
                                  const storage::TransactionManager* tx_manager = nullptr)
      -> index::BPlusTree* {
    const auto pk_ordinal = int_primary_key_ordinal(table);
    if (!pk_ordinal.has_value()) {
      return nullptr;
    }

    {
      const std::shared_lock lock{mutex_};
      const auto found = indexes_.find(table.relation);
      if (found != indexes_.end()) {
        return found->second.get();
      }
    }

    const std::unique_lock lock{mutex_};
    const auto [entry, inserted] =
        indexes_.try_emplace(table.relation, std::unique_ptr<index::BPlusTree>{});
    if (!inserted && entry->second != nullptr) {
      return entry->second.get();
    }

    if (directory_.has_value()) {
      const auto file = *directory_ / (std::to_string(table.relation) + ".idx");
      if (auto loaded = index::BPlusTree::load(file); loaded.has_value()) {
        entry->second = std::make_unique<index::BPlusTree>(std::move(*loaded));
        return entry->second.get();
      }
    }

    auto tree = std::make_unique<index::BPlusTree>();
    populate_tree(*tree, table, *pk_ordinal, pool, source, tx_manager);
    if (directory_.has_value()) {
      const auto file = *directory_ / (std::to_string(table.relation) + ".idx");
      if (const auto saved = tree->save(file); !saved) {
        std::cerr << "index save warning: " << saved.error() << '\n';
      }
    }
    entry->second = std::move(tree);
    return entry->second.get();
  }

  /// \brief Loads `.idx` files from disk on clean boot, or rebuilds from heap if `force_rebuild`.
  [[nodiscard]] auto load_or_rebuild_all(const storage::TableCatalog& catalog,
                                         storage::BufferPool& pool, storage::PageSource& source,
                                         const storage::TransactionManager& tx_manager,
                                         bool force_rebuild = false) -> IndexBootstrapStats {
    const std::unique_lock lock{mutex_};
    indexes_.clear();
    IndexBootstrapStats stats;
    for (const auto& table : catalog.tables()) {
      const auto pk_ordinal = int_primary_key_ordinal(table);
      if (!pk_ordinal.has_value()) {
        continue;
      }

      if (!force_rebuild && directory_.has_value()) {
        const auto file = *directory_ / (std::to_string(table.relation) + ".idx");
        if (auto loaded = index::BPlusTree::load(file); loaded.has_value()) {
          indexes_.insert_or_assign(table.relation,
                                    std::make_unique<index::BPlusTree>(std::move(*loaded)));
          ++stats.loaded_from_disk;
          continue;
        }
      }

      auto tree = std::make_unique<index::BPlusTree>();
      populate_tree(*tree, table, *pk_ordinal, pool, source, &tx_manager);
      if (directory_.has_value()) {
        const auto file = *directory_ / (std::to_string(table.relation) + ".idx");
        if (const auto saved = tree->save(file); !saved) {
          std::cerr << "index save warning: " << saved.error() << '\n';
        }
      }
      indexes_.insert_or_assign(table.relation, std::move(tree));
      ++stats.rebuilt_from_heap;
    }
    return stats;
  }

  /// \brief Forces a full rebuild of every primary-key B+tree from committed heap tuples.
  auto rebuild_all(const storage::TableCatalog& catalog, storage::BufferPool& pool,
                   storage::PageSource& source, const storage::TransactionManager& tx_manager)
      -> void {
    static_cast<void>(load_or_rebuild_all(catalog, pool, source, tx_manager, true));
  }

  private:
  static auto populate_tree(index::BPlusTree& tree, const storage::TableMeta& table,
                            std::uint16_t pk_ordinal, storage::BufferPool& pool,
                            storage::PageSource& source,
                            const storage::TransactionManager* tx_manager) -> void {
    storage::HeapFile heap{pool, source, storage::TableCatalog::rel_file_node(table)};
    const auto snapshot =
        tx_manager != nullptr ? std::optional{tx_manager->take_snapshot()} : std::nullopt;
    heap.scan([&](storage::RowID row_id, const storage::Tuple& tuple) -> bool {
      if (tx_manager != nullptr && snapshot.has_value() &&
          !tx_manager->is_visible(tuple.xmin(), tuple.xmax(), *snapshot)) {
        return true;
      }
      if (pk_ordinal < tuple.fields().size()) {
        if (const auto* key = std::get_if<std::int64_t>(&tuple.fields().at(pk_ordinal))) {
          tree.insert(*key, row_id);
        }
      }
      return true;
    });
  }

  mutable std::shared_mutex mutex_;
  std::optional<std::filesystem::path> directory_;
  std::unordered_map<std::uint32_t, std::unique_ptr<index::BPlusTree>> indexes_;
};

}  // namespace kravidb::execution
