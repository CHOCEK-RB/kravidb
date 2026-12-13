module network.protocol;

import std;
import sql.ast;
import sql.error;
import sql.lexer;
import sql.select_analyzer;
import sql.select_ll1;
import sql.statement_parser;
import storage.file_wal;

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

[[nodiscard]] auto column_type_name(storage::ColumnType type) -> std::string_view {
  switch (type) {
    case storage::ColumnType::Int:
      return "INT";
    case storage::ColumnType::Float:
      return "FLOAT";
    case storage::ColumnType::Varchar:
      return "VARCHAR";
    case storage::ColumnType::Boolean:
      return "BOOLEAN";
  }
  return "?";
}

[[nodiscard]] auto split_words(std::string_view line) -> std::vector<std::string_view> {
  std::vector<std::string_view> words;
  std::size_t start = 0;
  while (start < line.size()) {
    start = line.find_first_not_of(' ', start);
    if (start == std::string_view::npos) {
      return words;
    }
    const auto end = line.find(' ', start);
    if (end == std::string_view::npos) {
      words.push_back(line.substr(start));
      return words;
    }
    words.push_back(line.substr(start, end - start));
    start = end + 1;
  }
  return words;
}

[[nodiscard]] auto word_is(std::string_view word, std::string_view expected) -> bool {
  if (word.size() != expected.size()) {
    return false;
  }
  for (std::size_t index = 0; index < word.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(word.at(index))) !=
        std::tolower(static_cast<unsigned char>(expected.at(index)))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] auto format_rows(std::string_view header, const std::vector<std::string>& rows)
    -> std::string {
  std::string response = std::format("OK|rows={}|ms=0.000\n", rows.size());
  response += header;
  response += '\n';
  for (const auto& row : rows) {
    response += row;
    response += '\n';
  }
  response += end_marker;
  return response;
}

[[nodiscard]] auto handle_help() -> std::string {
  return "OK|Ayuda\n"
         "HELP                         muestra esta ayuda\n"
         "PING                         prueba de conexion\n"
         "TABLES                       lista las tablas del catalogo\n"
         "DESCRIBE <tabla>             columnas, tipos y PK\n"
         "DATA <tabla> [n]             primeras n filas (10 por defecto)\n"
         "AST <SELECT ...;>            arbol de sintaxis tipado de un SELECT\n"
         "SUMA|a|b                     suma dos enteros\n"
         "SELECT ...;                  consulta SQL\n"
         "SALIR                        cierra la sesion\n"
         "<EOF>\n";
}

[[nodiscard]] auto handle_tables(const storage::TableCatalog& catalog) -> std::string {
  std::vector<std::string> rows;
  rows.reserve(catalog.tables().size());
  for (const auto& table : catalog.tables()) {
    std::string columns;
    for (std::size_t index = 0; index < table.columns.size(); ++index) {
      if (index != 0) {
        columns += ", ";
      }
      columns += table.columns.at(index).name;
    }
    rows.push_back(table.name + "|" + std::to_string(table.relation) + "|" + columns);
  }
  return format_rows("tabla|relation|columnas", rows);
}

[[nodiscard]] auto handle_describe(const storage::TableCatalog& catalog, std::string_view name)
    -> std::string {
  const auto* table = catalog.table(name);
  if (table == nullptr) {
    return error_response("semantic", "table '" + std::string{name} + "' does not exist");
  }
  std::vector<std::string> rows;
  rows.reserve(table->columns.size());
  for (const auto& column : table->columns) {
    rows.push_back(column.name + "|" + std::string{column_type_name(column.type)} + "|" +
                   (column.primary_key ? "si" : "no"));
  }
  return format_rows("columna|tipo|pk", rows);
}

