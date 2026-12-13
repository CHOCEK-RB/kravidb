/// \file
/// \brief Concurrent TCP server for the SELECT engine.

export module network.server;

import std;
export import execution.executor;
export import storage.buffer_pool;
export import storage.page_source;
export import storage.table_catalog;

export namespace kravidb::network {

/// \brief Default port for the database server.
inline constexpr std::uint16_t default_port = 5432;

/// \brief Address and port served by the database.
struct ServerConfig {
  std::string bind_address{"127.0.0.1"};
  std::uint16_t port{default_port};
};

/// \brief Accepts TCP clients and runs one SQL pipeline per connection.
class Server {
  public:
  Server(storage::TableCatalog& catalog, storage::BufferPool& pool, storage::PageSource& source,
         execution::ExecutionContext context, ServerConfig config = {});

  /// \brief Listens until the process is stopped.
  auto run() -> void;

  private:
  auto serve(int client_fd) -> void;

  // NOLINTBEGIN(cppcoreguidelines-avoid-const-or-ref-data-members)
  storage::TableCatalog& catalog_;
  storage::BufferPool& pool_;
  storage::PageSource& source_;
  // NOLINTEND(cppcoreguidelines-avoid-const-or-ref-data-members)
  execution::ExecutionContext context_;
  ServerConfig config_;
};

}  // namespace kravidb::network
