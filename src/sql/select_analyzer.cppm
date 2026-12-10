/// \file
/// \brief Semantic analysis of the SELECT subset against a table catalog.

export module sql.select_analyzer;

import std;
export import sql.ast;
export import sql.error;
export import sql.select_query;
export import storage.table_catalog;

export namespace kravidb::sql {

/// \brief Resolves table and columns, expands `*`, and types the WHERE tree.
[[nodiscard]] auto analyze_select(const SelectStmt& statement, const storage::TableCatalog& catalog)
    -> SqlResult<SelectPlan>;

}  // namespace kravidb::sql
