import std;
import kravidb;

namespace {

constexpr std::size_t buffer_frames = 64;
constexpr std::uint32_t max_port = 65535;
constexpr std::uint16_t default_port = 5432;

[[nodiscard]] auto argument(char** argv, int index) -> std::string_view {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  return std::string_view{argv[index]};
}

auto parse_port(std::string_view text) -> std::uint16_t {
  std::uint32_t value{0};
  const auto result = std::from_chars(text.begin(), text.end(), value);
  if (static_cast<int>(result.ec) != 0 || result.ptr != text.end() || value > max_port) {
    return 0;
  }
  return static_cast<std::uint16_t>(value);
}

}  // namespace

auto main(int argc, char** argv) -> int {
  const std::filesystem::path data_directory =
      argc > 1 ? std::filesystem::path{argument(argv, 1)} : std::filesystem::path{"data"};
  const std::uint16_t port = argc > 2 ? parse_port(argument(argv, 2)) : default_port;
  if (port == 0) {
    std::cerr << "usage: db_server [data-directory] [port]\n";
    return 1;
  }

  const auto catalog = kravidb::storage::TableCatalog::load(data_directory / "catalog.tsv");
  if (!catalog) {
    std::cerr << "catalog: " << catalog.error() << '\n';
    return 1;
  }

  kravidb::storage::DirectoryPageSource source{data_directory};
  for (const auto& table : catalog->tables()) {
    static_cast<void>(source.block_count(kravidb::storage::TableCatalog::rel_file_node(table),
                                         kravidb::storage::Fork::main));
  }

  kravidb::storage::NoopWal wal;
  kravidb::storage::ClockSweepBufferPool pool{buffer_frames, source, wal};
  kravidb::network::Server server{
      *catalog, pool, source, {.bind_address = "127.0.0.1", .port = port}};
  server.run();
  return 0;
}
