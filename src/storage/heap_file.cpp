module storage.heap_file;

import std;
import storage.buffer_pool;
import storage.page;
import storage.page_source;
import storage.relation_file;
import storage.row_id;
import storage.tuple;

namespace kravidb::storage {

auto HeapFile::append(const Tuple& tuple) -> RowID {
  const auto bytes = tuple.serialize();
  return append_bytes(bytes, invalid_lsn);
}

auto HeapFile::append_mvcc(const Tuple& tuple, LSN lsn) -> RowID {
  const auto bytes = tuple.serialize_with_mvcc();
  return append_bytes(bytes, lsn);
}

auto HeapFile::append_bytes(std::span<const std::byte> bytes, LSN lsn) -> RowID {
  if (!Page{}.has_space(bytes.size())) {
    throw std::length_error{"tuple does not fit an empty page"};
  }

  const auto pages = source_.block_count(rel_, Fork::main);
  if (pages > 0) {
    if (const auto slot = append_at(static_cast<BlockNumber>(pages - 1U), bytes, lsn)) {
      return encode_row_id(RowLocation{.page_id = pages - 1U, .slot_id = *slot});
    }
  }

  source_.extend(rel_, Fork::main, 1);
  const auto block = static_cast<BlockNumber>(source_.block_count(rel_, Fork::main) - 1U);
  std::optional<SlotID> slot;
  {
    auto guard = pool_.new_page(tag_for(block));
    guard->lock_exclusive();
    auto& page = guard->page();
    slot = page.insert_tuple(bytes);
    if (lsn != invalid_lsn) {
      auto hdr = page.header();
      hdr.pd_lsn = lsn;
      page.set_header(hdr);
      page.set_checksum();
    }
    guard->mark_dirty();
  }
  if (!slot) {
    throw std::length_error{"tuple does not fit a new page"};
  }
  return encode_row_id(RowLocation{.page_id = block, .slot_id = *slot});
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
auto HeapFile::set_xmax(RowID row_id, std::uint32_t xmax, LSN lsn) -> bool {
  const auto location = decode_row_id(row_id);
  if (location.page_id >= page_count()) {
    return false;
  }

  auto guard = pool_.read(tag_for(location.page_id));
  guard->lock_exclusive();
  auto& page = guard->page();
  if (!page.validate() || location.slot_id >= page.item_count()) {
    return false;
  }

  const auto slot = static_cast<std::uint16_t>(location.slot_id);
  auto entry = page.item(slot);
  if (entry.flags() != ItemIdFlag::normal) {
    return false;
  }

  const auto tuple_span = page.mutable_bytes().subspan(entry.offset(), entry.length());
  if (!Tuple::patch_xmax(tuple_span, xmax)) {
    // Legacy tuple without an MVCC header: mark its line pointer dead.
    entry.set_flags(ItemIdFlag::dead);
    const std::uint32_t raw = entry.raw();
    const auto item_offset = sizeof(PageHeader) + (static_cast<std::size_t>(slot) * sizeof(ItemId));
    std::memcpy(page.mutable_bytes().subspan(item_offset, sizeof(raw)).data(), &raw, sizeof(raw));
  }

  if (lsn != invalid_lsn) {
    auto hdr = page.header();
    hdr.pd_lsn = lsn;
    page.set_header(hdr);
  }
  page.set_checksum();
  guard->mark_dirty();
  return true;
}

auto HeapFile::read_page_rows(BlockNumber block) -> std::vector<std::pair<RowID, Tuple>> {
  std::vector<std::pair<RowID, Tuple>> rows;
  if (block >= page_count()) {
    return rows;
  }
  auto guard = pool_.read(tag_for(block));
  guard->lock_shared();
  const auto& page = guard->page();
  if (!page.validate()) {
    return rows;
  }
  for (std::uint16_t slot = 0; slot < page.item_count(); ++slot) {
    const auto item = page.item(slot);
    if (item.flags() != ItemIdFlag::normal) {
      continue;
    }
    try {
      auto tuple = Tuple::deserialize(page.tuple_at(slot));
      if (tuple) {
        rows.emplace_back(encode_row_id(RowLocation{.page_id = block, .slot_id = slot}),
                          std::move(*tuple));
      }
    } catch (const std::exception&) {
      continue;
    }
  }
  return rows;
}

auto HeapFile::read(RowID row_id) -> std::optional<Tuple> {
  const auto location = decode_row_id(row_id);
  if (location.page_id >= page_count()) {
    return std::nullopt;
  }

  auto guard = pool_.read(tag_for(location.page_id));
  guard->lock_shared();
  const auto& page = guard->page();
  if (!page.validate() || location.slot_id >= page.item_count()) {
    return std::nullopt;
  }

  const auto item = page.item(static_cast<std::uint16_t>(location.slot_id));
  if (item.flags() != ItemIdFlag::normal) {
    return std::nullopt;
  }

  try {
    return Tuple::deserialize(page.tuple_at(static_cast<std::uint16_t>(location.slot_id)));
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

auto HeapFile::scan(const std::function<bool(RowID, const Tuple&)>& visit) -> void {
  const auto pages = page_count();
  for (BlockNumber block = 0; block < pages; ++block) {
    std::vector<std::pair<RowID, Tuple>> rows;
    {
      auto guard = pool_.read(tag_for(block));
      guard->lock_shared();
      const auto& page = guard->page();
      if (!page.validate()) {
        continue;
      }
      for (std::uint16_t slot = 0; slot < page.item_count(); ++slot) {
        const auto item = page.item(slot);
        if (item.flags() != ItemIdFlag::normal) {
          continue;
        }
        try {
          auto tuple = Tuple::deserialize(page.tuple_at(slot));
          if (tuple) {
            rows.emplace_back(encode_row_id(RowLocation{.page_id = block, .slot_id = slot}),
                              std::move(*tuple));
          }
        } catch (const std::exception&) {
          continue;
        }
      }
    }

    for (const auto& [row_id, tuple] : rows) {
      if (!visit(row_id, tuple)) {
        return;
      }
    }
  }
}

auto HeapFile::page_count() const -> BlockNumber {
  return source_.block_count(rel_, Fork::main);
}

auto HeapFile::flush() -> void {
  pool_.flush_all();
}

auto HeapFile::tag_for(BlockNumber block) const -> BufferTag {
  return BufferTag{.rel = rel_, .fork = Fork::main, .block = block};
}

auto HeapFile::append_at(BlockNumber block, std::span<const std::byte> bytes, LSN lsn)
    -> std::optional<SlotID> {
  std::optional<SlotID> slot;
  {
    auto guard = pool_.read(tag_for(block));
    guard->lock_exclusive();
    auto& page = guard->page();
    if (!page.validate()) {
      page = Page{};
    }
    if (!page.has_space(bytes.size())) {
      return std::nullopt;
    }
    slot = page.insert_tuple(bytes);
    if (lsn != invalid_lsn) {
      auto hdr = page.header();
      hdr.pd_lsn = lsn;
      page.set_header(hdr);
      page.set_checksum();
    }
    guard->mark_dirty();
  }
  return slot;
}

}  // namespace kravidb::storage
