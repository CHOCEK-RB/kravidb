/// \file
/// \brief Volcano pull-based iterator operators (`open` / `next` / `close`).

export module execution.volcano;

import std;
export import index.bplus_tree;
export import sql.select_query;
export import storage.buffer_pool;
export import storage.heap_file;
export import storage.page_source;
export import storage.relation_file;
export import storage.row_id;
export import storage.tuple;

export namespace kravidb::execution {

/// \brief One tuple flowing through a Volcano operator pipeline, paired with its `RowID`.
struct RowWithId {
  storage::RowID row_id{0};
  storage::Tuple tuple;
};

/// \brief Visibility callback used by scan operators to enforce MVCC snapshots.
using VisibilityPredicate = std::function<bool(const storage::Tuple&)>;

/// \brief Base contract of a pull-based Volcano iterator operator.
class Operator {
  public:
  Operator() = default;
  Operator(const Operator&) = delete;
  auto operator=(const Operator&) -> Operator& = delete;
  Operator(Operator&&) = delete;
  auto operator=(Operator&&) -> Operator& = delete;
  virtual ~Operator() = default;

  /// \brief Initializes operator state and opens any child operators.
  virtual auto open() -> void = 0;

  /// \brief Pulls the next row, or `std::nullopt` when exhausted.
  [[nodiscard]] virtual auto next() -> std::optional<RowWithId> = 0;

  /// \brief Releases operator resources and closes any child operators.
  virtual auto close() -> void = 0;

  /// \brief Number of raw heap rows examined by the leaf scan operator.
  [[nodiscard]] virtual auto scanned_count() const noexcept -> std::size_t { return 0; }
};

/// \brief Sequential heap scan operator that pulls one page at a time.
class SeqScanOperator final : public Operator {
  public:
  SeqScanOperator(storage::BufferPool& pool, storage::PageSource& source, storage::RelFileNode rel,
                  VisibilityPredicate is_visible = {})
      : heap_{pool, source, rel}, is_visible_{std::move(is_visible)} {}

  auto open() -> void override {
    total_pages_ = heap_.page_count();
    next_block_ = 0;
    page_rows_.clear();
    row_cursor_ = 0;
    scanned_ = 0;
  }

  [[nodiscard]] auto next() -> std::optional<RowWithId> override {
    while (true) {
      while (row_cursor_ < page_rows_.size()) {
        auto [row_id, tuple] = std::move(page_rows_.at(row_cursor_++));
        ++scanned_;
        if (!is_visible_ || is_visible_(tuple)) {
          return RowWithId{.row_id = row_id, .tuple = std::move(tuple)};
        }
      }
      if (next_block_ >= total_pages_) {
        return std::nullopt;
      }
      page_rows_ = heap_.read_page_rows(next_block_++);
      row_cursor_ = 0;
    }
  }

  auto close() -> void override {
    page_rows_.clear();
    row_cursor_ = 0;
  }

  [[nodiscard]] auto scanned_count() const noexcept -> std::size_t override { return scanned_; }

  private:
  storage::HeapFile heap_;
  VisibilityPredicate is_visible_;
  storage::BlockNumber total_pages_{0};
  storage::BlockNumber next_block_{0};
  std::vector<std::pair<storage::RowID, storage::Tuple>> page_rows_;
  std::size_t row_cursor_{0};
  std::size_t scanned_{0};
};

/// \brief Inclusive key range `[low, high]` for a B+tree index scan.
struct IndexBounds {
  index::Key low{0};
  index::Key high{0};
};

/// \brief B+tree index scan operator supporting equality and inclusive range lookups.
class IndexScanOperator final : public Operator {
  public:
  IndexScanOperator(const index::BPlusTree& tree, storage::BufferPool& pool,
                    storage::PageSource& source, storage::RelFileNode rel, IndexBounds bounds,
                    VisibilityPredicate is_visible = {})
      : tree_{tree},
        heap_{pool, source, rel},
        bounds_{bounds},
        is_visible_{std::move(is_visible)} {}

  auto open() -> void override {
    matches_ = tree_.range_search(bounds_.low, bounds_.high);
    cursor_ = 0;
    scanned_ = 0;
  }

  [[nodiscard]] auto next() -> std::optional<RowWithId> override {
    while (cursor_ < matches_.size()) {
      const auto row_id = matches_.at(cursor_++).second;
      auto tuple = heap_.read(row_id);
      if (!tuple.has_value()) {
        continue;
      }
      ++scanned_;
      if (!is_visible_ || is_visible_(*tuple)) {
        return RowWithId{.row_id = row_id, .tuple = std::move(*tuple)};
      }
    }
    return std::nullopt;
  }

  auto close() -> void override {
    matches_.clear();
    cursor_ = 0;
  }

  [[nodiscard]] auto scanned_count() const noexcept -> std::size_t override { return scanned_; }

  private:
  // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members)
  const index::BPlusTree& tree_;
  storage::HeapFile heap_;
  IndexBounds bounds_{};
  VisibilityPredicate is_visible_;
  std::vector<std::pair<index::Key, index::RowID>> matches_;
  std::size_t cursor_{0};
  std::size_t scanned_{0};
};

/// \brief Predicate filter operator that pulls rows from its child.
class FilterOperator final : public Operator {
  public:
  FilterOperator(std::unique_ptr<Operator> child, std::function<bool(const storage::Tuple&)> pred)
      : child_{std::move(child)}, predicate_{std::move(pred)} {}

  auto open() -> void override { child_->open(); }

  [[nodiscard]] auto next() -> std::optional<RowWithId> override {
    while (auto row = child_->next()) {
      if (predicate_(row->tuple)) {
        return row;
      }
    }
    return std::nullopt;
  }

  auto close() -> void override { child_->close(); }

  [[nodiscard]] auto scanned_count() const noexcept -> std::size_t override {
    return child_->scanned_count();
  }

  private:
  std::unique_ptr<Operator> child_;
  std::function<bool(const storage::Tuple&)> predicate_;
};

/// \brief Projection operator that extracts target column ordinals from child rows.
class ProjectOperator final : public Operator {
  public:
  ProjectOperator(std::unique_ptr<Operator> child, std::vector<sql::SelectProjection> targets)
      : child_{std::move(child)}, targets_{std::move(targets)} {}

  auto open() -> void override { child_->open(); }

  [[nodiscard]] auto next() -> std::optional<RowWithId> override {
    auto row = child_->next();
    if (!row.has_value()) {
      return std::nullopt;
    }
    std::vector<storage::Field> projected;
    projected.reserve(targets_.size());
    for (const auto& target : targets_) {
      if (target.ordinal >= row->tuple.fields().size()) {
        throw std::runtime_error{"projected column is outside the tuple"};
      }
      projected.push_back(row->tuple.fields().at(target.ordinal));
    }
    return RowWithId{
        .row_id = row->row_id,
        .tuple = storage::Tuple{std::move(projected), row->tuple.xmin(), row->tuple.xmax()},
    };
  }

  auto close() -> void override { child_->close(); }

  [[nodiscard]] auto scanned_count() const noexcept -> std::size_t override {
    return child_->scanned_count();
  }

  private:
  std::unique_ptr<Operator> child_;
  std::vector<sql::SelectProjection> targets_;
};

}  // namespace kravidb::execution
