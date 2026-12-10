import std;
import kravidb;

namespace {

constexpr std::uint32_t max_port = 65535;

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
  const std::string host = argc > 1 ? std::string{argument(argv, 1)} : "127.0.0.1";
  const std::uint16_t port =
      argc > 2 ? parse_port(argument(argv, 2)) : kravidb::network::default_port;
  if (port == 0) {
    std::cerr << "usage: db_client [host] [port]\n";
    return 1;
  }
  return kravidb::network::run_client(host, port);
}
