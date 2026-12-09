module network.protocol;

import std;
import sql.error;
import sql.lexer;
import sql.select_analyzer;
import sql.select_ll1;

namespace kravidb::network {

namespace {

constexpr std::string_view end_marker = "<EOF>\n";

[[nodiscard]] auto trim(std::string_view text) -> std::string_view {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

[[nodiscard]] auto starts_with_ignore_case(std::string_view text, std::string_view prefix) -> bool {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (std::size_t index = 0; index < prefix.size(); ++index) {
    const auto left = static_cast<unsigned char>(text.at(index));
    const auto right = static_cast<unsigned char>(prefix.at(index));
    if (std::tolower(left) != std::tolower(right)) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] auto escape(std::string_view text) -> std::string {
  std::string escaped;
  escaped.reserve(text.size());
  for (const auto character : text) {
    if (character == '|' || character == '\n' || character == '\r') {
      escaped.push_back(' ');
    } else {
      escaped.push_back(character);
    }
  }
  return escaped;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
[[nodiscard]] auto error_response(std::string_view phase, std::string_view message,
                                  sql::SourcePosition position = {}) -> std::string {
  std::string response = "ERROR|" + std::string{phase} + "|";
  if (position.line != 0) {
    response += std::to_string(position.line) + ":" + std::to_string(position.column) + "|";
  } else {
    response += "-|";
  }
  response += escape(message);
  response += '\n';
  response += end_marker;
  return response;
}

[[nodiscard]] auto format_result(const execution::ResultSet& result) -> std::string {
  std::string response =
      std::format("OK|rows={}|ms={:.3f}\n", result.rows.size(), result.elapsed_ms);

  for (std::size_t index = 0; index < result.columns.size(); ++index) {
    if (index != 0) {
      response += '|';
    }
    response += escape(result.columns.at(index).name);
  }
  response += '\n';

  for (const auto& row : result.rows) {
    for (std::size_t index = 0; index < row.size(); ++index) {
      if (index != 0) {
        response += '|';
      }
      response += format_value(row.at(index));
    }
    response += '\n';
  }

  response += end_marker;
  return response;
}

[[nodiscard]] auto handle_suma(std::string_view command) -> std::string {
  const auto fields = [&command]() {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (true) {
      const auto separator = command.find('|', start);
      if (separator == std::string_view::npos) {
        parts.push_back(command.substr(start));
        return parts;
      }
      parts.push_back(command.substr(start, separator - start));
      start = separator + 1;
    }
  }();

  if (fields.size() != 3) {
    return error_response("protocol", "SUMA expects two integer operands");
  }

  std::int64_t left = 0;
  std::int64_t right = 0;
  const auto left_text = fields.at(1);
  const auto right_text = fields.at(2);
  const auto left_result = std::from_chars(left_text.begin(), left_text.end(), left);
  const auto right_result = std::from_chars(right_text.begin(), right_text.end(), right);
  if (left_result.ec != std::errc{} || left_result.ptr != left_text.end() ||
      right_result.ec != std::errc{} || right_result.ptr != right_text.end()) {
    return error_response("protocol", "SUMA operands must be integers");
  }

  return std::format("OK|{}\n{}", left + right, end_marker);
}

}  // namespace

auto format_value(const storage::Field& value) -> std::string {
  if (const auto* integer = std::get_if<std::int64_t>(&value)) {
    return std::to_string(*integer);
  }
  if (const auto* number = std::get_if<double>(&value)) {
    return std::format("{}", *number);
  }
  if (const auto* text = std::get_if<std::string>(&value)) {
    return escape(*text);
  }
  if (const auto* boolean = std::get_if<bool>(&value)) {
    return *boolean ? "true" : "false";
  }
  if (const auto* decimal = std::get_if<storage::Decimal>(&value)) {
    return std::format("{}", decimal->unscaled);
  }
  return {};
}

auto handle_command(std::string_view command, const storage::TableCatalog& catalog,
                    execution::Executor& executor) -> std::string {
  const auto line = trim(command);
  if (line.empty()) {
    return error_response("protocol", "empty command");
  }
  if (starts_with_ignore_case(line, "PING")) {
    if (line.size() != 4) {
      return error_response("protocol", "PING does not take arguments");
    }
    return std::format("OK|PONG\n{}", end_marker);
  }
  if (starts_with_ignore_case(line, "SUMA")) {
    return handle_suma(line);
  }
  if (starts_with_ignore_case(line, "SALIR")) {
    constexpr std::string_view salir = "SALIR";
    if (line.size() != salir.size()) {
      return error_response("protocol", "SALIR does not take arguments");
    }
    return std::format("OK|Sesion finalizada\n{}", end_marker);
  }

  const auto tokens = sql::tokenize(line);
  if (!tokens) {
    return error_response("lexical", tokens.error().message, tokens.error().position);
  }
  const auto statement = sql::parse_select_ll1(*tokens);
  if (!statement) {
    return error_response("syntax", statement.error().message, statement.error().position);
  }
  const auto plan = sql::analyze_select(*statement, catalog);
  if (!plan) {
    return error_response("semantic", plan.error().message, plan.error().position);
  }
  const auto result = executor.execute(*plan);
  if (!result) {
    return error_response("execution", result.error().message);
  }
  return format_result(*result);
}

}  // namespace kravidb::network
