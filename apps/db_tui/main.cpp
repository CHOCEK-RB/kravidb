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
constexpr int controls_width = 44;
constexpr int sql_min_height = 3;
constexpr int tables_max_rows = 7;
constexpr int debug_height = 9;
constexpr int ast_drawer_height = 12;
constexpr int key_label_width = 12;
constexpr int parser_stack_width = 30;
constexpr std::size_t parser_table_rows = 14;
constexpr std::size_t parser_trace_rows = 9;
constexpr int parser_col_nt = 16;
constexpr int parser_col_term = 14;
constexpr int parser_col_prod = 6;
constexpr int parser_step_col = 4;
constexpr int parser_action_col = 8;
constexpr std::size_t result_page_rows = 16;
constexpr std::size_t result_drawer_rows = 10;
constexpr std::size_t max_history_entries = 100;
constexpr std::size_t preset_count = 4;

struct Rgb {
  std::uint8_t r;
  std::uint8_t g;
  std::uint8_t b;
};

constexpr Rgb rgb_accent{.r = 56, .g = 189, .b = 248};
constexpr Rgb rgb_accent_soft{.r = 129, .g = 140, .b = 248};
constexpr Rgb rgb_text_primary{.r = 226, .g = 232, .b = 240};
constexpr Rgb rgb_text_muted{.r = 148, .g = 163, .b = 184};
constexpr Rgb rgb_border_muted{.r = 71, .g = 85, .b = 105};
constexpr Rgb rgb_ok{.r = 52, .g = 211, .b = 153};
constexpr Rgb rgb_error{.r = 248, .g = 113, .b = 113};
constexpr Rgb rgb_warn{.r = 251, .g = 191, .b = 36};
constexpr Rgb rgb_ink_dark{.r = 15, .g = 23, .b = 42};
constexpr Rgb rgb_surface{.r = 30, .g = 41, .b = 59};
constexpr Rgb rgb_surface_alt{.r = 20, .g = 27, .b = 38};
constexpr Rgb rgb_row_selected{.r = 30, .g = 58, .b = 95};

enum class FocusArea : std::uint8_t { sql, tables, results };

struct TableEntry {
  std::string name;
  std::vector<std::string> columns;
};

struct ParsedResponse {
  bool error{false};
  std::string status;
  std::string text;
  std::string header;
  std::vector<std::vector<std::string>> rows;
};

struct ParserTraceState {
  std::string sql;
  std::vector<kravidb::sql::Token> tokens;
  std::vector<kravidb::sql::ll1::TraceStep> steps;
  kravidb::sql::ll1::ParseTable table;
  std::string error;
  std::size_t current_step{0};
  bool show_all_rows{false};
};

struct UiState {
  std::string endpoint;
  bool connected{false};
  bool parser_mode{false};
  FocusArea focus{FocusArea::sql};
  std::string sql{"SELECT * FROM estudiantes;"};
  int cursor_position{0};
  std::string table_name{"estudiantes"};
  std::vector<TableEntry> tables;
  std::size_t selected_table{0};
  std::vector<std::string> history;
  std::optional<std::size_t> history_index;
  std::string draft_sql;
  std::size_t preset_index{0};
  std::string status;
  std::string raw;
  ParsedResponse parsed;
  std::optional<double> last_latency_ms;
  std::size_t selected_row{0};
  std::size_t scroll_row{0};
  std::size_t scroll_col{0};
  bool show_raw{false};
  bool show_state{false};
  bool show_ast{false};
  bool ast_error{false};
  std::string ast_text;
  ParserTraceState parser;
};

[[nodiscard]] auto to_color(Rgb rgb) -> tui::Color {
  return tui::Color::RGB(rgb.r, rgb.g, rgb.b);
}

[[nodiscard]] auto argument(char** argv, int index) -> std::string_view {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  return std::string_view{argv[index]};
}

[[nodiscard]] auto parse_port(std::string_view text) -> std::uint16_t {
  std::uint32_t value{0};
  const auto result = std::from_chars(text.begin(), text.end(), value);
  if (static_cast<int>(result.ec) != 0 || result.ptr != text.end() || value > max_port) {
    return 0;
  }
  return static_cast<std::uint16_t>(value);
}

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

[[nodiscard]] auto trim(std::string_view text) -> std::string_view {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
    text.remove_suffix(1);
  }
  return text;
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

auto sync_tables_from_response(UiState& state) -> void {
  if (state.parsed.error || state.parsed.header != "tabla|relation|columnas") {
    return;
  }
  std::vector<TableEntry> discovered;
  discovered.reserve(state.parsed.rows.size());
  for (const auto& row : state.parsed.rows) {
    if (row.empty() || row.at(0).empty()) {
      continue;
    }
    TableEntry entry{.name = row.at(0), .columns = {}};
    if (row.size() > 2 && !row.at(2).empty()) {
      for (const auto& col : split(row.at(2), ',')) {
        const auto cleaned = trim(col);
        if (!cleaned.empty()) {
          entry.columns.emplace_back(cleaned);
        }
      }
    }
    discovered.push_back(std::move(entry));
  }
  state.tables = std::move(discovered);
  if (state.tables.empty()) {
    state.selected_table = 0;
    return;
  }
  for (std::size_t index = 0; index < state.tables.size(); ++index) {
    if (state.tables.at(index).name == state.table_name) {
      state.selected_table = index;
      return;
    }
  }
  state.selected_table = 0;
  state.table_name = state.tables.front().name;
}

[[nodiscard]] auto next_focus(FocusArea current, bool reverse) -> FocusArea {
  if (reverse) {
    if (current == FocusArea::sql) {
      return FocusArea::results;
    }
    if (current == FocusArea::tables) {
      return FocusArea::sql;
    }
    return FocusArea::tables;
  }
  if (current == FocusArea::sql) {
    return FocusArea::tables;
  }
  if (current == FocusArea::tables) {
    return FocusArea::results;
  }
  return FocusArea::sql;
}

[[nodiscard]] auto focus_label(FocusArea focus) -> std::string_view {
  if (focus == FocusArea::sql) {
    return "SQL";
  }
  if (focus == FocusArea::tables) {
    return "TABLAS";
  }
  return "RESULTADO";
}

[[nodiscard]] auto visible_result_rows(const UiState& state) -> std::size_t {
  const bool drawer_open = state.show_raw || state.show_state || state.show_ast;
  return drawer_open ? result_drawer_rows : result_page_rows;
}

[[nodiscard]] auto active_table_columns(const UiState& state) -> std::vector<std::string> {
  for (const auto& entry : state.tables) {
    if (entry.name == state.table_name) {
      return entry.columns;
    }
  }
  return {};
}

[[nodiscard]] auto build_preset_sql(const UiState& state, std::size_t preset) -> std::string {
  const std::string target = state.table_name.empty() ? "estudiantes" : state.table_name;
  const auto cols = active_table_columns(state);
  const std::string first_col = cols.empty() ? "id" : cols.front();
  const std::string projection = cols.size() >= 2 ? cols.at(0) + ", " + cols.at(1) : first_col;

  switch (preset % preset_count) {
    case 0:
      return "SELECT * FROM " + target + ";";
    case 1:
      return "SELECT " + projection + " FROM " + target + ";";
    case 2:
      return "SELECT * FROM " + target + " WHERE " + first_col + " > 0;";
    default:
      return "SELECT * FROM " + target + " WHERE " + first_col + " = 1;";
  }
}

auto push_history(UiState& state, const std::string& command) -> void {
  const auto cleaned = trim(command);
  if (cleaned.empty()) {
    return;
  }
  if (!state.history.empty() && state.history.back() == cleaned) {
    return;
  }
  state.history.emplace_back(cleaned);
  if (state.history.size() > max_history_entries) {
    state.history.erase(state.history.begin());
  }
}

