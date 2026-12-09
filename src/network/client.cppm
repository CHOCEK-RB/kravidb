/// \file
/// \brief Interactive TCP client for the database server.

export module network.client;

import std;

export namespace kravidb::network {

/// \brief Connects to `host:port` and runs an interactive SQL REPL.
///
/// \return Process exit code: 0 on a clean disconnect, 1 on a connection error.
[[nodiscard]] auto run_client(std::string_view host, std::uint16_t port) -> int;

}  // namespace kravidb::network
