/// \file
/// \brief Text protocol shared by the database server and client.

export module network.protocol;

import std;
export import execution.executor;
export import storage.table_catalog;

export namespace kravidb::network {

/// \brief Builds the complete response for one client command.
///
/// Every response ends with a line containing `<EOF>` so the client knows
/// where the reply stops. Commands are `PING`, `SUMA|a|b`, or a SELECT.
[[nodiscard]] auto handle_command(std::string_view command, const storage::TableCatalog& catalog,
                                  execution::Executor& executor) -> std::string;

/// \brief Renders one result value as protocol text.
[[nodiscard]] auto format_value(const storage::Field& value) -> std::string;

}  // namespace kravidb::network
