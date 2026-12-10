module;

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

module network.client;

import std;

namespace kravidb::network {

namespace {

constexpr std::string_view end_marker = "<EOF>";
constexpr std::string_view reset_color = "\033[0m";
constexpr std::string_view bold = "\033[1m";
constexpr std::string_view dim = "\033[2m";
constexpr std::string_view red = "\033[31m";
constexpr std::string_view green = "\033[32m";
constexpr std::string_view yellow = "\033[33m";
constexpr std::string_view blue = "\033[34m";
constexpr std::string_view magenta = "\033[35m";
constexpr std::string_view cyan = "\033[36m";
constexpr std::string_view gray = "\033[90m";
constexpr std::size_t banner_width = 46;

[[nodiscard]] auto colors_enabled() -> bool {
  return std::getenv("NO_COLOR") == nullptr && ::isatty(STDOUT_FILENO) == 1;
}

[[nodiscard]] auto paint(std::string_view text, std::string_view color) -> std::string {
  if (!colors_enabled()) {
    return std::string{text};
  }
  return std::string{color} + std::string{text} + std::string{reset_color};
}

[[nodiscard]] auto trim(std::string_view text) -> std::string_view {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) {
    return {};
  }
  const auto last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}

[[nodiscard]] auto split(std::string_view text, char separator) -> std::vector<std::string_view> {
  std::vector<std::string_view> parts;
  std::size_t start = 0;
  while (true) {
    const auto position = text.find(separator, start);
    if (position == std::string_view::npos) {
      parts.push_back(text.substr(start));
      return parts;
    }
    parts.push_back(text.substr(start, position - start));
    start = position + 1;
  }
}

[[nodiscard]] auto module_for_phase(std::string_view phase) -> std::string_view {
  if (phase == "lexical") {
    return "LEXER · sql.lexer";
  }
  if (phase == "syntax") {
    return "PARSER LL(1) · sql.select_ll1";
  }
  if (phase == "semantic") {
    return "ANALIZADOR · sql.select_analyzer";
  }
  if (phase == "execution") {
    return "EJECUTOR · execution.executor";
  }
  if (phase == "protocol") {
    return "PROTOCOLO · network.protocol";
  }
  return phase;
}

[[nodiscard]] auto recv_line(int fd, std::string& line) -> bool {
  line.clear();
  char character = '\0';
  while (true) {
    const auto received = ::recv(fd, &character, 1, 0);
    if (received <= 0) {
      return false;
    }
    if (character == '\n') {
      return true;
    }
    if (character != '\r') {
      line.push_back(character);
    }
  }
}

[[nodiscard]] auto send_line(int fd, std::string_view line) -> bool {
  const std::string message = std::string{line} + "\n";
  std::size_t sent = 0;
  const std::span<const char> payload{message};
  while (sent < payload.size()) {
    const auto written = ::send(fd, payload.subspan(sent).data(), payload.size() - sent, 0);
    if (written <= 0) {
      return false;
    }
    sent += static_cast<std::size_t>(written);
  }
  return true;
}

[[nodiscard]] auto starts_with_ignore_case(std::string_view text, std::string_view prefix) -> bool {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (std::size_t index = 0; index < prefix.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(text.at(index))) !=
        std::tolower(static_cast<unsigned char>(prefix.at(index)))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] auto is_immediate(std::string_view command) -> bool {
  return starts_with_ignore_case(command, "PING") || starts_with_ignore_case(command, "SUMA") ||
         starts_with_ignore_case(command, "SALIR") || starts_with_ignore_case(command, "HELP") ||
         starts_with_ignore_case(command, "TABLES") ||
         starts_with_ignore_case(command, "DESCRIBE ") ||
         starts_with_ignore_case(command, "DESC ") || starts_with_ignore_case(command, "DATA ");
}

[[nodiscard]] auto pad(std::string_view text, std::size_t width) -> std::string {
  std::string result{text};
  if (result.size() < width) {
    result.append(width - result.size(), ' ');
  }
  return result;
}

[[nodiscard]] auto render_table(std::span<const std::string_view> lines) -> std::string {
  if (lines.empty()) {
    return "";
  }
  const auto header = split(lines.front(), '|');
  std::vector<std::size_t> widths;
  widths.reserve(header.size());
  for (const auto& field : header) {
    widths.push_back(field.size());
  }
  for (std::size_t row = 1; row < lines.size(); ++row) {
    const auto fields = split(lines.subspan(row, 1).front(), '|');
    if (fields.size() > widths.size()) {
      widths.resize(fields.size(), 0);
    }
    for (std::size_t column = 0; column < fields.size(); ++column) {
      widths.at(column) = std::max(widths.at(column), fields.at(column).size());
    }
  }

  std::string output;
  output += paint(" ", gray);
  for (std::size_t column = 0; column < widths.size(); ++column) {
    if (column != 0) {
      output += paint(" │ ", gray);
    }
    output += paint(
        pad(column < header.size() ? header.at(column) : std::string_view{}, widths.at(column)),
        cyan);
  }
  output += '\n';
  for (std::size_t column = 0; column < widths.size(); ++column) {
    if (column != 0) {
      output += paint("─┼─", gray);
    }
    std::string rule;
    rule.reserve(widths.at(column) * 3);
    for (std::size_t index = 0; index < widths.at(column); ++index) {
      rule += "\u2500";
    }
    output += paint(rule, gray);
  }
  output += '\n';

  for (std::size_t row = 1; row < lines.size(); ++row) {
    const auto fields = split(lines.subspan(row, 1).front(), '|');
    output += " ";
    for (std::size_t column = 0; column < fields.size(); ++column) {
      if (column != 0) {
        output += paint(" │ ", gray);
      }
      output += pad(fields.at(column), widths.at(column));
    }
    output += '\n';
  }
  return output;
}

[[nodiscard]] auto render_error(std::string_view line) -> std::string {
  const auto fields = split(line, '|');
  const auto phase = fields.size() > 1 ? fields.at(1) : std::string_view{"desconocida"};
  const auto position = fields.size() > 2 ? fields.at(2) : std::string_view{"-"};
  const auto message = fields.size() > 3 ? fields.at(3) : std::string_view{"error desconocido"};
  std::string output =
      paint("✖ ", red) + paint("[", red) + paint(module_for_phase(phase), red) + paint("]", red);
  if (position != "-") {
    output += paint("  línea " + std::string{position}, yellow);
  }
  output += '\n';
  output += paint("  " + std::string{message}, red);
  output += '\n';
  return output;
}

[[nodiscard]] auto render_ok(std::span<const std::string_view> lines) -> std::string {
  const auto header = lines.front();
  if (!header.starts_with("OK|rows=")) {
    const auto value = header.substr(3);
    std::string output = paint("✓ OK", green) + "  " + paint(value, green) + "\n";
    for (const auto& extra : lines.subspan(1)) {
      output += "  " + std::string{extra} + "\n";
    }
    return output;
  }

  const auto fields = split(header, '|');
  const auto rows = fields.size() > 1 ? fields.at(1).substr(5) : std::string_view{"?"};
  const auto milliseconds = fields.size() > 2 ? fields.at(2).substr(3) : std::string_view{"?"};
  const std::string_view noun = rows == "1" ? " fila" : " filas";
  std::string output = paint("✓ ", green) + paint(rows, green) + paint(noun, green) +
                       paint(" · " + std::string{milliseconds} + " ms", dim) + "\n";
  if (lines.size() > 1) {
    output += render_table(lines.subspan(1));
  }
  return output;
}

auto print_prompt(bool continuation) -> void {
  std::cout << (continuation ? paint("...> ", magenta) : paint("kravidb> ", magenta)) << std::flush;
}

}  // namespace

