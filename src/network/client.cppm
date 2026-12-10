/// \file
/// \brief Interactive TCP client for the database server.

export module network.client;

import std;

export namespace kravidb::network {

/// \brief One TCP connection to a database server.
///
/// Owns the socket and exposes a blocking request/response exchange. The
/// response string contains every line sent by the server, including the
/// final `<EOF>` marker.
class ClientSession {
  public:
  ClientSession(std::string host, std::uint16_t port);
  ~ClientSession();
  ClientSession(const ClientSession&) = delete;
  auto operator=(const ClientSession&) -> ClientSession& = delete;
  ClientSession(ClientSession&&) = delete;
  auto operator=(ClientSession&&) -> ClientSession& = delete;

  [[nodiscard]] auto connected() const noexcept -> bool { return socket_fd_ >= 0; }
  [[nodiscard]] auto last_error() const -> const std::string& { return last_error_; }

  /// \brief Sends one line and reads until the `<EOF>` marker.
  [[nodiscard]] auto request(std::string_view command) -> std::expected<std::string, std::string>;

  /// \brief Closes the socket. Safe to call more than once.
  auto close() noexcept -> void;

  private:
  int socket_fd_{-1};
  std::string host_;
  std::uint16_t port_{0};
  std::string last_error_;
};

/// \brief Connects to `host:port` and runs an interactive SQL REPL.
///
/// \return Process exit code: 0 on a clean disconnect, 1 on a connection error.
[[nodiscard]] auto run_client(std::string_view host, std::uint16_t port) -> int;

}  // namespace kravidb::network
