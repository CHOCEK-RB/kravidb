#include <gtest/gtest.h>

import std;
import kravidb;

namespace {

using kravidb::execution::Executor;
using kravidb::network::handle_command;
using kravidb::storage::ClockSweepBufferPool;
using kravidb::storage::Field;
using kravidb::storage::HeapFile;
using kravidb::storage::MemoryPageSource;
using kravidb::storage::NoopWal;
using kravidb::storage::TableCatalog;
using kravidb::storage::Tuple;

constexpr std::string_view catalog_text =
    "estudiantes\t1\tid:INT:pk\tnombre:VARCHAR\tedad:INT\tpromedio:FLOAT\tactivo:BOOLEAN\n";
constexpr std::size_t cache_frames = 8;
constexpr std::int64_t ana_age = 25;
constexpr double ana_average = 90.5;
constexpr std::int64_t luis_age = 20;
constexpr double luis_average = 75.0;
constexpr std::int64_t eva_age = 30;
constexpr double eva_average = 88.0;
constexpr std::size_t data_limit = 2;

[[nodiscard]] auto make_tuple(std::int64_t identifier, std::string name, std::int64_t age,
                              double average, bool active) -> Tuple {
  return Tuple{std::vector<Field>{identifier, std::move(name), age, average, active}};
}

struct ProtocolFixture {
  TableCatalog catalog;
  MemoryPageSource source;
  NoopWal wal;
  ClockSweepBufferPool pool{cache_frames, source, wal};
  Executor executor{pool, source};
  HeapFile heap{pool, source, TableCatalog::rel_file_node(*catalog.table("estudiantes"))};

  ProtocolFixture() : catalog(*TableCatalog::parse(catalog_text)) {
    static_cast<void>(heap.append(make_tuple(1, "Ana", ana_age, ana_average, true)));
    static_cast<void>(heap.append(make_tuple(2, "Luis", luis_age, luis_average, false)));
    static_cast<void>(heap.append(make_tuple(3, "Eva", eva_age, eva_average, true)));
  }
};

}  // namespace

TEST(NetworkProtocol, AnswersPingAndSuma) {
  ProtocolFixture fixture;
  EXPECT_EQ(handle_command("PING", fixture.catalog, fixture.executor), "OK|PONG\n<EOF>\n");
  EXPECT_EQ(handle_command("SUMA|2|3", fixture.catalog, fixture.executor), "OK|5\n<EOF>\n");
  EXPECT_TRUE(handle_command("SUMA|2|nope", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|protocol|"));
}

TEST(NetworkProtocol, RunsSelectAndFormatsRows) {
  ProtocolFixture fixture;
  const auto response = handle_command("SELECT nombre, edad FROM estudiantes WHERE edad >= 25;",
                                       fixture.catalog, fixture.executor);
  EXPECT_TRUE(response.starts_with("OK|rows=2|ms=")) << response;
  EXPECT_NE(response.find("nombre|edad\n"), std::string::npos) << response;
  EXPECT_NE(response.find("Ana|25\n"), std::string::npos) << response;
  EXPECT_NE(response.find("Eva|30\n"), std::string::npos) << response;
  EXPECT_TRUE(response.ends_with("<EOF>\n")) << response;
}

TEST(NetworkProtocol, PrintsHelp) {
  ProtocolFixture fixture;
  const auto help = handle_command("HELP", fixture.catalog, fixture.executor);
  EXPECT_TRUE(help.starts_with("OK|Ayuda\n")) << help;
  EXPECT_NE(help.find("TABLES"), std::string::npos) << help;
  EXPECT_NE(help.find("DATA <tabla> [n]"), std::string::npos) << help;
  EXPECT_TRUE(help.ends_with("<EOF>\n")) << help;
}

TEST(NetworkProtocol, ListsTablesAndDescribesColumns) {
  ProtocolFixture fixture;
  const auto tables = handle_command("TABLES", fixture.catalog, fixture.executor);
  EXPECT_TRUE(tables.starts_with("OK|rows=1|ms=")) << tables;
  EXPECT_NE(tables.find("tabla|relation|columnas\n"), std::string::npos) << tables;
  EXPECT_NE(tables.find("estudiantes|1|id, nombre, edad, promedio, activo"), std::string::npos)
      << tables;

  const auto description =
      handle_command("DESCRIBE estudiantes", fixture.catalog, fixture.executor);
  EXPECT_TRUE(description.starts_with("OK|rows=5|ms=")) << description;
  EXPECT_NE(description.find("id|INT|si\n"), std::string::npos) << description;
  EXPECT_NE(description.find("nombre|VARCHAR|no\n"), std::string::npos) << description;
}

TEST(NetworkProtocol, ShowsTableDataWithLimit) {
  ProtocolFixture fixture;
  const auto command = std::format("DATA estudiantes {}", data_limit);
  const auto response = handle_command(command, fixture.catalog, fixture.executor);
  EXPECT_TRUE(response.starts_with(std::format("OK|rows={}|ms=", data_limit))) << response;
  EXPECT_NE(response.find("id|nombre|edad|promedio|activo\n"), std::string::npos) << response;
  EXPECT_NE(response.find("1|Ana|25|90.5|true\n"), std::string::npos) << response;
  EXPECT_TRUE(handle_command("DATA estudiantes nope", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|protocol|"));
  EXPECT_TRUE(handle_command("DESCRIBE faltante", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|semantic|"));
}

TEST(NetworkProtocol, ReportsEmptyAndInvalidCommands) {
  ProtocolFixture fixture;
  EXPECT_TRUE(handle_command("   ", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|protocol|-|empty command"));
  EXPECT_TRUE(
      handle_command("SELECT @", fixture.catalog, fixture.executor).starts_with("ERROR|lexical|"));
  EXPECT_TRUE(handle_command("SELECT FROM estudiantes;", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|syntax|"));
  EXPECT_TRUE(handle_command("SELECT nope FROM estudiantes;", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|semantic|"));
}

TEST(NetworkProtocol, FormatsTypedSelectAstTree) {
  ProtocolFixture fixture;
  const auto response = handle_command(
      "AST SELECT id, nombre FROM estudiantes WHERE promedio >= 3.5 AND activo = TRUE;",
      fixture.catalog, fixture.executor);
  const std::string expected =
      "OK|AST\n"
      "SelectStmt estudiantes (oid=1)\n"
      "├─ Targets\n"
      "│  ├─ id : bigint (#1)\n"
      "│  └─ nombre : varchar (#2)\n"
      "└─ Where : boolean\n"
      "   └─ AND : boolean\n"
      "      ├─ >= : boolean\n"
      "      │  ├─ promedio : float (#4)\n"
      "      │  └─ 3.5 : float\n"
      "      └─ = : boolean\n"
      "         ├─ activo : boolean (#5)\n"
      "         └─ TRUE : boolean\n"
      "<EOF>\n";
  EXPECT_EQ(response, expected);

  EXPECT_TRUE(
      handle_command("AST", fixture.catalog, fixture.executor).starts_with("ERROR|protocol|"));
  EXPECT_TRUE(handle_command("AST SELECT nope FROM estudiantes;", fixture.catalog, fixture.executor)
                  .starts_with("ERROR|semantic|"));
}
