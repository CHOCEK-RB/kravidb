/// \file
/// \brief Unified SQL parser for SELECT, CREATE TABLE, INSERT, DELETE and TX statements.

export module sql.statement_parser;

import std;
export import sql.ast;
export import sql.error;
export import sql.lexer;

export namespace kravidb::sql {

/// \brief Parses a tokenized SQL statement into a `Statement` AST variant.
///
/// `SELECT` delegates to the LL(1) parser (`sql.select_ll1`); `CREATE TABLE`,
/// `INSERT INTO ... VALUES ...`, `DELETE FROM ... [WHERE ...]`, and
/// `BEGIN`/`COMMIT`/`ROLLBACK` are parsed directly.
[[nodiscard]] auto parse_statement(std::span<const Token> tokens) -> SqlResult<Statement>;

}  // namespace kravidb::sql
