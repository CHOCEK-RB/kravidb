/// \file
/// \brief Implementation of the unified SQL statement parser.

module sql.statement_parser;

import std;
import sql.select_ll1;

namespace kravidb::sql {
namespace {

constexpr std::string_view syntax_sqlstate = "42601";

class Cursor {
  public:
  explicit Cursor(std::span<const Token> tokens) : tokens_{tokens} {}

  [[nodiscard]] auto peek() const -> const Token& {
    if (index_ >= tokens_.size()) {
      return tokens_.back();
    }
    return tokens_.subspan(index_, 1).front();
  }

  [[nodiscard]] auto at_end() const noexcept -> bool {
    return peek().kind == TokenKind::end_of_input;
  }

  auto advance() -> const Token& {
    const auto& current = peek();
    if (index_ + 1 < tokens_.size()) {
      ++index_;
    }
    return current;
  }

  [[nodiscard]] auto match_kind(TokenKind kind) -> bool {
    if (peek().kind == kind) {
      static_cast<void>(advance());
      return true;
    }
    return false;
  }

  [[nodiscard]] auto match_keyword(Keyword kw) -> bool {
    if (peek().kind == TokenKind::keyword && peek().keyword == kw) {
      static_cast<void>(advance());
      return true;
    }
    return false;
  }

  [[nodiscard]] auto fail(std::string message) const -> SqlError {
    return SqlError{
        .sqlstate = std::string{syntax_sqlstate},
        .message = std::move(message),
        .position = peek().position,
    };
  }

  [[nodiscard]] auto remaining() const -> std::span<const Token> { return tokens_.subspan(index_); }