[[nodiscard]] auto handle_data(const storage::TableCatalog& catalog, execution::Executor& executor,
                               std::string_view name, std::size_t limit) -> std::string {
  const auto* table = catalog.table(name);
  if (table == nullptr) {
    return error_response("semantic", "table '" + std::string{name} + "' does not exist");
  }
  sql::SelectPlan plan;
  plan.table = table;
  for (const auto& column : table->columns) {
    plan.targets.push_back({.name = column.name, .ordinal = column.ordinal, .type = column.type});
  }
  const auto result = executor.execute(plan);
  if (!result) {
    return error_response("execution", result.error().message);
  }
  execution::ResultSet limited = *result;
  limited.rows.resize(std::min(limit, limited.rows.size()));
  return format_result(limited);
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
  if (static_cast<int>(left_result.ec) != 0 || left_result.ptr != left_text.end() ||
      static_cast<int>(right_result.ec) != 0 || right_result.ptr != right_text.end()) {
    return error_response("protocol", "SUMA operands must be integers");
  }

  return std::format("OK|{}\n{}", left + right, end_marker);
}

[[nodiscard]] auto ast_type_name(storage::ColumnType type) -> std::string_view {
  switch (type) {
    case storage::ColumnType::Int:
      return "bigint";
    case storage::ColumnType::Float:
      return "float";
    case storage::ColumnType::Varchar:
      return "varchar";
    case storage::ColumnType::Boolean:
      return "boolean";
  }
  return "?";
}

[[nodiscard]] auto ast_binary_op_name(sql::BinaryOp operation) -> std::string_view {
  switch (operation) {
    case sql::BinaryOp::eq:
      return "=";
    case sql::BinaryOp::ne:
      return "!=";
    case sql::BinaryOp::lt:
      return "<";
    case sql::BinaryOp::le:
      return "<=";
    case sql::BinaryOp::gt:
      return ">";
    case sql::BinaryOp::ge:
      return ">=";
    case sql::BinaryOp::and_:
      return "AND";
    case sql::BinaryOp::or_:
      return "OR";
    case sql::BinaryOp::is_null:
      return "IS NULL";
    case sql::BinaryOp::is_not_null:
      return "IS NOT NULL";
  }
  return "?";
}

[[nodiscard]] auto format_decimal(storage::Decimal value) -> std::string {
  if (value.scale == 0) {
    return std::to_string(value.unscaled);
  }
  const bool negative = value.unscaled < 0;
  const std::uint64_t magnitude = negative ? (0ULL - static_cast<std::uint64_t>(value.unscaled))
                                           : static_cast<std::uint64_t>(value.unscaled);
  std::string digits = std::to_string(magnitude);
  const auto scale = static_cast<std::size_t>(value.scale);
  if (digits.size() <= scale) {
    digits.insert(0, (scale - digits.size()) + 1, '0');
  }
  digits.insert(digits.size() - scale, 1, '.');
  return negative ? "-" + digits : digits;
}

[[nodiscard]] auto format_ast_literal(const storage::Field& value) -> std::string {
  if (const auto* integer = std::get_if<std::int64_t>(&value)) {
    return std::format("{} : bigint", *integer);
  }
  if (const auto* decimal = std::get_if<storage::Decimal>(&value)) {
    return std::format("{} : decimal", format_decimal(*decimal));
  }
  if (const auto* number = std::get_if<double>(&value)) {
    return std::format("{} : float", *number);
  }
  if (const auto* text = std::get_if<std::string>(&value)) {
    return std::format("'{}' : varchar", escape(*text));
  }
  if (const auto* boolean = std::get_if<bool>(&value)) {
    return std::format("{} : boolean", *boolean ? "TRUE" : "FALSE");
  }
  return "NULL";
}

[[nodiscard]] auto format_ast_node_label(const sql::SelectExpr& expr,
                                         const storage::TableMeta& table) -> std::string {
  if (expr.kind == sql::SelectExprKind::column) {
    const std::string_view name = expr.ordinal < table.columns.size()
                                      ? std::string_view{table.columns.at(expr.ordinal).name}
                                      : std::string_view{"?"};
    return std::format("{} : {} (#{})", name, ast_type_name(expr.type), expr.ordinal + 1);
  }
  if (expr.kind == sql::SelectExprKind::literal) {
    return format_ast_literal(expr.literal);
  }
  return std::format("{} : {}", ast_binary_op_name(expr.op), ast_type_name(expr.type));
}