auto step_history(UiState& state, bool older) -> void {
  if (state.history.empty()) {
    return;
  }
  if (older) {
    if (!state.history_index.has_value()) {
      state.draft_sql = state.sql;
      state.history_index = state.history.size() - 1;
    } else if (*state.history_index > 0) {
      --(*state.history_index);
    }
    state.sql = state.history.at(*state.history_index);
    state.cursor_position = static_cast<int>(state.sql.size());
    return;
  }
  if (!state.history_index.has_value()) {
    return;
  }
  if (*state.history_index + 1 < state.history.size()) {
    ++(*state.history_index);
    state.sql = state.history.at(*state.history_index);
  } else {
    state.history_index.reset();
    state.sql = state.draft_sql;
  }
  state.cursor_position = static_cast<int>(state.sql.size());
}

[[nodiscard]] auto is_numeric_value(std::string_view text) -> bool {
  if (text.empty()) {
    return false;
  }
  std::size_t start = 0;
  if (text.front() == '-' || text.front() == '+') {
    if (text.size() == 1) {
      return false;
    }
    start = 1;
  }
  bool has_dot = false;
  for (std::size_t index = start; index < text.size(); ++index) {
    const auto byte = static_cast<unsigned char>(text.at(index));
    if (byte == '.') {
      if (has_dot) {
        return false;
      }
      has_dot = true;
      continue;
    }
    if (std::isdigit(byte) == 0) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] auto badge(std::string_view label, Rgb foreground, Rgb background) -> tui::Element {
  return tui::text(" " + std::string{label} + " ") | tui::bold | tui::color(to_color(foreground)) |
         tui::bgcolor(to_color(background));
}

[[nodiscard]] auto pad_horizontal(tui::Element element) -> tui::Element {
  return tui::hbox({tui::text(" "), std::move(element) | tui::flex, tui::text(" ")});
}

[[nodiscard]] auto multiline_text(std::string_view content, Rgb color) -> tui::Element {
  tui::Elements lines;
  for (const auto& line : split(content, '\n')) {
    lines.push_back(tui::paragraph(line.empty() ? " " : line) | tui::color(to_color(color)));
  }
  return tui::vbox(std::move(lines));
}

[[nodiscard]] auto format_latency(std::optional<double> latency_ms) -> std::string {
  if (!latency_ms.has_value()) {
    return "-";
  }
  return std::format("{:.1f} ms", *latency_ms);
}

[[nodiscard]] auto build_result_table(const UiState& state,
                                      const std::vector<std::string>& header_cols) -> tui::Element {
  const std::size_t total_cols = header_cols.size();
  const std::size_t col_start = total_cols == 0 ? 0 : std::min(state.scroll_col, total_cols - 1);
  const std::size_t visible_cols = total_cols - col_start;

  const std::size_t total_rows = state.parsed.rows.size();
  const std::size_t page_size = visible_result_rows(state);
  const std::size_t row_start = total_rows == 0 ? 0 : std::min(state.scroll_row, total_rows - 1);
  const std::size_t row_end = std::min(total_rows, row_start + page_size);

  std::vector<std::vector<std::string>> cells;
  cells.reserve((row_end - row_start) + 1);

  std::vector<std::string> padded_header;
  padded_header.reserve(visible_cols + 1);
  padded_header.emplace_back(" # ");
  for (std::size_t col = col_start; col < total_cols; ++col) {
    padded_header.push_back(" " + header_cols.at(col) + " ");
  }
  cells.push_back(std::move(padded_header));

  std::vector<bool> numeric_column(visible_cols, row_end > row_start);
  for (std::size_t row_idx = row_start; row_idx < row_end; ++row_idx) {
    const auto& row = state.parsed.rows.at(row_idx);
    std::vector<std::string> padded_row;
    padded_row.reserve(visible_cols + 1);
    const bool is_selected = row_idx == state.selected_row;
    padded_row.push_back(std::format("{}{} ", is_selected ? "▸" : " ", row_idx + 1));
    for (std::size_t offset = 0; offset < visible_cols; ++offset) {
      const std::size_t col = col_start + offset;
      const std::string value = col < row.size() ? row.at(col) : "";
      if (!is_numeric_value(value)) {
        numeric_column.at(offset) = false;
      }
      padded_row.push_back(" " + value + " ");
    }
    cells.push_back(std::move(padded_row));
  }

  tui::Table table{cells};
  table.SelectAll().Border(tui::LIGHT);
  table.SelectAll().SeparatorVertical(tui::LIGHT);
  table.SelectAll().DecorateCells(tui::color(to_color(rgb_text_primary)));
  table.SelectAll().Decorate(tui::color(to_color(rgb_border_muted)));

  auto header_sel = table.SelectRow(0);
  header_sel.DecorateCells(tui::bold);
  header_sel.DecorateCells(tui::color(to_color(rgb_accent)));
  header_sel.DecorateCells(tui::bgcolor(to_color(rgb_surface)));
  header_sel.BorderBottom(tui::LIGHT);

  table.SelectColumn(0).DecorateCells(tui::align_right);
  table.SelectColumn(0).DecorateCells(tui::color(to_color(rgb_text_muted)));

  for (std::size_t row_idx = row_start; row_idx < row_end; ++row_idx) {
    const int table_row = static_cast<int>((row_idx - row_start) + 1);
    if (row_idx == state.selected_row) {
      auto selected_sel = table.SelectRow(table_row);
      selected_sel.DecorateCells(tui::bgcolor(to_color(rgb_row_selected)));
      if (state.focus == FocusArea::results) {
        selected_sel.DecorateCells(tui::bold);
        selected_sel.DecorateCells(tui::color(to_color(rgb_accent)));
      }
    } else if (table_row % 2 == 0) {
      table.SelectRow(table_row).DecorateCells(tui::bgcolor(to_color(rgb_surface_alt)));
    }
  }
  for (std::size_t offset = 0; offset < visible_cols; ++offset) {
    if (numeric_column.at(offset)) {
      table.SelectColumn(static_cast<int>(offset + 1)).DecorateCells(tui::align_right);
    }
  }

  return pad_horizontal(table.Render() | tui::frame) | tui::flex;
}

[[nodiscard]] auto result_body(const UiState& state) -> tui::Element {
  const auto& parsed = state.parsed;
  if (parsed.error) {
    auto card = tui::vbox({
                    tui::hbox({
                        badge("ERROR", rgb_ink_dark, rgb_error),
                        tui::text(" "),
                        tui::text(parsed.status) | tui::bold | tui::color(to_color(rgb_error)),
                    }),
                    tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
                    multiline_text(parsed.text.empty() ? "Error desconocido" : parsed.text,
                                   rgb_text_primary),
                }) |
                tui::borderRounded | tui::color(to_color(rgb_error));
    return tui::vbox({pad_horizontal(std::move(card)), tui::filler()}) | tui::flex;
  }

  if (parsed.header.empty()) {
    if (parsed.text.empty()) {
      return tui::vbox({
                 tui::filler(),
                 tui::text("Sin resultados") | tui::color(to_color(rgb_text_muted)) | tui::center,
                 tui::filler(),
             }) |
             tui::flex;
    }
    return pad_horizontal(multiline_text(parsed.text, rgb_text_primary)) | tui::frame | tui::flex;
  }

  return build_result_table(state, split(parsed.header, '|'));
}

[[nodiscard]] auto build_sql_panel(const UiState& state, tui::Element input_element)
    -> tui::Element {
  const bool active = state.focus == FocusArea::sql;
  const Rgb border_rgb = active ? rgb_accent : rgb_border_muted;
  const std::string hist_badge =
      state.history_index.has_value()
          ? std::format("H {}/{}", *state.history_index + 1, state.history.size())
          : std::format("{} hist", state.history.size());

  auto title_row = tui::hbox({
      tui::text(" SQL ") | tui::bold | tui::color(to_color(active ? rgb_accent : rgb_text_muted)),
      tui::text(hist_badge) | tui::color(to_color(rgb_text_muted)),
      tui::filler(),
      active ? badge("ACTIVO", rgb_ink_dark, rgb_accent)
             : tui::text("Tab ") | tui::color(to_color(rgb_border_muted)),
  });

  auto body = pad_horizontal(std::move(input_element)) | tui::frame |
              tui::size(tui::HEIGHT, tui::GREATER_THAN, sql_min_height);

  return tui::vbox({
             std::move(title_row),
             tui::separatorLight() | tui::color(to_color(border_rgb)),
             std::move(body),
         }) |
         tui::borderRounded | tui::color(to_color(border_rgb));
}

[[nodiscard]] auto build_table_entry_row(const TableEntry& entry, bool selected, bool panel_active)
    -> tui::Element {
  const std::string cols_hint = std::format("{}c", entry.columns.size());
  auto row = tui::hbox({
      tui::text(selected ? "▸ " : "  ") |
          tui::color(to_color(selected ? rgb_accent : rgb_text_muted)),
      tui::text(entry.name) | (selected ? tui::bold : tui::nothing) |
          tui::color(to_color(selected ? rgb_warn : rgb_text_primary)),
      tui::filler(),
      tui::text(cols_hint + " ") | tui::color(to_color(rgb_text_muted)),
  });
  if (selected) {
    row = std::move(row) | tui::bgcolor(to_color(panel_active ? rgb_row_selected : rgb_surface));
  }
  return row;
}

[[nodiscard]] auto build_tables_panel(const UiState& state) -> tui::Element {
  const bool active = state.focus == FocusArea::tables;
  const Rgb border_rgb = active ? rgb_accent : rgb_border_muted;

  auto title_row = tui::hbox({
      tui::text(" TABLAS ") | tui::bold |
          tui::color(to_color(active ? rgb_accent : rgb_text_muted)),
      tui::text(std::format("({})", state.tables.size())) | tui::color(to_color(rgb_text_muted)),
      tui::filler(),
      active ? badge("ACTIVO", rgb_ink_dark, rgb_accent)
             : tui::text("Tab ") | tui::color(to_color(rgb_border_muted)),
  });

  tui::Elements rows;
  if (state.tables.empty()) {
    rows.push_back(tui::text(" (sin tablas · F2 refresca)") | tui::color(to_color(rgb_text_muted)));
  } else {
    const auto max_visible = static_cast<std::size_t>(tables_max_rows);
    const std::size_t start =
        state.selected_table >= max_visible ? (state.selected_table - max_visible + 1) : 0;
    const std::size_t end = std::min(state.tables.size(), start + max_visible);
    for (std::size_t index = start; index < end; ++index) {
      rows.push_back(
          build_table_entry_row(state.tables.at(index), index == state.selected_table, active));
    }
  }

  return tui::vbox({
             std::move(title_row),
             tui::separatorLight() | tui::color(to_color(border_rgb)),
             tui::vbox(std::move(rows)),
         }) |
         tui::borderRounded | tui::color(to_color(border_rgb));
}

struct KeyCap {
  std::string_view key;
  std::string_view label;
  Rgb accent;
  bool active{false};
};

[[nodiscard]] auto key_chip(const KeyCap& cap) -> tui::Element {
  const Rgb key_fg = cap.active ? rgb_ink_dark : cap.accent;
  const Rgb key_bg = cap.active ? cap.accent : rgb_surface;
  const Rgb label_fg = cap.active ? cap.accent : rgb_text_muted;
  return tui::hbox({
      badge(cap.key, key_fg, key_bg),
      tui::text(" " + std::string{cap.label} + "  ") | tui::color(to_color(label_fg)),
  });
}

[[nodiscard]] auto shortcut_row(std::string_view key, std::string_view desc) -> tui::Element {
  return tui::hbox({
      tui::text(key) | tui::bold | tui::color(to_color(rgb_accent_soft)) |
          tui::size(tui::WIDTH, tui::EQUAL, key_label_width),
      tui::text(desc) | tui::color(to_color(rgb_text_muted)),
  });
}

[[nodiscard]] auto state_row(std::string_view key, std::string_view value, Rgb value_color)
    -> tui::Element {
  return tui::hbox({
      tui::text(key) | tui::color(to_color(rgb_text_muted)) |
          tui::size(tui::WIDTH, tui::EQUAL, key_label_width),
      tui::text(value) | tui::bold | tui::color(to_color(value_color)),
  });
}

[[nodiscard]] auto result_meta_label(const UiState& state) -> std::string {
  if (!state.parsed.header.empty()) {
    const std::size_t col_count = split(state.parsed.header, '|').size();
    const std::size_t row_count = state.parsed.rows.size();
    if (row_count == 0) {
      return std::format("{} cols · 0 filas", col_count);
    }
    if (state.scroll_col > 0) {
      return std::format("fila {}/{} · col {}/{}", state.selected_row + 1, row_count,
                         state.scroll_col + 1, col_count);
    }
    return std::format("fila {}/{} · {} cols", state.selected_row + 1, row_count, col_count);
  }
  return state.parsed.error ? "error" : "texto";
}

[[nodiscard]] auto build_header(const UiState& state) -> tui::Element {
  const Rgb status_rgb = state.parsed.error ? rgb_error : rgb_ok;
  const Rgb conn_rgb = state.connected ? rgb_ok : rgb_error;
  return tui::hbox({
             badge("KRAVIDB", rgb_ink_dark, rgb_accent),
             tui::text("  SELECT en disco  ") | tui::bold | tui::color(to_color(rgb_text_primary)),
             tui::text(state.connected ? "● " : "○ ") | tui::color(to_color(conn_rgb)),
             tui::text(state.endpoint) | tui::color(to_color(rgb_text_muted)),
             tui::filler(),
             badge(format_latency(state.last_latency_ms), rgb_accent, rgb_surface_alt),
             tui::text(" "),
             badge(state.status, status_rgb, rgb_surface),
         }) |
         tui::bgcolor(to_color(rgb_ink_dark));
}

[[nodiscard]] auto build_controls(const UiState& state, tui::Element input_element)
    -> tui::Element {
  auto controls_header = tui::hbox({
      tui::text(" EXPLORADOR ") | tui::bold | tui::color(to_color(rgb_accent_soft)),
      tui::filler(),
      tui::text(focus_label(state.focus)) | tui::color(to_color(rgb_text_muted)),
      tui::text(" "),
  });

  auto hints_card = tui::vbox({
                        tui::text(" ATAJOS ") | tui::bold | tui::color(to_color(rgb_text_muted)),
                        tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
                        pad_horizontal(tui::vbox({
                            shortcut_row("Tab", "SQL / Tablas / Res"),
                            shortcut_row("↑ / ↓", "Historial o navegar"),
                            shortcut_row("Enter", "Ejecutar / SELECT *"),
                            shortcut_row("d / v", "Describir / Datos"),
                            shortcut_row("F10 / F9", "Preset / Reconectar"),
                        })),
                    }) |
                    tui::borderRounded | tui::color(to_color(rgb_border_muted));

  return tui::vbox({
             std::move(controls_header),
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             build_sql_panel(state, std::move(input_element)),
             build_tables_panel(state),
             tui::filler(),
             std::move(hints_card),
         }) |
         tui::borderRounded | tui::color(to_color(rgb_border_muted)) |
         tui::size(tui::WIDTH, tui::EQUAL, controls_width);
}

[[nodiscard]] auto build_result_panel(const UiState& state) -> tui::Element {
  const bool active = state.focus == FocusArea::results;
  const Rgb border_rgb = active ? rgb_accent : rgb_border_muted;
  const std::string meta = result_meta_label(state);
  auto result_header = tui::hbox({
      tui::text(" RESULTADO ") | tui::bold | tui::color(to_color(rgb_accent)),
      active ? badge("NAVEGAR ↑↓←→", rgb_ink_dark, rgb_accent) : tui::text(""),
      tui::filler(),
      badge(meta, state.parsed.error ? rgb_error : rgb_text_muted, rgb_surface),
      tui::text(" "),
  });

  return tui::vbox({
             std::move(result_header),
             tui::separatorLight() | tui::color(to_color(border_rgb)),
             result_body(state),
         }) |
         tui::borderRounded | tui::color(to_color(border_rgb)) | tui::flex;
}

[[nodiscard]] auto ast_prefix_end(std::string_view line) -> std::size_t {
  std::size_t pos = 0;
  while (pos < line.size()) {
    const auto byte = static_cast<unsigned char>(line.at(pos));
    if (byte == ' ') {
      ++pos;
      continue;
    }
    if (line.substr(pos).starts_with("│") || line.substr(pos).starts_with("├") ||
        line.substr(pos).starts_with("└") || line.substr(pos).starts_with("─")) {
      constexpr std::size_t utf8_box_bytes = 3;
      pos += utf8_box_bytes;
      continue;
    }
    break;
  }
  return pos;
}

[[nodiscard]] auto render_ast_line(std::string_view line) -> tui::Element {
  const std::size_t split_at = ast_prefix_end(line);
  const std::string_view branch = line.substr(0, split_at);
  const std::string_view body = line.substr(split_at);

  tui::Elements parts;
  if (!branch.empty()) {
    parts.push_back(tui::text(branch) | tui::color(to_color(rgb_border_muted)));
  }

  const bool is_heading =
      body.starts_with("SelectStmt") || body == "Targets" || body.starts_with("Where");
  const auto colon_pos = body.find(" : ");
  if (colon_pos != std::string_view::npos) {
    const std::string_view head = body.substr(0, colon_pos);
    const std::string_view tail = body.substr(colon_pos);
    const auto paren_pos = tail.find(" (#");
    parts.push_back(tui::text(head) | (is_heading ? tui::bold : tui::nothing) |
                    tui::color(to_color(is_heading ? rgb_accent : rgb_text_primary)));
    if (paren_pos != std::string_view::npos) {
      parts.push_back(tui::text(tail.substr(0, paren_pos)) | tui::color(to_color(rgb_accent_soft)));
      parts.push_back(tui::text(tail.substr(paren_pos)) | tui::color(to_color(rgb_warn)));
    } else {
      parts.push_back(tui::text(tail) | tui::color(to_color(rgb_accent_soft)));
    }
  } else {
    parts.push_back(tui::text(body) | (is_heading ? tui::bold : tui::nothing) |
                    tui::color(to_color(is_heading ? rgb_accent : rgb_text_primary)));
  }
  return tui::hbox(std::move(parts));
}

[[nodiscard]] auto build_ast_drawer(const UiState& state) -> tui::Element {
  tui::Elements lines;
  if (state.ast_text.empty()) {
    lines.push_back(tui::text("(ejecuta un SELECT para ver su AST)") |
                    tui::color(to_color(rgb_text_muted)));
  } else if (state.ast_error) {
    lines.push_back(multiline_text(state.ast_text, rgb_error));
  } else {
    for (const auto& line : split(state.ast_text, '\n')) {
      if (!line.empty()) {
        lines.push_back(render_ast_line(line));
      }
    }
  }

  const Rgb title_rgb = state.ast_error ? rgb_error : rgb_accent;
  return tui::vbox({
             tui::hbox({
                 tui::text(" ÁRBOL AST [F12] ") | tui::bold | tui::color(to_color(title_rgb)),
                 tui::filler(),
                 tui::text("Ctrl+E ") | tui::color(to_color(rgb_text_muted)),
             }),
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             pad_horizontal(tui::vbox(std::move(lines))) | tui::frame |
                 tui::size(tui::HEIGHT, tui::LESS_THAN, ast_drawer_height),
         }) |
         tui::borderRounded | tui::color(to_color(state.ast_error ? rgb_error : rgb_accent)) |
         tui::flex;
}

[[nodiscard]] auto build_drawers(const UiState& state) -> tui::Element {
  const Rgb status_rgb = state.parsed.error ? rgb_error : rgb_ok;
  const Rgb conn_rgb = state.connected ? rgb_ok : rgb_error;
  tui::Elements drawers;

  if (state.show_ast) {
    drawers.push_back(build_ast_drawer(state));
  }

  if (state.show_raw) {
    const std::string_view raw_text =
        state.raw.empty() ? std::string_view{"(sin respuesta)"} : std::string_view{state.raw};
    drawers.push_back(
        tui::vbox({
            tui::text(" PROTOCOLO CRUDO [F7] ") | tui::bold | tui::color(to_color(rgb_ok)),
            tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
            pad_horizontal(multiline_text(raw_text, rgb_text_muted)) | tui::frame |
                tui::size(tui::HEIGHT, tui::LESS_THAN, debug_height),
        }) |
        tui::borderRounded | tui::color(to_color(rgb_border_muted)) | tui::flex);
  }

  if (state.show_state) {
    const std::string_view table_label =
        state.table_name.empty() ? std::string_view{"-"} : std::string_view{state.table_name};
    const std::string latency = format_latency(state.last_latency_ms);
    drawers.push_back(
        tui::vbox({
            tui::text(" ESTADO DE SESIÓN [F8] ") | tui::bold |
                tui::color(to_color(rgb_accent_soft)),
            tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
            pad_horizontal(tui::vbox({
                state_row("Host", state.endpoint, rgb_text_primary),
                state_row("Conexión", state.connected ? "conectado" : "desconectado", conn_rgb),
                state_row("Tabla", table_label, rgb_warn),
                state_row("Latencia", latency, rgb_accent),
                state_row("Estado", state.status, status_rgb),
            })),
        }) |
        tui::borderRounded | tui::color(to_color(rgb_border_muted)) | tui::flex);
  }

  return tui::hbox(std::move(drawers));
}

[[nodiscard]] auto nonterminal_name(kravidb::sql::ll1::Nonterminal nonterminal)
    -> std::string_view {
  using kravidb::sql::ll1::Nonterminal;
  switch (nonterminal) {
    case Nonterminal::statement:
      return "statement";
    case Nonterminal::targets:
      return "targets";
    case Nonterminal::target:
      return "target";
    case Nonterminal::targets_tail:
      return "targets_tail";
    case Nonterminal::table:
      return "table";
    case Nonterminal::where_opt:
      return "where_opt";
    case Nonterminal::expr:
      return "expr";
    case Nonterminal::or_tail:
      return "or_tail";
    case Nonterminal::and_expr:
      return "and_expr";
    case Nonterminal::and_tail:
      return "and_tail";
    case Nonterminal::predicate:
      return "predicate";
    case Nonterminal::predicate_tail:
      return "predicate_tail";
    case Nonterminal::primary:
      return "primary";
    case Nonterminal::comparison:
      return "comparison";
    case Nonterminal::not_opt:
      return "not_opt";
    case Nonterminal::literal:
      return "literal";
    case Nonterminal::semicolon_opt:
      return "semicolon_opt";
    case Nonterminal::count:
      return "?";
  }
  return "?";
}

[[nodiscard]] auto nonterminal_color(kravidb::sql::ll1::Nonterminal nonterminal) -> Rgb {
  using kravidb::sql::ll1::Nonterminal;
  switch (nonterminal) {
    case Nonterminal::statement:
      return rgb_error;
    case Nonterminal::targets:
    case Nonterminal::targets_tail:
      return rgb_accent;
    case Nonterminal::target:
    case Nonterminal::table:
      return rgb_warn;
    case Nonterminal::where_opt:
    case Nonterminal::expr:
    case Nonterminal::or_tail:
    case Nonterminal::and_expr:
    case Nonterminal::and_tail:
      return rgb_accent_soft;
    case Nonterminal::predicate:
    case Nonterminal::predicate_tail:
    case Nonterminal::primary:
    case Nonterminal::comparison:
    case Nonterminal::not_opt:
    case Nonterminal::literal:
      return rgb_ok;
    case Nonterminal::semicolon_opt:
    case Nonterminal::count:
      return rgb_text_muted;
  }
  return rgb_text_primary;
}

[[nodiscard]] auto keyword_name(kravidb::sql::Keyword keyword) -> std::string_view {
  using kravidb::sql::Keyword;
  switch (keyword) {
    case Keyword::select:
      return "SELECT";
    case Keyword::from:
      return "FROM";
    case Keyword::where:
      return "WHERE";
    case Keyword::and_:
      return "AND";
    case Keyword::or_:
      return "OR";
    case Keyword::is:
      return "IS";
    case Keyword::not_:
      return "NOT";
    case Keyword::null:
      return "NULL";
    case Keyword::true_:
      return "TRUE";
    case Keyword::false_:
      return "FALSE";
    case Keyword::create:
      return "CREATE";
    case Keyword::table:
      return "TABLE";
    case Keyword::primary:
      return "PRIMARY";
    case Keyword::key:
      return "KEY";
    case Keyword::insert:
      return "INSERT";
    case Keyword::into:
      return "INTO";
    case Keyword::values:
      return "VALUES";
    case Keyword::delete_:
      return "DELETE";
    case Keyword::begin:
      return "BEGIN";
    case Keyword::commit:
      return "COMMIT";
    case Keyword::rollback:
      return "ROLLBACK";
    case Keyword::none:
      return "?";
  }
  return "?";
}

[[nodiscard]] auto terminal_name(kravidb::sql::ll1::Terminal terminal) -> std::string_view {
  using kravidb::sql::TokenKind;
  if (terminal.kind == TokenKind::keyword) {
    return keyword_name(terminal.keyword);
  }
  switch (terminal.kind) {
    case TokenKind::identifier:
      return "identifier";
    case TokenKind::integer_literal:
      return "integer";
    case TokenKind::decimal_literal:
      return "decimal";
    case TokenKind::string_literal:
      return "string";
    case TokenKind::comma:
      return ",";
    case TokenKind::left_paren:
      return "(";
    case TokenKind::right_paren:
      return ")";
    case TokenKind::star:
      return "*";
    case TokenKind::semicolon:
      return ";";
    case TokenKind::equal:
      return "=";
    case TokenKind::not_equal:
      return "!=";
    case TokenKind::less:
      return "<";
    case TokenKind::less_equal:
      return "<=";
    case TokenKind::greater:
      return ">";
    case TokenKind::greater_equal:
      return ">=";
    case TokenKind::end_of_input:
      return "$";
    case TokenKind::keyword:
      return "keyword";
  }
  return "?";
}

[[nodiscard]] auto terminal_color(kravidb::sql::ll1::Terminal terminal) -> Rgb {
  using kravidb::sql::TokenKind;
  if (terminal.kind == TokenKind::keyword) {
    return rgb_accent;
  }
  if (terminal.kind == TokenKind::integer_literal || terminal.kind == TokenKind::decimal_literal ||
      terminal.kind == TokenKind::string_literal) {
    return rgb_warn;
  }
  if (terminal.kind == TokenKind::end_of_input) {
    return rgb_text_muted;
  }
  return rgb_text_primary;
}

[[nodiscard]] auto render_symbol(const kravidb::sql::ll1::Symbol& symbol) -> tui::Element {
  if (const auto* nonterminal = std::get_if<kravidb::sql::ll1::Nonterminal>(&symbol)) {
    return tui::text(nonterminal_name(*nonterminal)) |
           tui::color(to_color(nonterminal_color(*nonterminal)));
  }
  const auto terminal = std::get<kravidb::sql::ll1::Terminal>(symbol);
  return tui::text(terminal_name(terminal)) | tui::color(to_color(terminal_color(terminal)));
}

[[nodiscard]] auto render_production_rhs(const kravidb::sql::ll1::Production& production)
    -> tui::Element {
  if (production.right.empty()) {
    return tui::text("ε") | tui::color(to_color(rgb_text_muted));
  }
  tui::Elements items;
  for (std::size_t index = 0; index < production.right.size(); ++index) {
    if (index != 0) {
      items.push_back(tui::text(" "));
    }
    items.push_back(render_symbol(production.right.at(index)));
  }
  return tui::hbox(std::move(items));
}

auto rebuild_parser_trace(UiState& state) -> void {
  state.parser.sql = state.sql;
  state.parser.tokens.clear();
  state.parser.steps.clear();
  state.parser.error.clear();
  state.parser.current_step = 0;

  if (state.parser.table.empty()) {
    const auto built = kravidb::sql::ll1::build_table(kravidb::sql::ll1::select_grammar());
    if (built) {
      state.parser.table = *built;
    }
  }

  const auto lexed = kravidb::sql::tokenize(state.sql);
  if (!lexed) {
    state.parser.error = std::format("error léxico ({}:{}): {}", lexed.error().position.line,
                                     lexed.error().position.column, lexed.error().message);
    return;
  }
  state.parser.tokens = *lexed;

  const auto parsed = kravidb::sql::parse_select_ll1(
      state.parser.tokens, [&](const kravidb::sql::ll1::TraceStep& step) -> void {
        state.parser.steps.push_back(step);
      });
  if (!parsed) {
    state.parser.error = std::format("error de sintaxis ({}:{}): {}", parsed.error().position.line,
                                     parsed.error().position.column, parsed.error().message);
  }
}

[[nodiscard]] auto parser_action_name(kravidb::sql::ll1::TraceAction action) -> std::string_view {
  using kravidb::sql::ll1::TraceAction;
  switch (action) {
    case TraceAction::expand:
      return "expand";
    case TraceAction::match:
      return "match";
    case TraceAction::accept:
      return "accept";
    case TraceAction::error:
      return "error";
  }
  return "?";
}

[[nodiscard]] auto parser_action_color(kravidb::sql::ll1::TraceAction action) -> Rgb {
  using kravidb::sql::ll1::TraceAction;
  switch (action) {
    case TraceAction::expand:
      return rgb_accent;
    case TraceAction::match:
    case TraceAction::accept:
      return rgb_ok;
    case TraceAction::error:
      return rgb_error;
  }
  return rgb_text_primary;
}

[[nodiscard]] auto build_parser_sql_strip(const ParserTraceState& parser,
                                          const kravidb::sql::ll1::TraceStep* step)
    -> tui::Element {
  tui::Elements token_elems;
  token_elems.push_back(tui::text(" SQL> ") | tui::bold | tui::color(to_color(rgb_accent)));

  if (parser.tokens.empty()) {
    token_elems.push_back(tui::text(parser.sql) | tui::color(to_color(rgb_text_primary)));
  } else {
    const std::size_t active_idx = step != nullptr ? step->token_index : parser.tokens.size();
    for (std::size_t index = 0; index < parser.tokens.size(); ++index) {
      const auto& token = parser.tokens.at(index);
      const std::string label =
          token.kind == kravidb::sql::TokenKind::end_of_input ? "$" : token.text;
      if (index != 0) {
        token_elems.push_back(tui::text(" "));
      }
      auto elem = tui::text(label);
      if (index == active_idx) {
        elem = std::move(elem) | tui::bold | tui::underlined | tui::color(to_color(rgb_accent)) |
               tui::bgcolor(to_color(rgb_row_selected));
      } else if (index < active_idx) {
        elem = std::move(elem) | tui::color(to_color(rgb_text_muted));
      } else {
        elem = std::move(elem) | tui::color(to_color(rgb_text_primary));
      }
      token_elems.push_back(std::move(elem));
    }
  }

  const std::string step_badge =
      parser.steps.empty()
          ? "0 pasos"
          : std::format("Paso {}/{}", parser.current_step + 1, parser.steps.size());

  return tui::hbox({
             tui::hbox(std::move(token_elems)) | tui::flex,
             badge(step_badge, rgb_ink_dark, rgb_accent),
             tui::text(" "),
         }) |
         tui::borderRounded | tui::color(to_color(rgb_border_muted));
}

[[nodiscard]] auto build_parser_stack_panel(const kravidb::sql::ll1::TraceStep* step)
    -> tui::Element {
  tui::Elements rows;
  if (step == nullptr || step->stack.empty()) {
    rows.push_back(tui::text(" (pila vacía)") | tui::color(to_color(rgb_text_muted)));
  } else {
    for (std::size_t reverse = 0; reverse < step->stack.size(); ++reverse) {
      const std::size_t index = (step->stack.size() - 1) - reverse;
      const bool is_top = reverse == 0;
      auto row = tui::hbox({
          tui::text(is_top ? "▸ " : "  ") |
              tui::color(to_color(is_top ? rgb_accent : rgb_text_muted)),
          render_symbol(step->stack.at(index)) | (is_top ? tui::bold : tui::nothing),
          tui::filler(),
      });
      if (is_top) {
        row = std::move(row) | tui::bgcolor(to_color(rgb_row_selected));
      }
      rows.push_back(std::move(row));
    }
  }

  return tui::vbox({
             tui::text(" STACK · top first ") | tui::bold | tui::color(to_color(rgb_accent)),
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             tui::vbox(std::move(rows)) | tui::frame | tui::flex,
         }) |
         tui::borderRounded | tui::color(to_color(rgb_border_muted)) |
         tui::size(tui::WIDTH, tui::EQUAL, parser_stack_width);
}

[[nodiscard]] auto active_nonterminal_for_step(const kravidb::sql::ll1::TraceStep* step)
    -> std::optional<kravidb::sql::ll1::Nonterminal> {
  if (step == nullptr) {
    return std::nullopt;
  }
  if (step->cell.has_value()) {
    return step->cell->first;
  }
  if (!step->stack.empty()) {
    if (const auto* nonterminal =
            std::get_if<kravidb::sql::ll1::Nonterminal>(&step->stack.back())) {
      return *nonterminal;
    }
  }
  return std::nullopt;
}

[[nodiscard]] auto build_parser_table_panel(const ParserTraceState& parser,
                                            const kravidb::sql::ll1::TraceStep* step)
    -> tui::Element {
  const auto grammar = kravidb::sql::ll1::select_grammar();
  const auto active_nt = active_nonterminal_for_step(step);
  const auto active_cell = step != nullptr ? step->cell : std::nullopt;

  struct TableEntryView {
    kravidb::sql::ll1::Cell cell;
    std::size_t prod;
  };
  std::vector<TableEntryView> visible;
  std::size_t active_row_index = 0;
  for (const auto& [cell, prod] : parser.table) {
    if (!parser.show_all_rows && active_nt.has_value() && cell.first != *active_nt) {
      continue;
    }
    if (active_cell.has_value() && cell == *active_cell) {
      active_row_index = visible.size();
    }
    visible.push_back(TableEntryView{.cell = cell, .prod = prod});
  }

  const std::size_t start =
      visible.size() > parser_table_rows && active_row_index >= parser_table_rows / 2
          ? std::min(active_row_index - (parser_table_rows / 2), visible.size() - parser_table_rows)
          : 0;
  const std::size_t end = std::min(visible.size(), start + parser_table_rows);

  std::string cell_summary = "sin expansión";
  if (active_cell.has_value() && step != nullptr && step->production.has_value()) {
    cell_summary = std::format("A={}  a={}  M[A,a]=p{}", nonterminal_name(active_cell->first),
                               terminal_name(active_cell->second), *step->production);
  }

  tui::Elements rows;
  rows.push_back(tui::hbox({
      tui::text("  A") | tui::bold | tui::color(to_color(rgb_text_muted)) |
          tui::size(tui::WIDTH, tui::EQUAL, parser_col_nt),
      tui::text("a") | tui::bold | tui::color(to_color(rgb_text_muted)) |
          tui::size(tui::WIDTH, tui::EQUAL, parser_col_term),
      tui::text("prod") | tui::bold | tui::color(to_color(rgb_text_muted)) |
          tui::size(tui::WIDTH, tui::EQUAL, parser_col_prod),
      tui::text("regla") | tui::bold | tui::color(to_color(rgb_text_muted)) | tui::flex,
  }));
  rows.push_back(tui::separatorLight() | tui::color(to_color(rgb_border_muted)));

  for (std::size_t index = start; index < end; ++index) {
    const auto& item = visible.at(index);
    const bool is_active = active_cell.has_value() && item.cell == *active_cell;
    auto row = tui::hbox({
        tui::text(is_active ? "▸ " : "  ") |
            tui::color(to_color(is_active ? rgb_accent : rgb_text_muted)),
        tui::text(nonterminal_name(item.cell.first)) |
            tui::color(to_color(nonterminal_color(item.cell.first))) |
            tui::size(tui::WIDTH, tui::EQUAL, parser_col_nt - 2),
        tui::text(terminal_name(item.cell.second)) |
            tui::color(to_color(terminal_color(item.cell.second))) |
            tui::size(tui::WIDTH, tui::EQUAL, parser_col_term),
        tui::text(std::format("p{}", item.prod)) | tui::color(to_color(rgb_warn)) |
            tui::size(tui::WIDTH, tui::EQUAL, parser_col_prod),
        render_production_rhs(grammar.subspan(item.prod, 1).front()) | tui::flex,
    });
    if (is_active) {
      row = std::move(row) | tui::bold | tui::bgcolor(to_color(rgb_row_selected));
    }
    rows.push_back(std::move(row));
  }

  const std::string_view mode_hint =
      parser.show_all_rows ? "todas (m: fila A)" : "fila A (m: todas)";
  return tui::vbox({
             tui::hbox({
                 tui::text(" M[A,a] · ") | tui::bold | tui::color(to_color(rgb_accent_soft)),
                 tui::text(mode_hint) | tui::color(to_color(rgb_text_muted)),
                 tui::filler(),
                 tui::text(cell_summary + " ") | tui::bold | tui::color(to_color(rgb_warn)),
             }),
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             tui::vbox(std::move(rows)) | tui::frame | tui::flex,
         }) |
         tui::borderRounded | tui::color(to_color(rgb_border_muted)) | tui::flex;
}

[[nodiscard]] auto render_trace_detail(const ParserTraceState& parser,
                                       const kravidb::sql::ll1::TraceStep& step) -> tui::Element {
  using kravidb::sql::ll1::TraceAction;
  const auto grammar = kravidb::sql::ll1::select_grammar();
  if (step.action == TraceAction::expand && step.production.has_value()) {
    const auto& prod = grammar.subspan(*step.production, 1).front();
    return tui::hbox({
        tui::text(nonterminal_name(prod.left)) | tui::color(to_color(nonterminal_color(prod.left))),
        tui::text(" -> ") | tui::color(to_color(rgb_text_muted)),
        render_production_rhs(prod),
    });
  }
  if (step.action == TraceAction::match && step.token_index < parser.tokens.size()) {
    return tui::text(parser.tokens.at(step.token_index).text) |
           tui::color(to_color(rgb_text_primary));
  }
  if (step.action == TraceAction::accept) {
    return tui::text("SELECT aceptado") | tui::bold | tui::color(to_color(rgb_ok));
  }
  return tui::text(parser.error.empty() ? "error de sintaxis" : parser.error) |
         tui::color(to_color(rgb_error));
}

[[nodiscard]] auto build_parser_trace_panel(const ParserTraceState& parser) -> tui::Element {
  tui::Elements rows;
  if (parser.steps.empty()) {
    const std::string_view message =
        parser.error.empty() ? std::string_view{"(sin traza)"} : std::string_view{parser.error};
    rows.push_back(tui::text(message) |
                   tui::color(to_color(parser.error.empty() ? rgb_text_muted : rgb_error)));
  } else {
    const std::size_t start = parser.current_step >= parser_trace_rows
                                  ? (parser.current_step - parser_trace_rows + 1)
                                  : 0;
    const std::size_t end = std::min(parser.steps.size(), start + parser_trace_rows);
    for (std::size_t index = start; index < end; ++index) {
      const auto& step = parser.steps.at(index);
      const bool selected = index == parser.current_step;
      auto row = tui::hbox({
          tui::text(selected ? "▸" : " ") |
              tui::color(to_color(selected ? rgb_accent : rgb_text_muted)),
          tui::text(std::format("{:>3} ", index + 1)) | tui::color(to_color(rgb_text_muted)) |
              tui::size(tui::WIDTH, tui::EQUAL, parser_step_col),
          tui::text(parser_action_name(step.action)) |
              tui::color(to_color(parser_action_color(step.action))) |
              tui::size(tui::WIDTH, tui::EQUAL, parser_action_col),
          render_trace_detail(parser, step) | tui::flex,
      });
      if (selected) {
        row = std::move(row) | tui::bold | tui::bgcolor(to_color(rgb_row_selected));
      }
      rows.push_back(std::move(row));
    }
  }

  return tui::vbox({
             tui::hbox({
                 tui::text(" TRACE · paso a paso ") | tui::bold | tui::color(to_color(rgb_ok)),
                 tui::filler(),
                 tui::text("↑/↓ o ←/→ navegar · Home/End ") | tui::color(to_color(rgb_text_muted)),
             }),
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             pad_horizontal(tui::vbox(std::move(rows))) | tui::frame |
                 tui::size(tui::HEIGHT, tui::EQUAL, static_cast<int>(parser_trace_rows)),
         }) |
         tui::borderRounded | tui::color(to_color(rgb_border_muted));
}

[[nodiscard]] auto build_parser_view(const UiState& state) -> tui::Element {
  const auto& parser = state.parser;
  const kravidb::sql::ll1::TraceStep* step =
      parser.current_step < parser.steps.size() ? &parser.steps.at(parser.current_step) : nullptr;

  return tui::vbox({
             build_parser_sql_strip(parser, step),
             tui::hbox({
                 build_parser_stack_panel(step),
                 build_parser_table_panel(parser, step),
             }) | tui::flex,
             build_parser_trace_panel(parser),
         }) |
         tui::flex;
}

[[nodiscard]] auto build_footer(const UiState& state) -> tui::Element {
  if (state.parser_mode) {
    return tui::flexbox({
               key_chip({.key = "↑/↓", .label = "Paso", .accent = rgb_ok}),
               key_chip({.key = "Home/End", .label = "Inicio/Fin", .accent = rgb_accent}),
               key_chip({
                   .key = "m",
                   .label = "Todas M[A,a]",
                   .accent = rgb_accent_soft,
                   .active = state.parser.show_all_rows,
               }),
               key_chip({.key = "Ctrl+P", .label = "Volver", .accent = rgb_warn, .active = true}),
               key_chip({.key = "Esc", .label = "Volver", .accent = rgb_warn}),
               key_chip({.key = "F6", .label = "Salir", .accent = rgb_error}),
           }) |
           tui::bgcolor(to_color(rgb_ink_dark));
  }

  return tui::flexbox({
             key_chip({.key = "Enter", .label = "Ejecutar", .accent = rgb_ok}),
             key_chip({.key = "Tab", .label = "Panel", .accent = rgb_accent}),
             key_chip({.key = "F1", .label = "Ayuda", .accent = rgb_warn}),
             key_chip({.key = "F2", .label = "Tablas", .accent = rgb_warn}),
             key_chip({.key = "F3", .label = "Describir", .accent = rgb_warn}),
             key_chip({.key = "F4", .label = "Datos", .accent = rgb_warn}),
             key_chip({.key = "F5", .label = "Ping", .accent = rgb_warn}),
             key_chip({.key = "F7", .label = "Crudo", .accent = rgb_ok, .active = state.show_raw}),
             key_chip({
                 .key = "F8",
                 .label = "Estado",
                 .accent = rgb_accent_soft,
                 .active = state.show_state,
             }),
             key_chip({.key = "F9", .label = "Reconectar", .accent = rgb_accent}),
             key_chip({.key = "F10", .label = "Preset", .accent = rgb_accent_soft}),
             key_chip({
                 .key = "F12",
                 .label = "AST",
                 .accent = rgb_accent,
                 .active = state.show_ast,
             }),
             key_chip({.key = "Ctrl+P", .label = "LL(1)", .accent = rgb_ok}),
             key_chip({.key = "F6", .label = "Salir", .accent = rgb_error}),
         }) |
         tui::bgcolor(to_color(rgb_ink_dark));
}

[[nodiscard]] auto render_screen(const UiState& state, tui::Element input_element) -> tui::Element {
  tui::Element body;
  if (state.parser_mode) {
    body = build_parser_view(state);
  } else {
    tui::Elements right_sections;
    right_sections.push_back(build_result_panel(state));
    if (state.show_raw || state.show_state || state.show_ast) {
      right_sections.push_back(build_drawers(state));
    }
    body = tui::hbox({
        build_controls(state, std::move(input_element)),
        tui::vbox(std::move(right_sections)) | tui::flex,
    });
  }

  return tui::vbox({
             build_header(state),
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             std::move(body) | tui::flex,
             tui::separatorLight() | tui::color(to_color(rgb_border_muted)),
             build_footer(state),
         }) |
         tui::borderRounded | tui::color(to_color(rgb_border_muted)) | tui::flex;
}

struct EventActions {
  std::function<void(const std::string&)> run;
  std::function<void()> execute_sql;
  std::function<void()> refresh_ast;
  std::function<void()> reconnect;
  std::function<void()> exit_screen;
};

auto clamp_result_scroll(UiState& state) -> void {
  const std::size_t row_count = state.parsed.rows.size();
  if (row_count == 0) {
    state.selected_row = 0;
    state.scroll_row = 0;
    return;
  }
  state.selected_row = std::min(state.selected_row, row_count - 1);
  const std::size_t page_size = visible_result_rows(state);
  if (state.selected_row < state.scroll_row) {
    state.scroll_row = state.selected_row;
  } else if (state.selected_row >= state.scroll_row + page_size) {
    state.scroll_row = (state.selected_row - page_size) + 1;
  }
}

auto handle_global_event(const tui::Event& event, UiState& state, const EventActions& actions)
    -> bool {
  if (event == tui::Event::F1) {
    actions.run("HELP");
    return true;
  }
  if (event == tui::Event::F2) {
    actions.run("TABLES");
    return true;
  }
  if (event == tui::Event::F3) {
    actions.run("DESCRIBE " + state.table_name);
    return true;
  }
  if (event == tui::Event::F4) {
    actions.run("DATA " + state.table_name + " 20");
    return true;
  }
  if (event == tui::Event::F5) {
    actions.run("PING");
    return true;
  }
  if (event == tui::Event::F6) {
    actions.exit_screen();
    return true;
  }
  if (event == tui::Event::F7) {
    state.show_raw = !state.show_raw;
    clamp_result_scroll(state);
    return true;
  }
  if (event == tui::Event::F8) {
    state.show_state = !state.show_state;
    clamp_result_scroll(state);
    return true;
  }
  if (event == tui::Event::F9) {
    actions.reconnect();
    return true;
  }
  if (event == tui::Event::F10) {
    state.sql = build_preset_sql(state, state.preset_index);
    state.preset_index = (state.preset_index + 1) % preset_count;
    state.history_index.reset();
    state.cursor_position = static_cast<int>(state.sql.size());
    state.focus = FocusArea::sql;
    return true;
  }
  if (event == tui::Event::F12 || event == tui::Event::Special("\x05")) {
    state.show_ast = !state.show_ast;
    clamp_result_scroll(state);
    if (state.show_ast) {
      actions.refresh_ast();
    }
    return true;
  }
  if (event == tui::Event::Tab || event == tui::Event::TabReverse) {
    state.focus = next_focus(state.focus, event == tui::Event::TabReverse);
    return true;
  }
  return false;
}

auto handle_tables_event(const tui::Event& event, UiState& state, const EventActions& actions)
    -> bool {
  if (state.tables.empty()) {
    return true;
  }
  if (event == tui::Event::ArrowUp || event == tui::Event::Character('k')) {
    if (state.selected_table > 0) {
      --state.selected_table;
      state.table_name = state.tables.at(state.selected_table).name;
    }
    return true;
  }
  if (event == tui::Event::ArrowDown || event == tui::Event::Character('j')) {
    if (state.selected_table + 1 < state.tables.size()) {
      ++state.selected_table;
      state.table_name = state.tables.at(state.selected_table).name;
    }
    return true;
  }
  if (event == tui::Event::Return) {
    state.sql = "SELECT * FROM " + state.table_name + ";";
    state.cursor_position = static_cast<int>(state.sql.size());
    state.history_index.reset();
    actions.execute_sql();
    return true;
  }
  if (event == tui::Event::Character('d')) {
    actions.run("DESCRIBE " + state.table_name);
    return true;
  }
  if (event == tui::Event::Character('v')) {
    actions.run("DATA " + state.table_name + " 20");
    return true;
  }
  return true;
}

auto scroll_result_rows(const tui::Event& event, UiState& state, std::size_t row_count) -> void {
  const std::size_t page_size = visible_result_rows(state);
  if (event == tui::Event::ArrowUp || event == tui::Event::Character('k')) {
    if (state.selected_row > 0) {
      --state.selected_row;
    }
  } else if (event == tui::Event::ArrowDown || event == tui::Event::Character('j')) {
    if (state.selected_row + 1 < row_count) {
      ++state.selected_row;
    }
  } else if (event == tui::Event::PageUp) {
    state.selected_row = state.selected_row > page_size ? state.selected_row - page_size : 0;
  } else if (event == tui::Event::PageDown) {
    state.selected_row = std::min(row_count - 1, state.selected_row + page_size);
  } else if (event == tui::Event::Home || event == tui::Event::Character('g')) {
    state.selected_row = 0;
  } else if (event == tui::Event::End || event == tui::Event::Character('G')) {
    state.selected_row = row_count - 1;
  }
  clamp_result_scroll(state);
}

auto scroll_result_cols(const tui::Event& event, UiState& state, std::size_t col_count) -> void {
  if ((event == tui::Event::ArrowLeft || event == tui::Event::Character('h')) &&
      state.scroll_col > 0) {
    --state.scroll_col;
  } else if ((event == tui::Event::ArrowRight || event == tui::Event::Character('l')) &&
             state.scroll_col + 1 < col_count) {
    ++state.scroll_col;
  }
}

auto handle_results_event(const tui::Event& event, UiState& state) -> bool {
  const std::size_t row_count = state.parsed.rows.size();
  if (row_count > 0) {
    scroll_result_rows(event, state, row_count);
  }
  const std::size_t col_count =
      state.parsed.header.empty() ? 0 : split(state.parsed.header, '|').size();
  if (col_count > 1) {
    scroll_result_cols(event, state, col_count);
  }
  return true;
}

auto handle_parser_event(const tui::Event& event, UiState& state, const EventActions& actions)
    -> bool {
  if (event == tui::Event::F6) {
    actions.exit_screen();
    return true;
  }
  if (event == tui::Event::Escape || event == tui::Event::Special("\x10") ||
      event == tui::Event::F11) {
    state.parser_mode = false;
    return true;
  }
  if (event == tui::Event::Character('m') || event == tui::Event::Tab) {
    state.parser.show_all_rows = !state.parser.show_all_rows;
    return true;
  }
  const std::size_t step_count = state.parser.steps.size();
  if (step_count == 0) {
    return true;
  }
  if ((event == tui::Event::ArrowUp || event == tui::Event::ArrowLeft ||
       event == tui::Event::Character('k') || event == tui::Event::Character('h')) &&
      state.parser.current_step > 0) {
    --state.parser.current_step;
  } else if ((event == tui::Event::ArrowDown || event == tui::Event::ArrowRight ||
              event == tui::Event::Character('j') || event == tui::Event::Character('l')) &&
             state.parser.current_step + 1 < step_count) {
    ++state.parser.current_step;
  } else if (event == tui::Event::Home || event == tui::Event::Character('g')) {
    state.parser.current_step = 0;
  } else if (event == tui::Event::End || event == tui::Event::Character('G')) {
    state.parser.current_step = step_count - 1;
  }
  return true;
}

auto handle_event(const tui::Event& event, UiState& state, const EventActions& actions) -> bool {
  if (state.parser_mode) {
    return handle_parser_event(event, state, actions);
  }
  if (event == tui::Event::Special("\x10") || event == tui::Event::F11) {
    rebuild_parser_trace(state);
    state.parser_mode = true;
    return true;
  }
  if (handle_global_event(event, state, actions)) {
    return true;
  }
  if (state.focus == FocusArea::tables) {
    return handle_tables_event(event, state, actions);
  }
  if (state.focus == FocusArea::results) {
    return handle_results_event(event, state);
  }
  if (event == tui::Event::ArrowUp) {
    step_history(state, true);
    return true;
  }
  if (event == tui::Event::ArrowDown) {
    step_history(state, false);
    return true;
  }
  if (event == tui::Event::Escape) {
    state.sql.clear();
    state.cursor_position = 0;
    state.history_index.reset();
    return true;
  }
  return false;
}

}  // namespace