ClientSession::ClientSession(std::string host, std::uint16_t port)
    : host_{std::move(host)}, port_{port} {
  const auto socket_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (socket_fd < 0) {
    last_error_ = "cannot create client socket";
    return;
  }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port_);
  if (::inet_pton(AF_INET, host_.c_str(), &address.sin_addr) != 1) {
    last_error_ = "invalid host: " + host_;
    ::close(socket_fd);
    return;
  }

  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (::connect(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    last_error_ = "cannot connect to " + host_ + ':' + std::to_string(port_);
    ::close(socket_fd);
    return;
  }
  socket_fd_ = socket_fd;
}

ClientSession::~ClientSession() {
  close();
}

auto ClientSession::close() noexcept -> void {
  if (socket_fd_ >= 0) {
    ::close(socket_fd_);
    socket_fd_ = -1;
  }
}

auto ClientSession::request(std::string_view command) -> std::expected<std::string, std::string> {
  if (socket_fd_ < 0) {
    return std::unexpected{last_error_.empty() ? "not connected" : last_error_};
  }
  if (!send_line(socket_fd_, command)) {
    last_error_ = "connection lost while sending";
    close();
    return std::unexpected{last_error_};
  }

  std::string response;
  std::string line;
  while (recv_line(socket_fd_, line)) {
    response += line;
    response += '\n';
    if (line == end_marker) {
      return response;
    }
  }
  last_error_ = "connection closed by server";
  close();
  return std::unexpected{last_error_};
}

