module;

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

module network.client;

import std;

namespace kravidb::network {

namespace {

constexpr std::string_view end_marker = "<EOF>";

[[nodiscard]] auto trim(std::string_view text) -> std::string_view {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

[[nodiscard]] auto recv_line(int fd, std::string& line) -> bool {
  line.clear();
  char character = '\0';
  while (true) {
    const auto received = ::recv(fd, &character, 1, 0);
    if (received <= 0) {
      return false;
    }
    if (character == '\n') {
      return true;
    }
    if (character != '\r') {
      line.push_back(character);
    }
  }
}

[[nodiscard]] auto send_line(int fd, std::string_view line) -> bool {
  const std::string message = std::string{line} + "\n";
  std::size_t sent = 0;
  const std::span<const char> payload{message};
  while (sent < payload.size()) {
    const auto written = ::send(fd, payload.subspan(sent).data(), payload.size() - sent, 0);
    if (written <= 0) {
      return false;
    }
    sent += static_cast<std::size_t>(written);
  }
  return true;
}

[[nodiscard]] auto is_immediate(std::string_view command) -> bool {
  return command == "PING" || command == "SUMA" || command == "SALIR" ||
         command.starts_with("SUMA|");
}

}  // namespace

auto run_client(std::string_view host, std::uint16_t port) -> int {
  const auto socket_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (socket_fd < 0) {
    std::cerr << "cannot create client socket\n";
    return 1;
  }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  if (::inet_pton(AF_INET, std::string{host}.c_str(), &address.sin_addr) != 1) {
    std::cerr << "invalid host: " << host << '\n';
    ::close(socket_fd);
    return 1;
  }

  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (::connect(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    std::cerr << "cannot connect to " << host << ':' << port << '\n';
    ::close(socket_fd);
    return 1;
  }

  std::cout << "connected to " << host << ':' << port << "\n";
  std::string pending;
  std::string line;
  while (true) {
    std::cout << (pending.empty() ? "kravidb> " : "...> ") << std::flush;
    if (!std::getline(std::cin, line)) {
      break;
    }
    const auto command = trim(line);
    if (command.empty()) {
      continue;
    }

    pending += (pending.empty() ? "" : " ") + std::string{command};
    const auto complete = is_immediate(pending) || pending.ends_with(';');
    if (!complete) {
      continue;
    }

    if (!send_line(socket_fd, pending)) {
      std::cerr << "connection lost\n";
      break;
    }
    const auto quit = pending == "SALIR";
    pending.clear();

    while (recv_line(socket_fd, line)) {
      if (line == end_marker) {
        break;
      }
      std::cout << line << '\n';
    }
    if (quit) {
      break;
    }
  }

  ::close(socket_fd);
  return 0;
}

}  // namespace kravidb::network
