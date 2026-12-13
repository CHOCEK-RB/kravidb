module;

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>

module network.server;

import std;
import network.protocol;
import storage.file_wal;

namespace kravidb::network {

namespace {

constexpr int backlog = 16;
constexpr int receive_buffer_size = 4096;

[[nodiscard]] auto recv_line(int fd, std::string& line) -> bool {
  line.clear();
  std::array<char, receive_buffer_size> buffer{};
  while (true) {
    const auto received = ::recv(fd, buffer.data(), buffer.size(), 0);
    if (received <= 0) {
      return false;
    }
    const std::span<const char> chunk{buffer.data(), static_cast<std::size_t>(received)};
    for (const auto character : chunk) {
      if (character == '\n') {
        return true;
      }
      if (character != '\r') {
        line.push_back(character);
      }
    }
  }
}

[[nodiscard]] auto send_all(int fd, std::string_view data) -> bool {
  std::size_t sent = 0;
  const std::span<const char> payload{data};
  while (sent < payload.size()) {
    const auto written = ::send(fd, payload.subspan(sent).data(), payload.size() - sent, 0);
    if (written <= 0) {
      return false;
    }
    sent += static_cast<std::size_t>(written);
  }
  return true;
}

}  // namespace

Server::Server(storage::TableCatalog& catalog, storage::BufferPool& pool,
               storage::PageSource& source, execution::ExecutionContext context,
               ServerConfig config)
    : catalog_{catalog},
      pool_{pool},
      source_{source},
      context_{context},
      config_{std::move(config)} {}

auto Server::run() -> void {
  static_cast<void>(::signal(SIGPIPE, SIG_IGN));

  const auto server_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd < 0) {
    throw std::runtime_error{"cannot create server socket"};
  }

  const int reuse = 1;
  static_cast<void>(::setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)));

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(config_.port);
  if (::inet_pton(AF_INET, config_.bind_address.c_str(), &address.sin_addr) != 1) {
    ::close(server_fd);
    throw std::runtime_error{"invalid bind address: " + config_.bind_address};
  }

  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (::bind(server_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    ::close(server_fd);
    throw std::runtime_error{"cannot bind " + config_.bind_address + ":" +
                             std::to_string(config_.port)};
  }
  if (::listen(server_fd, backlog) < 0) {
    ::close(server_fd);
    throw std::runtime_error{"cannot listen on the configured port"};
  }

  std::cout << std::format("kravidb db_server listening on {}:{}\n", config_.bind_address,
                           config_.port);
  std::cout.flush();

  while (true) {
    const auto client_fd = ::accept(server_fd, nullptr, nullptr);
    if (client_fd < 0) {
      if (errno == EINTR) {
        continue;
      }
      continue;
    }
    std::thread{[this, client_fd] { serve(client_fd); }}.detach();
  }
}

auto Server::serve(int client_fd) -> void {
  std::optional<storage::TxID> active_xid;
  try {
    execution::Executor executor{pool_, source_, context_};
    std::string line;
    while (recv_line(client_fd, line)) {
      std::string response;
      try {
        response = handle_command(line, catalog_, executor, active_xid);
      } catch (const std::exception& error) {
        response = std::format("ERROR|internal|-|{}\n<EOF>\n", error.what());
      }
      if (!send_all(client_fd, response)) {
        break;
      }
    }
  } catch (const std::exception& error) {
    // A broken session must not take down the server.
    std::cerr << "session error: " << error.what() << '\n';
  }
  // Abrupt client disconnect with an open transaction: roll it back cleanly.
  if (active_xid.has_value() && context_.tx_manager != nullptr) {
    if (context_.wal != nullptr) {
      const auto lsn = context_.wal->insert(storage::make_tx_abort_record(*active_xid));
      context_.wal->flush(lsn);
    }
    context_.tx_manager->abort(*active_xid);
  }
  ::close(client_fd);
}

}  // namespace kravidb::network