auto run_client(std::string_view host, std::uint16_t port) -> int {
  const auto socket_fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (socket_fd < 0) {
    std::cerr << "cannot create client socket\n";
    return 1;
  }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  if (::inet_pton(AF_INET, std::string{host}.c_str(), &address.sin_addr) != 1) {
    std::cerr << "invalid host: " << host << '\n';
    ::close(socket_fd);
    return 1;
  }

  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  if (::connect(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    std::cerr << "cannot connect to " << host << ':' << port << '\n';
    ::close(socket_fd);
    return 1;
  }

  std::cout << paint("╭──────────────────────────────────────────────╮", cyan) << '\n';
  std::cout << paint("│", cyan) << paint("  kravidb · consola SQL en disco             ", bold)
            << paint("│", cyan) << '\n';
  const std::string endpoint = std::string{host} + ":" + std::to_string(port);
  std::cout << paint("│", cyan) << "  " << paint(endpoint, blue)
            << std::string(banner_width - 2 - std::min(banner_width - 2, endpoint.size()), ' ')
            << paint("│", cyan) << '\n';
  std::cout << paint("╰──────────────────────────────────────────────╯", cyan) << '\n';
  std::cout << paint("HELP · TABLES · DESCRIBE · DATA · SELECT ...; · SALIR", gray) << "\n\n";

  std::string pending;
  std::string line;
  while (true) {
    print_prompt(!pending.empty());
    if (!std::getline(std::cin, line)) {
      break;
    }
    const auto command = trim(line);
    if (command.empty()) {
      continue;
    }

    pending += (pending.empty() ? "" : " ") + std::string{command};
    const auto complete = is_immediate(pending) || pending.ends_with(';');
    if (!complete) {
      continue;
    }

    if (!send_line(socket_fd, pending)) {
      std::cerr << paint("connection lost", red) << '\n';
      break;
    }
    const auto quit = pending == "SALIR";
    pending.clear();

    std::vector<std::string_view> response;
    std::vector<std::string> storage;
    bool got_response = false;
    while (recv_line(socket_fd, line)) {
      got_response = true;
      if (line == end_marker) {
        break;
      }
      storage.push_back(line);
    }
    if (!got_response) {
      std::cerr << paint("connection closed by server", red) << '\n';
      break;
    }
    response.reserve(storage.size());
    for (const auto& item : storage) {
      response.push_back(item);
    }

    if (!response.empty()) {
      if (response.front().starts_with("ERROR|")) {
        std::cout << render_error(response.front());
      } else if (response.front().starts_with("OK|")) {
        std::cout << render_ok(response);
      } else {
        for (const auto& item : response) {
          std::cout << item << '\n';
        }
      }
    }
    std::cout << '\n';
    if (quit) {
      break;
    }
  }

  ::close(socket_fd);
  return 0;
}

}  // namespace kravidb::network