auto main(int argc, char** argv) -> int {
  const std::string host = argc > 1 ? std::string{argument(argv, 1)} : "127.0.0.1";
  const std::uint16_t port = argc > 2 ? parse_port(argument(argv, 2)) : default_port;

  auto session = std::make_unique<kravidb::network::ClientSession>(host, port);
  auto screen = tui::ScreenInteractive::Fullscreen();

  UiState state;
  state.endpoint = host + ":" + std::to_string(port);
  state.connected = session->connected();
  state.cursor_position = static_cast<int>(state.sql.size());
  state.status = state.connected ? "conectado a " + state.endpoint : session->last_error();

  const auto run = [&](const std::string& command) -> void {
    const auto started = std::chrono::steady_clock::now();
    const auto response = session->request(command);
    const auto finished = std::chrono::steady_clock::now();
    state.last_latency_ms = std::chrono::duration<double, std::milli>(finished - started).count();
    state.connected = session->connected();
    state.selected_row = 0;
    state.scroll_row = 0;
    state.scroll_col = 0;
    if (!response) {
      state.parsed = {};
      state.parsed.error = true;
      state.parsed.status = "ERROR · red";
      state.parsed.text = response.error();
      state.status = state.parsed.status;
      return;
    }
    state.raw = *response;
    state.parsed = parse_response(state.raw);
    state.status = state.parsed.status;
    sync_tables_from_response(state);
  };

  const auto fetch_ast = [&](const std::string& sql_text) -> void {
    std::string query = sql_text;
    if (trim(query).empty()) {
      state.ast_error = false;
      state.ast_text.clear();
      return;
    }
    if (!query.ends_with(';')) {
      query += ';';
    }
    const auto response = session->request("AST " + query);
    state.connected = session->connected();
    if (!response) {
      state.ast_error = true;
      state.ast_text = response.error();
      return;
    }
    const auto ast_parsed = parse_response(*response);
    state.ast_error = ast_parsed.error;
    state.ast_text =
        ast_parsed.error ? (ast_parsed.status + "\n" + ast_parsed.text) : ast_parsed.text;
  };

  const auto execute_sql = [&] -> void {
    std::string command = state.sql;
    if (trim(command).empty()) {
      return;
    }
    if (!command.ends_with(';')) {
      command += ';';
    }
    push_history(state, command);
    state.history_index.reset();
    run(command);
    if (state.show_ast) {
      fetch_ast(command);
    }
  };

  const auto reconnect = [&] -> void {
    session = std::make_unique<kravidb::network::ClientSession>(host, port);
    state.connected = session->connected();
    if (state.connected) {
      run("TABLES");
      return;
    }
    state.parsed = {};
    state.parsed.error = true;
    state.parsed.status = "ERROR · red";
    state.parsed.text = session->last_error();
    state.status = state.parsed.status;
  };

  tui::InputOption input_option;
  input_option.content = &state.sql;
  input_option.placeholder = "SELECT * FROM tabla;";
  input_option.multiline = false;
  input_option.cursor_position = &state.cursor_position;
  input_option.on_enter = execute_sql;
  input_option.transform = [&](tui::InputState input_state) -> tui::Element {
    const bool sql_focused = state.focus == FocusArea::sql;
    if (input_state.is_placeholder) {
      return std::move(input_state.element) | tui::color(to_color(rgb_text_muted));
    }
    return std::move(input_state.element) |
           tui::color(to_color(sql_focused ? rgb_warn : rgb_text_primary));
  };
  auto sql_input = tui::Input(input_option);

  const EventActions actions{
      .run = run,
      .execute_sql = execute_sql,
      .refresh_ast = [&] -> void { fetch_ast(state.sql); },
      .reconnect = reconnect,
      .exit_screen = [&] -> void { screen.Exit(); },
  };

  auto renderer = tui::Renderer(
      sql_input, [&] -> tui::Element { return render_screen(state, sql_input->Render()); });
  auto handler = [&](const tui::Event& event) -> bool {
    return handle_event(event, state, actions);
  };
  auto component = tui::CatchEvent(renderer, handler);

  run("TABLES");
  screen.Loop(component);
  return 0;
}
