/// \file
/// \brief Durable disk-backed WAL (`FileWal`) and crash recovery.

export module storage.file_wal;

import std;
export import storage.buffer_pool;
export import storage.page_source;
export import storage.row_id;
export import storage.transaction;
export import storage.tuple;
export import storage.wal;

export namespace kravidb::storage {

/// \brief Resource manager identifiers for WAL records.
inline constexpr std::uint8_t wal_rmid_tx = 1;
inline constexpr std::uint8_t wal_rmid_heap = 2;

/// \brief Record subtypes for `wal_rmid_tx`.
inline constexpr std::uint8_t wal_info_tx_commit = 1;
inline constexpr std::uint8_t wal_info_tx_abort = 2;

/// \brief Record subtypes for `wal_rmid_heap`.
inline constexpr std::uint8_t wal_info_heap_insert = 1;
inline constexpr std::uint8_t wal_info_heap_delete = 2;

/// \brief Summary produced by WAL crash recovery.
struct RecoveryStats {
  std::size_t records_scanned{0};
  std::size_t committed_txs{0};
  std::size_t aborted_txs{0};
  std::size_t redone_inserts{0};
  std::size_t redone_deletes{0};
};

/// \brief Builds a `TX_COMMIT` WAL record.
[[nodiscard]] auto make_tx_commit_record(TxID xid) -> WalRecord;

/// \brief Builds a `TX_ABORT` WAL record.
[[nodiscard]] auto make_tx_abort_record(TxID xid) -> WalRecord;

/// \brief Builds a `HEAP_INSERT` WAL record carrying the serialized MVCC tuple.
[[nodiscard]] auto make_heap_insert_record(TxID xid, std::uint32_t relation, RowID row_id,
                                           const Tuple& tuple) -> WalRecord;

/// \brief Builds a `HEAP_DELETE` WAL record carrying the deleted `(relation, row_id)`.
[[nodiscard]] auto make_heap_delete_record(TxID xid, std::uint32_t relation, RowID row_id)
    -> WalRecord;

/// \brief Append-only, checksummed, fsync-backed implementation of `Wal`.
class FileWal final : public Wal {
  public:
  /// \brief Opens or creates the WAL file at `path`.
  explicit FileWal(std::filesystem::path path);

  FileWal(const FileWal&) = delete;
  auto operator=(const FileWal&) -> FileWal& = delete;
  FileWal(FileWal&&) = delete;
  auto operator=(FileWal&&) -> FileWal& = delete;
  ~FileWal() override;

  auto insert(const WalRecord& record) -> LSN override;
  auto flush(LSN upto) -> void override;
  [[nodiscard]] auto needs_flush(LSN upto) const -> bool override;
  [[nodiscard]] auto read(LSN from) -> WalReadResult override;
  auto switch_segment() -> void override {}
  auto recycle(LSN before) -> void override;
  auto close() -> void override;

  /// \brief Scans all valid, checksum-verified records from the start of the WAL.
  ///
  /// Stops cleanly at EOF or at a torn/corrupted tail record caused by a crash.
  [[nodiscard]] auto scan_all() -> std::vector<std::pair<LSN, WalRecord>>;

  /// \brief Path to the backing WAL file.
  [[nodiscard]] auto path() const noexcept -> const std::filesystem::path& { return path_; }

  private:
  auto flush_locked() -> void;

  std::filesystem::path path_;
  mutable std::mutex mutex_;
  int fd_{-1};
  LSN flushed_lsn_{invalid_lsn};
  LSN inserted_lsn_{invalid_lsn};
  std::vector<std::byte> pending_;
};

/// \brief Replays `wal` to restore committed transactions and redo missing heap writes.
///
/// Transactions without a `TX_COMMIT` record are left aborted, so any uncommitted
/// tuples already flushed to heap pages remain invisible under MVCC.
[[nodiscard]] auto recover_from_wal(FileWal& wal, TransactionManager& tx_manager, BufferPool& pool,
                                    PageSource& source) -> RecoveryStats;

}  // namespace kravidb::storage
