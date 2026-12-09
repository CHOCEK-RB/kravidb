/// \file
/// \brief Public prelude of the kravidb storage engine.
///
/// Re-exports the contracts and implementations so a consumer only needs
/// `import kravidb;`.

export module kravidb;

/// \brief Packed row locator (`RowID`, `RowLocation`).
export import storage.row_id;

/// \brief Binary tuple encoding (`Tuple`, `Field`, `FieldType`).
export import storage.tuple;

/// \brief Index contract (`Index`).
export import index.index;

/// \brief B-tree implementation (`BTree`).
export import index.btree;

/// \brief Relation file contract (`RelationFile`).
export import storage.relation_file;

/// \brief File-backed relation storage with segments (`FileRelationFile`).
export import storage.file_relation_file;

/// \brief 8 KiB page layout (`Page`, `PageHeader`, `ItemId`).
export import storage.page;

/// \brief Page source contract and adapters (`PageSource`, `MemoryPageSource`).
export import storage.page_source;

/// \brief Append-only heap of tuples over a buffer pool (`HeapFile`).
export import storage.heap_file;

/// \brief Minimal table catalog loaded from TSV (`TableCatalog`, `TableMeta`).
export import storage.table_catalog;

/// \brief Buffer pool contract (`BufferPool`, `PageGuard`, `BufferTag`).
export import storage.buffer_pool;

/// \brief WAL contract and no-op adapter (`Wal`, `NoopWal`).
export import storage.wal;

/// \brief SQL source position (`SourcePosition`).
export import sql.source;

/// \brief SQL error value and result alias (`SqlError`, `SqlResult`).
export import sql.error;

/// \brief SQL abstract syntax tree (`SelectStmt`, `Expr`, `Literal`).
export import sql.ast;

/// \brief SQL tokens and lexer (`Token`, `TokenKind`, `Keyword`).
export import sql.lexer;

/// \brief SELECT LL(1) parser with SDT (`parse_select_ll1`, `validate_select`).
export import sql.select_ll1;

/// \brief SELECT parser entry point (`parse`, `parse_tokens`).
export import sql.parser;

/// \brief Typed SELECT plan for the minimal catalog (`SelectPlan`, `SelectExpr`).
export import sql.select_query;

/// \brief Semantic analysis of SELECT against the minimal catalog (`analyze_select`).
export import sql.select_analyzer;

/// \brief Disk executor for typed SELECT plans (`Executor`, `ResultSet`).
export import execution.executor;

/// \brief Text protocol shared by the server and the client (`handle_command`).
export import network.protocol;

/// \brief Concurrent TCP database server (`Server`, `ServerConfig`).
export import network.server;

/// \brief Interactive TCP database client (`run_client`).
export import network.client;
