/// \file
/// \brief Transaction lifecycle, MVCC snapshots and tuple visibility rules.

export module storage.transaction;

import std;

export namespace kravidb::storage {

/// \brief Monotonic transaction identifier.
using TxID = std::uint32_t;

/// \brief Sentinel meaning "no transaction" (e.g. live tuple `xmax`).
inline constexpr TxID invalid_xid = 0;

/// \brief Pre-committed transaction id for legacy/bootstrapped tuples.
inline constexpr TxID bootstrap_xid = 1;

/// \brief Lifecycle state of a transaction.
enum class TxState : std::uint8_t {
  active,
  committed,
  aborted,
};

/// \brief Immutable point-in-time snapshot taken at statement or transaction start.
struct Snapshot {
  /// \brief First unassigned transaction id when the snapshot was taken.
  TxID xmax_horizon{bootstrap_xid + 1};

  /// \brief Transaction id of the reader itself (for read-your-own-writes), or `invalid_xid`.
  TxID self_xid{invalid_xid};

  /// \brief Transactions that were still running when this snapshot was taken.
  std::unordered_set<TxID> active_xids;
};

/// \brief Thread-safe transaction manager implementing Snapshot Isolation (MVCC).
class TransactionManager {
  public:
  TransactionManager() = default;
  TransactionManager(const TransactionManager&) = delete;
  auto operator=(const TransactionManager&) -> TransactionManager& = delete;
  TransactionManager(TransactionManager&&) = delete;
  auto operator=(TransactionManager&&) -> TransactionManager& = delete;
  ~TransactionManager() = default;

  /// \brief Starts a new transaction and marks it active.
  [[nodiscard]] auto begin() -> TxID {
    const std::unique_lock lock{mutex_};
    const TxID xid = next_xid_++;
    states_.try_emplace(xid, TxState::active);
    active_.insert(xid);
    return xid;
  }

  /// \brief Marks `xid` committed so subsequent snapshots see its writes.
  auto commit(TxID xid) -> void {
    const std::unique_lock lock{mutex_};
    states_.insert_or_assign(xid, TxState::committed);
    active_.erase(xid);
  }

  /// \brief Marks `xid` aborted so no snapshot ever sees its writes.
  auto abort(TxID xid) -> void {
    const std::unique_lock lock{mutex_};
    states_.insert_or_assign(xid, TxState::aborted);
    active_.erase(xid);
  }

  /// \brief Current state of `xid`.
  [[nodiscard]] auto state(TxID xid) const -> TxState {
    if (xid == bootstrap_xid) {
      return TxState::committed;
    }
    if (xid == invalid_xid) {
      return TxState::aborted;
    }
    const std::shared_lock lock{mutex_};
    const auto found = states_.find(xid);
    if (found == states_.end()) {
      return TxState::aborted;
    }
    return found->second;
  }

  /// \brief Captures a consistent MVCC snapshot without blocking active writers.
  [[nodiscard]] auto take_snapshot(TxID self_xid = invalid_xid) const -> Snapshot {
    const std::shared_lock lock{mutex_};
    return Snapshot{
        .xmax_horizon = next_xid_,
        .self_xid = self_xid,
        .active_xids = active_,
    };
  }

  /// \brief Evaluates whether a tuple with `(xmin, xmax)` is visible under `snapshot`.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  [[nodiscard]] auto is_visible(TxID xmin, TxID xmax, const Snapshot& snapshot) const -> bool {
    if (!is_xid_visible(xmin, snapshot)) {
      return false;
    }
    if (xmax == invalid_xid) {
      return true;
    }
    return !is_xid_visible(xmax, snapshot);
  }

  /// \brief Restores committed transaction states after WAL crash recovery.
  auto restore_from_recovery(TxID highest_seen_xid, const std::unordered_set<TxID>& committed_xids)
      -> void {
    const std::unique_lock lock{mutex_};
    states_.clear();
    active_.clear();
    for (const TxID xid : committed_xids) {
      states_.insert_or_assign(xid, TxState::committed);
    }
    next_xid_ = std::max<TxID>(bootstrap_xid + 1, highest_seen_xid + 1);
  }

  private:
  [[nodiscard]] auto is_xid_visible(TxID xid, const Snapshot& snapshot) const -> bool {
    if (xid == bootstrap_xid) {
      return true;
    }
    if (xid == invalid_xid) {
      return false;
    }
    if (snapshot.self_xid != invalid_xid && xid == snapshot.self_xid) {
      return true;
    }
    if (xid >= snapshot.xmax_horizon) {
      return false;
    }
    if (snapshot.active_xids.contains(xid)) {
      return false;
    }
    return state(xid) == TxState::committed;
  }

  mutable std::shared_mutex mutex_;
  TxID next_xid_{bootstrap_xid + 1};
  std::unordered_map<TxID, TxState> states_;
  std::unordered_set<TxID> active_;
};

}  // namespace kravidb::storage
