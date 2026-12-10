import std;
import kravidb;

#include <ftxui/component/app.hpp>
#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/dom/table.hpp>
#include <ftxui/screen/color.hpp>

namespace {

namespace tui = ftxui;

constexpr std::size_t rows_prefix = 5;
constexpr std::uint32_t max_port = 65535;
constexpr std::uint16_t default_port = 5433;
constexpr int controls_width = 36;
constexpr int debug_height = 10;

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
  table.SelectRow(0).Decorate(tui::bgcolor(tui::Color::Blue));
  return table.Render() | tui::flex;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] auto field_panel(std::string_view label, std::string_view value, bool active)
    -> tui::Element {
  auto title = tui::text(std::string{label} + (active ? "  [activo]" : "  [Tab]")) |
               (active ? tui::color(tui::Color::Cyan) : tui::color(tui::Color::GrayDark)) |
               tui::bold;
  auto content = tui::paragraph(value.empty() ? " " : std::string{value}) |
                 tui::color(active ? tui::Color::Yellow : tui::Color::White) | tui::frame;
  auto panel = tui::vbox({title, content}) | tui::borderRounded;
  return active ? panel | tui::color(tui::Color::Cyan) : panel | tui::color(tui::Color::GrayDark);
}

}  // namespace

auto main(int argc, char** argv) -> int {
  const std::string host = argc > 1 ? std::string{argument(argv, 1)} : "127.0.0.1";
  const std::uint16_t port = argc > 2 ? parse_port(argument(argv, 2)) : default_port;

  kravidb::network::ClientSession session{host, port};
  auto screen = tui::ScreenInteractive::Fullscreen();

  std::string sql = "SELECT * FROM estudiantes;";
  std::string table_name = "estudiantes";
  bool sql_active = true;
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

  auto renderer = tui::Renderer([&] {
    const auto status_color = parsed.error ? tui::Color::Red : tui::Color::Green;
    auto header = tui::hbox({
        tui::text(" kravidb ") | tui::bold | tui::color(tui::Color::White) |
            tui::bgcolor(tui::Color::Blue),
        tui::text("  SELECT en disco ") | tui::bold | tui::color(tui::Color::Cyan),
        tui::filler(),
        tui::text(status) | tui::bold | tui::color(status_color),
    });

    auto keys = tui::hbox({
        tui::text("Enter ejecutar") | tui::color(tui::Color::Green),
        tui::text("  Tab campo") | tui::color(tui::Color::Yellow),
        tui::text("  F1 ayuda  F2 tablas  F3 describir  F4 datos  F5 ping") |
            tui::color(tui::Color::Yellow),
        tui::text("  F7 crudo  F8 estado  F6 salir") | tui::color(tui::Color::Red),
    });

    auto controls = tui::vbox({
        tui::text(" CONSULTA ") | tui::bold | tui::color(tui::Color::Magenta),
        field_panel("SQL", sql, sql_active),
        field_panel("TABLA", table_name, !sql_active),
        tui::separator(),
        tui::text(" Tab: cambia de campo · Enter: ejecuta SQL") | tui::color(tui::Color::GrayDark),
        tui::text(" F3/F4 usan el campo TABLA") | tui::color(tui::Color::GrayDark),
    });

    auto debug = tui::vbox({
        tui::hbox({
            tui::text(" [F7] protocolo crudo ") |
                (show_raw ? tui::color(tui::Color::Green) : tui::color(tui::Color::GrayDark)),
            tui::text(show_raw ? "ON" : "OFF") |
                (show_raw ? tui::color(tui::Color::Green) : tui::color(tui::Color::GrayDark)),
        }),
        show_raw ? (tui::paragraph(raw.empty() ? "(sin respuesta)" : raw) | tui::frame |
                    tui::size(tui::HEIGHT, tui::LESS_THAN, debug_height) |
                    tui::color(tui::Color::GrayLight))
                 : tui::text(""),
        tui::hbox({
            tui::text(" [F8] estado de sesión ") |
                (show_state ? tui::color(tui::Color::Green) : tui::color(tui::Color::GrayDark)),
            tui::text(show_state ? "ON" : "OFF") |
                (show_state ? tui::color(tui::Color::Green) : tui::color(tui::Color::GrayDark)),
        }),
        show_state
            ? (tui::vbox({
                   tui::text("host: " + host + ":" + std::to_string(port)) |
                       tui::color(tui::Color::BlueLight),
                   tui::text("conectado: " + std::string{session.connected() ? "si" : "no"}) |
                       tui::color(tui::Color::BlueLight),
                   tui::text("tabla: " + table_name) | tui::color(tui::Color::BlueLight),
                   tui::text("status: " + status) | tui::color(status_color),
               }) |
               tui::borderRounded | tui::color(tui::Color::Blue))
            : tui::text(""),
    });

    auto body = tui::hbox({
        controls | tui::size(tui::WIDTH, tui::EQUAL, controls_width),
        tui::separator() | tui::color(tui::Color::GrayDark),
        tui::vbox({
            tui::text(" RESULTADO ") | tui::bold | tui::color(tui::Color::Cyan),
            result_table(parsed) | tui::flex,
            tui::separator(),
            debug,
        }) | tui::flex,
    });

    return tui::vbox({
               header,
               tui::separator(),
               body | tui::flex,
               tui::separator(),
               keys,
           }) |
           tui::borderRounded | tui::color(tui::Color::Cyan) | tui::flex;
  });

  auto handler = [&](tui::Event event) -> bool {
    if (event == tui::Event::F1) {
      run("HELP");
      return true;
    }
    if (event == tui::Event::F2) {
      run("TABLES");
      return true;
    }
    if (event == tui::Event::F3) {
      run("DESCRIBE " + table_name);
      return true;
    }
    if (event == tui::Event::F4) {
      run("DATA " + table_name + " 20");
      return true;
    }
    if (event == tui::Event::F5) {
      run("PING");
      return true;
    }
    if (event == tui::Event::F6) {
      screen.Exit();
      return true;
    }
    if (event == tui::Event::F7) {
      show_raw = !show_raw;
      return true;
    }
    if (event == tui::Event::F8) {
      show_state = !show_state;
      return true;
    }
    if (event == tui::Event::Tab) {
      sql_active = !sql_active;
      return true;
    }
    if (event == tui::Event::Return) {
      execute_sql();
      return true;
    }
    if (event == tui::Event::Backspace) {
      auto& field = sql_active ? sql : table_name;
      if (!field.empty()) {
        field.pop_back();
      }
      return true;
    }
    if (event == tui::Event::Escape) {
      (sql_active ? sql : table_name).clear();
      return true;
    }
    if (event.is_character()) {
      (sql_active ? sql : table_name) += event.character();
      return true;
    }
    return false;
  };

  auto component = tui::CatchEvent(renderer, handler);

  run("TABLES");
  screen.Loop(component);
  return 0;
}