  private:
  std::span<const Token> tokens_;
  std::size_t index_{0};
};

[[nodiscard]] auto consume_optional_semicolon_and_eof(Cursor& cursor) -> SqlResult<void> {
  static_cast<void>(cursor.match_kind(TokenKind::semicolon));
  if (!cursor.at_end()) {
    return std::unexpected{cursor.fail("unexpected token '" + cursor.peek().text + "'")};
  }
  return {};
}

[[nodiscard]] auto parse_identifier(Cursor& cursor, std::string_view what)
    -> SqlResult<Identifier> {
  if (cursor.peek().kind != TokenKind::identifier) {
    return std::unexpected{cursor.fail("expected " + std::string{what})};
  }
  const auto& tok = cursor.advance();
  return Identifier{.name = tok.text, .position = tok.position};
}

[[nodiscard]] auto parse_literal(Cursor& cursor) -> SqlResult<Literal> {
  const auto& tok = cursor.peek();
  if (tok.kind == TokenKind::integer_literal) {
    std::int64_t value{0};
    const std::string_view text{tok.text};
    const auto parsed = std::from_chars(text.begin(), text.end(), value);
    if (static_cast<int>(parsed.ec) != 0 || parsed.ptr != text.end()) {
      return std::unexpected{cursor.fail("invalid integer literal '" + tok.text + "'")};
    }
    const auto pos = tok.position;
    static_cast<void>(cursor.advance());
    return Literal{.value = value, .position = pos};
  }
  if (tok.kind == TokenKind::decimal_literal) {
    auto text = tok.text;
    const auto pos = tok.position;
    static_cast<void>(cursor.advance());
    return Literal{.value = DecimalLiteral{.text = std::move(text)}, .position = pos};
  }
  if (tok.kind == TokenKind::string_literal) {
    auto text = tok.text;
    const auto pos = tok.position;
    static_cast<void>(cursor.advance());
    return Literal{.value = std::move(text), .position = pos};
  }
  if (tok.kind == TokenKind::keyword && tok.keyword == Keyword::true_) {
    const auto pos = tok.position;
    static_cast<void>(cursor.advance());
    return Literal{.value = true, .position = pos};
  }
  if (tok.kind == TokenKind::keyword && tok.keyword == Keyword::false_) {
    const auto pos = tok.position;
    static_cast<void>(cursor.advance());
    return Literal{.value = false, .position = pos};
  }
  if (tok.kind == TokenKind::keyword && tok.keyword == Keyword::null) {
    const auto pos = tok.position;
    static_cast<void>(cursor.advance());
    return Literal{.value = NullLiteral{}, .position = pos};
  }
  return std::unexpected{cursor.fail("expected literal value")};
}

[[nodiscard]] auto parse_create_table(Cursor& cursor) -> SqlResult<Statement> {
  if (!cursor.match_keyword(Keyword::table)) {
    return std::unexpected{cursor.fail("expected TABLE after CREATE")};
  }

  auto table = parse_identifier(cursor, "table name");
  if (!table) {
    return std::unexpected{table.error()};
  }
  if (!cursor.match_kind(TokenKind::left_paren)) {
    return std::unexpected{cursor.fail("expected '(' after table name")};
  }

  CreateTableStmt stmt{.table = std::move(*table), .columns = {}};
  while (true) {
    auto col_name = parse_identifier(cursor, "column name");
    if (!col_name) {
      return std::unexpected{col_name.error()};
    }
    auto type_name = parse_identifier(cursor, "column type");
    if (!type_name) {
      return std::unexpected{type_name.error()};
    }

    // Allow optional VARCHAR(n) length specifier without failing.
    if (cursor.match_kind(TokenKind::left_paren)) {
      if (cursor.peek().kind != TokenKind::integer_literal) {
        return std::unexpected{cursor.fail("expected integer length in type specifier")};
      }
      static_cast<void>(cursor.advance());
      if (!cursor.match_kind(TokenKind::right_paren)) {
        return std::unexpected{cursor.fail("expected ')' after type length")};
      }
    }

    bool primary_key = false;
    if (cursor.match_keyword(Keyword::primary)) {
      if (!cursor.match_keyword(Keyword::key)) {
        return std::unexpected{cursor.fail("expected KEY after PRIMARY")};
      }
      primary_key = true;
    }

    stmt.columns.push_back(CreateColumnDef{
        .name = std::move(*col_name),
        .type_name = std::move(*type_name),
        .primary_key = primary_key,
    });

    if (!cursor.match_kind(TokenKind::comma)) {
      break;
    }
  }

  if (!cursor.match_kind(TokenKind::right_paren)) {
    return std::unexpected{cursor.fail("expected ')' after column definitions")};
  }
  if (auto done = consume_optional_semicolon_and_eof(cursor); !done) {
    return std::unexpected{done.error()};
  }
  return Statement{std::move(stmt)};
}

[[nodiscard]] auto parse_insert(Cursor& cursor) -> SqlResult<Statement> {
  if (!cursor.match_keyword(Keyword::into)) {
    return std::unexpected{cursor.fail("expected INTO after INSERT")};
  }
  auto table = parse_identifier(cursor, "table name");
  if (!table) {
    return std::unexpected{table.error()};
  }

  InsertStmt stmt{.table = std::move(*table), .columns = {}, .rows = {}};

  if (cursor.match_kind(TokenKind::left_paren)) {
    while (true) {
      auto col = parse_identifier(cursor, "column name");
      if (!col) {
        return std::unexpected{col.error()};
      }
      stmt.columns.push_back(std::move(*col));
      if (!cursor.match_kind(TokenKind::comma)) {
        break;
      }
    }
    if (!cursor.match_kind(TokenKind::right_paren)) {
      return std::unexpected{cursor.fail("expected ')' after column list")};
    }
  }

  if (!cursor.match_keyword(Keyword::values)) {
    return std::unexpected{cursor.fail("expected VALUES in INSERT statement")};
  }

  while (true) {
    if (!cursor.match_kind(TokenKind::left_paren)) {
      return std::unexpected{cursor.fail("expected '(' before row values")};
    }
    std::vector<Literal> row;
    while (true) {
      auto literal = parse_literal(cursor);
      if (!literal) {
        return std::unexpected{literal.error()};
      }
      row.push_back(std::move(*literal));
      if (!cursor.match_kind(TokenKind::comma)) {
        break;
      }
    }
    if (!cursor.match_kind(TokenKind::right_paren)) {
      return std::unexpected{cursor.fail("expected ')' after row values")};
    }
    stmt.rows.push_back(std::move(row));
    if (!cursor.match_kind(TokenKind::comma)) {
      break;
    }
  }

  if (auto done = consume_optional_semicolon_and_eof(cursor); !done) {
    return std::unexpected{done.error()};
  }
  return Statement{std::move(stmt)};
}

[[nodiscard]] auto parse_delete(Cursor& cursor) -> SqlResult<Statement> {
  if (!cursor.match_keyword(Keyword::from)) {
    return std::unexpected{cursor.fail("expected FROM after DELETE")};
  }
  auto table = parse_identifier(cursor, "table name");
  if (!table) {
    return std::unexpected{table.error()};
  }

  DeleteStmt stmt{.table = std::move(*table), .where = nullptr};
  if (cursor.peek().kind == TokenKind::keyword && cursor.peek().keyword == Keyword::where) {
    // Reuse the LL(1) SELECT parser on a synthetic `SELECT * FROM <table> <where...>` stream
    // so WHERE expressions share identical grammar and precedence rules.
    const auto rest = cursor.remaining();
    std::vector<Token> synthetic;
    synthetic.reserve(rest.size() + 4);
    synthetic.emplace_back(TokenKind::keyword, "select", stmt.table.position, Keyword::select);
    synthetic.emplace_back(TokenKind::star, "*", stmt.table.position);
    synthetic.emplace_back(TokenKind::keyword, "from", stmt.table.position, Keyword::from);
    synthetic.emplace_back(TokenKind::identifier, stmt.table.name, stmt.table.position);
    for (const auto& tok : rest) {
      synthetic.push_back(tok);
    }
    auto parsed = parse_select_ll1(synthetic);
    if (!parsed) {
      return std::unexpected{parsed.error()};
    }
    stmt.where = std::move(parsed->where);
    return Statement{std::move(stmt)};
  }

  if (auto done = consume_optional_semicolon_and_eof(cursor); !done) {
    return std::unexpected{done.error()};
  }
  return Statement{std::move(stmt)};
}

[[nodiscard]] auto parse_tx(Cursor& cursor, TxStmtKind kind, SourcePosition pos)
    -> SqlResult<Statement> {
  if (kind == TxStmtKind::begin && cursor.peek().kind == TokenKind::identifier &&
      cursor.peek().text == "transaction") {
    static_cast<void>(cursor.advance());
  }
  if (auto done = consume_optional_semicolon_and_eof(cursor); !done) {
    return std::unexpected{done.error()};
  }
  return Statement{TxStmt{.kind = kind, .position = pos}};
}

}  // namespace

auto parse_statement(std::span<const Token> tokens) -> SqlResult<Statement> {
  if (tokens.empty() || tokens.front().kind == TokenKind::end_of_input) {
    return std::unexpected{SqlError{
        .sqlstate = std::string{syntax_sqlstate},
        .message = "empty SQL statement",
        .position = tokens.empty() ? SourcePosition{} : tokens.front().position,
    }};
  }

  const auto& first = tokens.front();
  if (first.kind == TokenKind::keyword && first.keyword == Keyword::select) {
    auto select = parse_select_ll1(tokens);
    if (!select) {
      return std::unexpected{select.error()};
    }
    return Statement{std::move(*select)};
  }

  Cursor cursor{tokens};
  if (cursor.match_keyword(Keyword::create)) {
    return parse_create_table(cursor);
  }
  if (cursor.match_keyword(Keyword::insert)) {
    return parse_insert(cursor);
  }
  if (cursor.match_keyword(Keyword::delete_)) {
    return parse_delete(cursor);
  }
  if (cursor.match_keyword(Keyword::begin)) {
    return parse_tx(cursor, TxStmtKind::begin, first.position);
  }
  if (cursor.match_keyword(Keyword::commit)) {
    return parse_tx(cursor, TxStmtKind::commit, first.position);
  }
  if (cursor.match_keyword(Keyword::rollback)) {
    return parse_tx(cursor, TxStmtKind::rollback, first.position);
  }

  return std::unexpected{cursor.fail("unexpected statement starting with '" + first.text + "'")};
}

}  // namespace kravidb::sql
