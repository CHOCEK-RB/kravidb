import std;
import kravidb;

#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/dom/table.hpp>
#include <ftxui/screen/color.hpp>

namespace {

namespace tui = ftxui;

constexpr std::size_t rows_prefix = 5;
constexpr std::uint32_t max_port = 65535;
constexpr std::uint16_t default_port = 5433;
constexpr int controls_width = 42;

[[nodiscard]] auto argument(char** argv, int index) -> std::string_view {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  return std::string_view{argv[index]};
}

[[nodiscard]] auto parse_port(std::string_view text) -> std::uint16_t {
  std::uint32_t value{0};
  const auto result = std::from_chars(text.begin(), text.end(), value);
  if (result.ec != std::errc{} || result.ptr != text.end() || value > max_port) {
    return 0;
  }
  return static_cast<std::uint16_t>(value);
}

struct ParsedResponse {
  bool error{false};
  std::string status;
  std::string text;
  std::string header;
  std::vector<std::vector<std::string>> rows;
};

[[nodiscard]] auto split(std::string_view text, char separator) -> std::vector<std::string> {
  std::vector<std::string> parts;
  std::size_t start = 0;
  while (true) {
    const auto position = text.find(separator, start);
    if (position == std::string_view::npos) {
      parts.emplace_back(text.substr(start));
      return parts;
    }
    parts.emplace_back(text.substr(start, position - start));
    start = position + 1;
  }
}

[[nodiscard]] auto module_for_phase(std::string_view phase) -> std::string_view {
  if (phase == "lexical") {
    return "sql.lexer";
  }
  if (phase == "syntax") {
    return "sql.select_ll1";
  }
  if (phase == "semantic") {
    return "sql.select_analyzer";
  }
  if (phase == "execution") {
    return "execution.executor";
  }
  if (phase == "protocol") {
    return "network.protocol";
  }
  return phase;
}

[[nodiscard]] auto parse_response(std::string_view raw) -> ParsedResponse {
  ParsedResponse parsed;
  std::vector<std::string> lines;
  for (const auto& line : split(raw, '\n')) {
    if (!line.empty() && line != "<EOF>") {
      lines.push_back(line);
    }
  }
  if (lines.empty()) {
    parsed.error = true;
    parsed.status = "respuesta vacía";
    return parsed;
  }

  const auto& first = lines.front();
  if (first.starts_with("ERROR|")) {
    const auto fields = split(first, '|');
    const auto phase = fields.size() > 1 ? fields.at(1) : "internal";
    const auto position = fields.size() > 2 ? fields.at(2) : "-";
    const auto message = fields.size() > 3 ? fields.at(3) : "error";
    parsed.error = true;
    parsed.status = std::format("ERROR · {} · {}", module_for_phase(phase), position);
    parsed.text = message;
    return parsed;
  }

  if (first.starts_with("OK|rows=")) {
    const auto fields = split(first, '|');
    parsed.status =
        "OK · " + (fields.size() > 1 ? fields.at(1).substr(rows_prefix) : "?") + " filas";
    if (lines.size() > 1) {
      parsed.header = lines.at(1);
      for (std::size_t index = 2; index < lines.size(); ++index) {
        parsed.rows.push_back(split(lines.at(index), '|'));
      }
    }
    return parsed;
  }

  parsed.status = first.size() > 3 ? first.substr(3) : first;
  for (std::size_t index = 1; index < lines.size(); ++index) {
    if (!parsed.text.empty()) {
      parsed.text += '\n';
    }
    parsed.text += lines.at(index);
  }
  return parsed;
}

[[nodiscard]] auto result_table(const ParsedResponse& parsed) -> tui::Element {
  if (parsed.header.empty()) {
    return tui::paragraph(parsed.text.empty() ? "Sin resultados" : parsed.text) | tui::flex;
  }
  std::vector<std::vector<std::string>> cells;
  cells.push_back(split(parsed.header, '|'));
  cells.insert(cells.end(), parsed.rows.begin(), parsed.rows.end());
  tui::Table table{std::move(cells)};
  table.SelectAll().Border(tui::LIGHT);
  table.SelectRow(0).Decorate(tui::bold);
  table.SelectRow(0).Decorate(tui::color(tui::Color::Cyan));
  return table.Render() | tui::flex;
}

}  // namespace

