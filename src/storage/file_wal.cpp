/// \file
/// \brief Implementation of `FileWal` and WAL crash recovery.

module;

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>

module storage.file_wal;

import std;
import storage.heap_file;

namespace kravidb::storage {
namespace {

constexpr std::uint32_t wal_record_magic = 0x4B57414CU;  // "KWAL"
constexpr std::uint32_t fnv_offset_basis = 0x811C9DC5U;
constexpr std::uint32_t fnv_prime = 0x01000193U;
constexpr std::size_t wal_frame_header_size = 24;

struct WalFrameHeader {
  std::uint32_t magic{wal_record_magic};
  std::uint8_t rmid{0};
  std::uint8_t info{0};
  std::uint16_t reserved{0};
  std::uint32_t xid{0};
  std::uint32_t payload_len{0};
  std::uint32_t checksum{0};
  std::uint32_t padding{0};
};

static_assert(sizeof(WalFrameHeader) == wal_frame_header_size);

[[nodiscard]] auto compute_checksum(const WalFrameHeader& hdr, std::span<const std::byte> payload)
    -> std::uint32_t {
  WalFrameHeader zeroed = hdr;
  zeroed.checksum = 0;
  std::array<std::byte, sizeof(WalFrameHeader)> header_bytes{};
  std::memcpy(header_bytes.data(), &zeroed, sizeof(WalFrameHeader));

  std::uint32_t hash = fnv_offset_basis;
  for (const std::byte raw : header_bytes) {
    hash ^= std::to_integer<std::uint32_t>(raw);
    hash *= fnv_prime;
  }
  for (const std::byte raw : payload) {
    hash ^= std::to_integer<std::uint32_t>(raw);
    hash *= fnv_prime;
  }
  return hash;
}

template <typename T>
auto append_scalar(std::vector<std::byte>& out, T value) -> void {
  const auto bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
  out.insert(out.end(), bytes.begin(), bytes.end());
}

template <typename T>
[[nodiscard]] auto read_scalar(std::span<const std::byte> input, std::size_t& offset)
    -> std::optional<T> {
  if (input.size() < offset || input.size() - offset < sizeof(T)) {
    return std::nullopt;
  }
  std::array<std::byte, sizeof(T)> bytes{};
  std::ranges::copy(input.subspan(offset, sizeof(T)), bytes.begin());
  offset += sizeof(T);
  return std::bit_cast<T>(bytes);
}

auto write_all(int fd, std::span<const std::byte> data) -> void {
  std::size_t written = 0;
  while (written < data.size()) {
    const auto slice = data.subspan(written);
    const auto res = ::write(fd, slice.data(), slice.size());
    if (res < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw std::runtime_error{"FileWal: write failed"};
    }
    written += static_cast<std::size_t>(res);
  }
}

[[nodiscard]] auto pread_exact(int fd, std::span<std::byte> out, std::uint64_t offset) -> bool {
  std::size_t done = 0;
  while (done < out.size()) {
    const auto slice = out.subspan(done);
    const auto res = ::pread(fd, slice.data(), slice.size(), static_cast<off_t>(offset + done));
    if (res < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (res == 0) {
      return false;
    }
    done += static_cast<std::size_t>(res);
  }
  return true;
}

}  // namespace

auto make_tx_commit_record(TxID xid) -> WalRecord {
  return WalRecord{
      .rmid = wal_rmid_tx,
      .info = wal_info_tx_commit,
      .xid = xid,
      .blocks = {},
      .main_data = {},
  };
}

auto make_tx_abort_record(TxID xid) -> WalRecord {
  return WalRecord{
      .rmid = wal_rmid_tx,
      .info = wal_info_tx_abort,
      .xid = xid,
      .blocks = {},
      .main_data = {},
  };
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto make_heap_insert_record(TxID xid, std::uint32_t relation, RowID row_id, const Tuple& tuple)
    -> WalRecord {
  const auto encoded = tuple.serialize_with_mvcc();
  std::vector<std::byte> data;
  data.reserve(sizeof(relation) + sizeof(row_id) + encoded.size());
  append_scalar(data, relation);
  append_scalar(data, row_id);
  data.insert(data.end(), encoded.begin(), encoded.end());
  return WalRecord{
      .rmid = wal_rmid_heap,
      .info = wal_info_heap_insert,
      .xid = xid,
      .blocks = {},
      .main_data = std::move(data),
  };
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto make_heap_delete_record(TxID xid, std::uint32_t relation, RowID row_id) -> WalRecord {
  std::vector<std::byte> data;
  data.reserve(sizeof(relation) + sizeof(row_id));
  append_scalar(data, relation);
  append_scalar(data, row_id);
  return WalRecord{
      .rmid = wal_rmid_heap,
      .info = wal_info_heap_delete,
      .xid = xid,
      .blocks = {},
      .main_data = std::move(data),
  };
}

FileWal::FileWal(std::filesystem::path path) : path_{std::move(path)} {
  constexpr mode_t wal_file_mode = 0644;
  if (path_.has_parent_path()) {
    std::filesystem::create_directories(path_.parent_path());
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
  fd_ = ::open(path_.c_str(), O_CREAT | O_RDWR, wal_file_mode);
  if (fd_ < 0) {
    throw std::runtime_error{"FileWal: cannot open '" + path_.string() + "'"};
  }
  struct stat st{};
  if (::fstat(fd_, &st) != 0) {
    ::close(fd_);
    fd_ = -1;
    throw std::runtime_error{"FileWal: cannot stat '" + path_.string() + "'"};
  }
  const auto file_bytes = static_cast<std::uint64_t>(st.st_size);
  flushed_lsn_ = file_bytes;
  inserted_lsn_ = file_bytes;
  if (::lseek(fd_, 0, SEEK_END) < 0) {
    ::close(fd_);
    fd_ = -1;
    throw std::runtime_error{"FileWal: cannot seek to end"};
  }
}

FileWal::~FileWal() {
  try {
    close();
  } catch (const std::exception&) {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }
}

auto FileWal::insert(const WalRecord& record) -> LSN {
  const std::scoped_lock lock{mutex_};
  if (fd_ < 0) {
    throw std::logic_error{"FileWal: closed"};
  }

  WalFrameHeader hdr{};
  hdr.rmid = record.rmid;
  hdr.info = record.info;
  hdr.xid = record.xid;
  hdr.payload_len = static_cast<std::uint32_t>(record.main_data.size());
  hdr.checksum = compute_checksum(hdr, record.main_data);

  const LSN record_lsn = inserted_lsn_ + 1U;
  std::array<std::byte, sizeof(WalFrameHeader)> header_bytes{};
  std::memcpy(header_bytes.data(), &hdr, sizeof(WalFrameHeader));

  pending_.insert(pending_.end(), header_bytes.begin(), header_bytes.end());
  pending_.insert(pending_.end(), record.main_data.begin(), record.main_data.end());
  inserted_lsn_ += sizeof(WalFrameHeader) + record.main_data.size();
  return record_lsn;
}

auto FileWal::flush_locked() -> void {
  if (pending_.empty() || fd_ < 0) {
    return;
  }
  write_all(fd_, pending_);
  if (::fsync(fd_) != 0) {
    throw std::runtime_error{"FileWal: fsync failed"};
  }
  pending_.clear();
  flushed_lsn_ = inserted_lsn_;
}

auto FileWal::flush(LSN upto) -> void {
  const std::scoped_lock lock{mutex_};
  if (upto <= flushed_lsn_) {
    return;
  }
  flush_locked();
}

auto FileWal::needs_flush(LSN upto) const -> bool {
  const std::scoped_lock lock{mutex_};
  return upto > flushed_lsn_;
}

auto FileWal::read(LSN from) -> WalReadResult {
  const std::scoped_lock lock{mutex_};
  if (fd_ < 0 || from == invalid_lsn) {
    throw std::out_of_range{"FileWal: invalid LSN"};
  }
  flush_locked();

  const std::uint64_t offset = from - 1U;
  std::array<std::byte, sizeof(WalFrameHeader)> header_bytes{};
  if (!pread_exact(fd_, header_bytes, offset)) {
    throw std::out_of_range{"FileWal: EOF reading header"};
  }
  WalFrameHeader hdr{};
  std::memcpy(&hdr, header_bytes.data(), sizeof(WalFrameHeader));
  if (hdr.magic != wal_record_magic) {
    throw std::runtime_error{"FileWal: invalid record magic"};
  }

  std::vector<std::byte> payload(hdr.payload_len);
  if (hdr.payload_len > 0 && !pread_exact(fd_, payload, offset + sizeof(WalFrameHeader))) {
    throw std::out_of_range{"FileWal: truncated record payload"};
  }
  if (compute_checksum(hdr, payload) != hdr.checksum) {
    throw std::runtime_error{"FileWal: checksum mismatch"};
  }

  WalRecord record{
      .rmid = hdr.rmid,
      .info = hdr.info,
      .xid = hdr.xid,
      .blocks = {},
      .main_data = std::move(payload),
  };
  const LSN next_lsn = from + sizeof(WalFrameHeader) + hdr.payload_len;
  return WalReadResult{.record = std::move(record), .next_lsn = next_lsn};
}

auto FileWal::scan_all() -> std::vector<std::pair<LSN, WalRecord>> {
  const std::scoped_lock lock{mutex_};
  std::vector<std::pair<LSN, WalRecord>> records;
  if (fd_ < 0) {
    return records;
  }
  flush_locked();

  LSN cursor = 1;
  while (cursor <= flushed_lsn_) {
    const std::uint64_t offset = cursor - 1U;
    std::array<std::byte, sizeof(WalFrameHeader)> header_bytes{};
    if (!pread_exact(fd_, header_bytes, offset)) {
      break;
    }
    WalFrameHeader hdr{};
    std::memcpy(&hdr, header_bytes.data(), sizeof(WalFrameHeader));
    if (hdr.magic != wal_record_magic) {
      break;
    }
    std::vector<std::byte> payload(hdr.payload_len);
    if (hdr.payload_len > 0 && !pread_exact(fd_, payload, offset + sizeof(WalFrameHeader))) {
      break;
    }
    if (compute_checksum(hdr, payload) != hdr.checksum) {
      break;
    }

    records.emplace_back(cursor, WalRecord{
                                     .rmid = hdr.rmid,
                                     .info = hdr.info,
                                     .xid = hdr.xid,
                                     .blocks = {},
                                     .main_data = std::move(payload),
                                 });
    cursor += sizeof(WalFrameHeader) + hdr.payload_len;
  }
  return records;
}

auto FileWal::recycle(LSN /*before*/) -> void {
  // Single-file WAL keeps history until an explicit checkpoint/truncate.
}

auto FileWal::close() -> void {
  const std::scoped_lock lock{mutex_};
  if (fd_ >= 0) {
    flush_locked();
    ::close(fd_);
    fd_ = -1;
  }
}

auto recover_from_wal(FileWal& wal, TransactionManager& tx_manager, BufferPool& pool,
                      PageSource& source) -> RecoveryStats {
  RecoveryStats stats;
  const auto records = wal.scan_all();
  stats.records_scanned = records.size();

  TxID highest_xid = bootstrap_xid;
  std::unordered_set<TxID> seen_xids;
  std::unordered_set<TxID> committed_xids;

  for (const auto& [lsn, record] : records) {
    static_cast<void>(lsn);
    if (record.xid > highest_xid) {
      highest_xid = record.xid;
    }
    if (record.xid != invalid_xid) {
      seen_xids.insert(record.xid);
    }
    if (record.rmid == wal_rmid_tx && record.info == wal_info_tx_commit) {
      committed_xids.insert(record.xid);
    }
  }

  tx_manager.restore_from_recovery(highest_xid, committed_xids);
  stats.committed_txs = committed_xids.size();
  stats.aborted_txs =
      seen_xids.size() >= committed_xids.size() ? seen_xids.size() - committed_xids.size() : 0;

  // Redo heap mutations belonging to committed transactions when missing from disk pages.
  for (const auto& [lsn, record] : records) {
    if (record.rmid != wal_rmid_heap || !committed_xids.contains(record.xid)) {
      continue;
    }
    std::size_t offset = 0;
    const auto relation = read_scalar<std::uint32_t>(record.main_data, offset);
    const auto row_id = read_scalar<RowID>(record.main_data, offset);
    if (!relation || !row_id) {
      continue;
    }
    const RelFileNode rel{.tablespace = 1, .database = 1, .relation = *relation};
    HeapFile heap{pool, source, rel};

    if (record.info == wal_info_heap_insert) {
      const auto existing = heap.read(*row_id);
      if (existing.has_value() && existing->xmin() == record.xid) {
        continue;
      }
      const auto tuple_bytes = std::span<const std::byte>{record.main_data}.subspan(offset);
      const auto tuple = Tuple::deserialize(tuple_bytes);
      if (tuple.has_value()) {
        static_cast<void>(heap.append_mvcc(*tuple, lsn));
        ++stats.redone_inserts;
      }
    } else if (record.info == wal_info_heap_delete) {
      const auto existing = heap.read(*row_id);
      if (existing.has_value() && existing->xmax() != record.xid) {
        static_cast<void>(heap.set_xmax(*row_id, record.xid, lsn));
        ++stats.redone_deletes;
      }
    }
  }

  pool.flush_all();
  return stats;
}

}  // namespace kravidb::storage