auto append_ast_expr(const sql::SelectExpr& root, const storage::TableMeta& table,
                     std::string_view root_prefix, std::string& out) -> void {
  struct Frame {
    const sql::SelectExpr* expr;
    std::string prefix;
    bool is_last;
  };

  std::vector<Frame> stack;
  stack.push_back(Frame{.expr = &root, .prefix = std::string{root_prefix}, .is_last = true});

  while (!stack.empty()) {
    const Frame current = stack.back();
    stack.pop_back();
    if (current.expr == nullptr) {
      continue;
    }
    out += current.prefix;
    out += current.is_last ? "└─ " : "├─ ";
    out += format_ast_node_label(*current.expr, table);
    out += '\n';

    if (current.expr->kind == sql::SelectExprKind::binary) {
      const std::string child_prefix = current.prefix + (current.is_last ? "   " : "│  ");
      if (current.expr->right != nullptr) {
        stack.push_back(
            Frame{.expr = current.expr->right.get(), .prefix = child_prefix, .is_last = true});
      }
      if (current.expr->left != nullptr) {
        stack.push_back(Frame{
            .expr = current.expr->left.get(),
            .prefix = child_prefix,
            .is_last = current.expr->right == nullptr,
        });
      }
    }
  }
}

[[nodiscard]] auto format_select_ast(const sql::SelectPlan& plan) -> std::string {
  if (plan.table == nullptr) {
    return "SelectStmt <unknown>\n";
  }
  const auto& table = *plan.table;
  std::string out = std::format("SelectStmt {} (oid={})\n", table.name, table.relation);
  const bool has_where = plan.where != nullptr;
  out += has_where ? "├─ Targets\n" : "└─ Targets\n";

  const std::string_view target_prefix = has_where ? "│  " : "   ";
  for (std::size_t index = 0; index < plan.targets.size(); ++index) {
    const auto& target = plan.targets.at(index);
    const bool is_last = (index + 1 == plan.targets.size());
    out += target_prefix;
    out += is_last ? "└─ " : "├─ ";
    out +=
        std::format("{} : {} (#{})\n", target.name, ast_type_name(target.type), target.ordinal + 1);
  }

  if (has_where) {
    out += std::format("└─ Where : {}\n", ast_type_name(plan.where->type));
    append_ast_expr(*plan.where, table, "   ", out);
  }
  return out;
}

[[nodiscard]] auto handle_ast(std::string_view query, const storage::TableCatalog& catalog)
    -> std::string {
  const auto sql_text = trim(query);
  if (sql_text.empty()) {
    return error_response("protocol", "AST expects a SELECT query");
  }
  const auto tokens = sql::tokenize(sql_text);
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
  return std::format("OK|AST\n{}{}", format_select_ast(*plan), end_marker);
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
  std::optional<storage::TxID> ephemeral_xid;
  return handle_command(command, catalog, executor, ephemeral_xid);
}