auto main(int argc, char** argv) -> int {
  const std::string host = argc > 1 ? std::string{argument(argv, 1)} : "127.0.0.1";
  const std::uint16_t port = argc > 2 ? parse_port(argument(argv, 2)) : default_port;

  kravidb::network::ClientSession session{host, port};
  auto screen = tui::ScreenInteractive::Fullscreen();

  std::string sql = "SELECT * FROM estudiantes;";
  std::string table_name = "estudiantes";
  std::string status = session.connected() ? "conectado a " + host + ":" + std::to_string(port)
                                           : session.last_error();
  std::string raw;
  ParsedResponse parsed;
  bool show_raw = false;
  bool show_state = false;

  const auto run = [&](std::string command) {
    const auto response = session.request(command);
    if (!response) {
      parsed = {};
      parsed.error = true;
      parsed.status = "ERROR · red";
      parsed.text = response.error();
      status = parsed.status;
      return;
    }
    raw = *response;
    parsed = parse_response(raw);
    status = parsed.status;
  };

  const auto execute_sql = [&] {
    std::string command = sql;
    if (!command.ends_with(';')) {
      command += ';';
    }
    run(command);
  };

  tui::InputOption sql_option;
  sql_option.placeholder = "SELECT ...;";
  sql_option.on_enter = execute_sql;
  auto sql_input = tui::Input(sql, sql_option);

  tui::InputOption table_option;
  table_option.placeholder = "estudiantes";
  auto table_input = tui::Input(table_name, table_option);

  auto run_button = tui::Button("Ejecutar", execute_sql);
  auto help_button = tui::Button("Ayuda", [&] { run("HELP"); });
  auto tables_button = tui::Button("Tablas", [&] { run("TABLES"); });
  auto describe_button = tui::Button("Describir", [&] { run("DESCRIBE " + table_name); });
  auto data_button = tui::Button("Datos", [&] { run("DATA " + table_name + " 20"); });
  auto ping_button = tui::Button("Ping", [&] { run("PING"); });
  auto quit_button = tui::Button("Salir", [&] { screen.Exit(); });

  auto buttons =
      tui::Container::Horizontal({run_button, help_button, tables_button, describe_button,
                                  data_button, ping_button, quit_button});

  auto raw_panel = tui::Collapsible("Depuración · protocolo crudo",
                                    tui::Renderer([&] { return tui::paragraph(raw); }), &show_raw);
  auto state_panel = tui::Collapsible(
      "Depuración · estado de sesión", tui::Renderer([&] {
        return tui::vbox({
            tui::text("host: " + host + ":" + std::to_string(port)),
            tui::text("conectado: " + std::string{session.connected() ? "si" : "no"}),
            tui::text("tabla: " + table_name),
            tui::text("status: " + status),
        });
      }),
      &show_state);
  auto debug_panels = tui::Container::Vertical({raw_panel, state_panel});

  auto component = tui::Container::Vertical({sql_input, table_input, buttons, debug_panels});

  auto renderer = tui::Renderer(component, [&] {
    const auto status_color = parsed.error ? tui::Color::Red : tui::Color::Green;
    auto header = tui::hbox({
        tui::text("kravidb") | tui::bold | tui::color(tui::Color::Cyan),
        tui::text("  ·  SELECT en disco"),
        tui::filler(),
        tui::text(status) | tui::color(status_color),
    });

    auto controls = tui::vbox({
        tui::text("SQL") | tui::bold,
        sql_input->Render() | tui::border,
        tui::text("Tabla") | tui::bold,
        table_input->Render() | tui::border,
        buttons->Render() | tui::border,
    });

    auto body = tui::hbox({
        controls | tui::size(tui::WIDTH, tui::EQUAL, controls_width),
        tui::separator(),
        tui::vbox({
            result_table(parsed) | tui::flex,
            tui::separator(),
            debug_panels->Render(),
        }) | tui::flex,
    });

    return tui::vbox({
               header,
               tui::separator(),
               body | tui::flex,
           }) |
           tui::border | tui::flex;
  });

  run("TABLES");
  screen.Loop(renderer);
  return 0;
}
