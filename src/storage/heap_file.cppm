/// \file
/// \brief Append-only heap of serialized tuples over a buffer pool.

export module storage.heap_file;

import std;
export import storage.buffer_pool;
export import storage.page;
export import storage.page_source;
export import storage.relation_file;
export import storage.row_id;
export import storage.tuple;

export namespace kravidb::storage {

/// \brief Heap file that stores tuples in slotted pages.
///
/// Pages are addressed by block number; a `RowID` packs the page and the slot.
/// The heap never exposes an `INSERT` statement: callers append tuples through
/// this class, and the server only scans or reads them.
class HeapFile {
  public:
  HeapFile(BufferPool& pool, PageSource& source, RelFileNode rel)
      : pool_{pool}, source_{source}, rel_{rel} {}

  /// \brief Appends a tuple, extending the relation when the last page is full.
  /// \return Locator of the new tuple.
  auto append(const Tuple& tuple) -> RowID;

  /// \brief Appends an MVCC tuple and stamps `pd_lsn` when `lsn != invalid_lsn`.
  auto append_mvcc(const Tuple& tuple, LSN lsn = invalid_lsn) -> RowID;

  /// \brief Marks the tuple at `row_id` deleted by `xmax` (MVCC in-place patch or dead flag).
  auto set_xmax(RowID row_id, std::uint32_t xmax, LSN lsn = invalid_lsn) -> bool;

  /// \brief Reads every normal tuple from one page (used by the Volcano `SeqScanOperator`).
  [[nodiscard]] auto read_page_rows(BlockNumber block) -> std::vector<std::pair<RowID, Tuple>>;

  /// \brief Reads the tuple at `row_id`.
  /// \return The tuple, or `std::nullopt` for an invalid or empty slot.
  [[nodiscard]] auto read(RowID row_id) -> std::optional<Tuple>;

  /// \brief Visits every tuple in page order.
  /// \return `false` from `visit` to stop the scan early.
  auto scan(const std::function<bool(RowID, const Tuple&)>& visit) -> void;

  /// \brief Number of pages currently allocated.
  [[nodiscard]] auto page_count() const -> BlockNumber;

  /// \brief Flushes every dirty page and fsyncs the relation source.
  auto flush() -> void;

  private:
  [[nodiscard]] auto tag_for(BlockNumber block) const -> BufferTag;
  [[nodiscard]] auto append_bytes(std::span<const std::byte> bytes, LSN lsn) -> RowID;
  [[nodiscard]] auto append_at(BlockNumber block, std::span<const std::byte> bytes, LSN lsn)
      -> std::optional<SlotID>;

  // NOLINTBEGIN(cppcoreguidelines-avoid-const-or-ref-data-members)
  BufferPool& pool_;
  PageSource& source_;
  // NOLINTEND(cppcoreguidelines-avoid-const-or-ref-data-members)
  RelFileNode rel_;
};

}  // namespace kravidb::storage