auto handle_command(std::string_view command, const storage::TableCatalog& catalog,
                    execution::Executor& executor, std::optional<storage::TxID>& active_xid)
    -> std::string {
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
  const auto words = split_words(line);
  if (!words.empty() && word_is(words.front(), "HELP")) {
    if (words.size() != 1) {
      return error_response("protocol", "HELP does not take arguments");
    }
    return handle_help();
  }
  if (!words.empty() && word_is(words.front(), "TABLES")) {
    if (words.size() != 1) {
      return error_response("protocol", "TABLES does not take arguments");
    }
    return handle_tables(catalog);
  }
  if (!words.empty() && (word_is(words.front(), "DESCRIBE") || word_is(words.front(), "DESC"))) {
    if (words.size() != 2) {
      return error_response("protocol", "DESCRIBE expects one table name");
    }
    return handle_describe(catalog, words.at(1));
  }
  if (!words.empty() && word_is(words.front(), "AST")) {
    constexpr std::size_t ast_prefix_len = 3;
    return handle_ast(line.substr(ast_prefix_len), catalog);
  }
  if (!words.empty() && word_is(words.front(), "DATA")) {
    constexpr std::size_t default_limit = 10;
    constexpr std::size_t max_limit = 1000;
    std::size_t limit = default_limit;
    if (words.size() == 3) {
      const auto text = words.at(2);
      const auto parsed = std::from_chars(text.begin(), text.end(), limit);
      if (static_cast<int>(parsed.ec) != 0 || parsed.ptr != text.end() || limit == 0) {
        return error_response("protocol", "DATA limit must be a positive integer");
      }
    } else if (words.size() != 2) {
      return error_response("protocol", "DATA expects a table name and an optional limit");
    }
    return handle_data(catalog, executor, words.at(1), std::min(limit, max_limit));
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
  auto parsed = sql::parse_statement(*tokens);
  if (!parsed) {
    return error_response("syntax", parsed.error().message, parsed.error().position);
  }

  if (auto* select = std::get_if<sql::SelectStmt>(&*parsed)) {
    const auto plan = sql::analyze_select(*select, catalog);
    if (!plan) {
      return error_response("semantic", plan.error().message, plan.error().position);
    }
    const auto result = executor.execute(*plan, active_xid);
    if (!result) {
      return error_response("execution", result.error().message);
    }
    return format_result(*result);
  }

  if (const auto* create_stmt = std::get_if<sql::CreateTableStmt>(&*parsed)) {
    const auto created = executor.execute_create_table(*create_stmt);
    if (!created) {
      return error_response("execution", created.error().message);
    }
    return std::format("OK|CREATE TABLE {}\n{}", *created, end_marker);
  }

  if (const auto* insert_stmt = std::get_if<sql::InsertStmt>(&*parsed)) {
    const auto inserted = executor.execute_insert(*insert_stmt, active_xid);
    if (!inserted) {
      return error_response("execution", inserted.error().message);
    }
    return std::format("OK|INSERT {}\n{}", *inserted, end_marker);
  }

  if (auto* delete_stmt = std::get_if<sql::DeleteStmt>(&*parsed)) {
    const auto deleted = executor.execute_delete(*delete_stmt, active_xid);
    if (!deleted) {
      return error_response("execution", deleted.error().message);
    }
    return std::format("OK|DELETE {}\n{}", *deleted, end_marker);
  }

  if (const auto* tx_stmt = std::get_if<sql::TxStmt>(&*parsed)) {
    const auto& ctx = executor.context();
    if (ctx.tx_manager == nullptr) {
      return error_response("execution", "transaction manager is not enabled");
    }
    if (tx_stmt->kind == sql::TxStmtKind::begin) {
      if (active_xid.has_value()) {
        return error_response("execution", "transaction already active");
      }
      active_xid = ctx.tx_manager->begin();
      return std::format("OK|BEGIN {}\n{}", *active_xid, end_marker);
    }
    if (tx_stmt->kind == sql::TxStmtKind::commit) {
      if (!active_xid.has_value()) {
        return error_response("execution", "no active transaction to commit");
      }
      const auto xid = *active_xid;
      if (ctx.wal != nullptr) {
        const auto lsn = ctx.wal->insert(storage::make_tx_commit_record(xid));
        ctx.wal->flush(lsn);
      }
      ctx.tx_manager->commit(xid);
      if (ctx.indexes != nullptr) {
        ctx.indexes->persist_all();
      }
      active_xid.reset();
      return std::format("OK|COMMIT {}\n{}", xid, end_marker);
    }
    if (!active_xid.has_value()) {
      return error_response("execution", "no active transaction to rollback");
    }
    const auto xid = *active_xid;
    if (ctx.wal != nullptr) {
      const auto lsn = ctx.wal->insert(storage::make_tx_abort_record(xid));
      ctx.wal->flush(lsn);
    }
    ctx.tx_manager->abort(xid);
    active_xid.reset();
    return std::format("OK|ROLLBACK {}\n{}", xid, end_marker);
  }

  return error_response("syntax", "unsupported SQL statement");
}

}  // namespace kravidb::network
