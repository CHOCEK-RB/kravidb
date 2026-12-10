<div align="center">
  <img src="./assets/banner.svg" alt="kravidb" width="100%">

  <br><br>

  <a href="https://en.cppreference.com/w/cpp/23"><img src="https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++23"></a>
  <a href="https://xmake.io"><img src="https://img.shields.io/badge/build-xmake-2563EB?style=flat-square&logo=xmake&logoColor=white" alt="xmake"></a>
  <a href="https://clang.llvm.org/"><img src="https://img.shields.io/badge/clang-22-38BDF8?style=flat-square&logo=llvm&logoColor=white" alt="Clang 22"></a>
  <a href="https://github.com/CHOCEK-RB/kravidb/actions/workflows/ci.yml"><img src="https://github.com/CHOCEK-RB/kravidb/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <img src="https://img.shields.io/badge/tests-110%20passed-brightgreen?style=flat-square" alt="Tests">
  <img src="https://img.shields.io/badge/version-0.1.0-22D3EE?style=flat-square" alt="Version 0.1.0">
</div>

<br>

## Qué es kravidb

kravidb es un motor de consultas SQL de solo lectura construido desde cero para el curso de
Estructuras de Datos y Algoritmos. Implementa el camino completo de un `SELECT`:

```text
catalog.tsv -> Lexer -> Parser LL(1) -> Analizador semántico
            -> Ejecutor sobre páginas en disco -> Servidor TCP -> db_client
```

No hay `INSERT`, `UPDATE` ni `DELETE` por SQL. Los datos se generan con `seed` y se leen desde
archivos de páginas de 8 KiB.

## Componentes

- **Storage**: página de 8 KiB con slot directory, archivo de relación segmentado, buffer pool con
  pin/dirty/clock sweep y `HeapFile` que serializa tuplas.
- **Índice**: B-Tree CLRS con grado `t`, split, búsqueda, `bulk_insert` y estadísticas de altura y
  splits. Se construye en memoria para la demo y el benchmark.
- **SQL**: lexer del subconjunto `SELECT`, parser predictivo LL(1) con traza, AST tipado,
  analizador semántico contra el catálogo y ejecutor de proyección/filtro.
- **Red**: protocolo de texto por líneas, servidor concurrente con un hilo por cliente y cliente
  TUI con colores, tabla alineada y errores etiquetados por módulo (`sql.lexer`,
  `sql.select_ll1`, `sql.select_analyzer`, `execution.executor`, `network.protocol`).
- **Catálogo**: `catalog.tsv`, sin catálogo de sistema ni transacciones.

## Requisitos

- `clang++` 17+ (CI y desarrollo usan clang-22)
- `xmake` 2.8+
- `clang-format` y `clang-tidy` 17+

## Inicio rápido

```bash
xmake -y
xmake run seed /tmp/kravidb-data 1000
xmake run db_server /tmp/kravidb-data 5432
```

Si el puerto 5432 ya está ocupado (por ejemplo por PostgreSQL), usá otro:

```bash
xmake run db_server /tmp/kravidb-data 5433
xmake run db_client 127.0.0.1 5433
```

En otra terminal:

```bash
xmake run db_client 127.0.0.1 5432
```

Ejemplos dentro del cliente:

```text
kravidb> PING
OK|PONG
<EOF>
kravidb> SUMA|2|3
OK|5
<EOF>
kravidb> SELECT nombre, promedio FROM estudiantes WHERE edad >= 25 AND activo = true;
OK|rows=300|ms=33.270
nombre|promedio
Ana|...
<EOF>
```

## Datos de ejemplo

`seed` crea tres tablas con 1000 filas cada una y un `catalog.tsv`:

| Tabla | Columnas |
| --- | --- |
| `estudiantes` | `id INT PK`, `nombre VARCHAR`, `edad INT`, `promedio FLOAT`, `activo BOOLEAN` |
| `cursos` | `id INT PK`, `nombre VARCHAR`, `creditos INT` |
| `inscripciones` | `id INT PK`, `estudiante_id INT`, `curso_id INT`, `nota FLOAT` |

Formato del catálogo:

```text
tabla<TAB>relation<TAB>columna:TIPO[:pk]...
```

Tipos: `INT`, `FLOAT`, `VARCHAR`, `BOOLEAN`. El archivo de cada tabla es `data/<relation>`.

## Protocolo

- Cada comando es una línea terminada en `\n`.
- Cada respuesta termina con `<EOF>\n`.
- `PING` -> `OK|PONG`
- `SUMA|a|b` -> `OK|suma`
- `HELP` -> ayuda de comandos
- `TABLES` -> tablas y columnas del catálogo
- `DESCRIBE <tabla>` -> columnas, tipos y PK
- `DATA <tabla> [n]` -> primeras `n` filas, 10 por defecto
- `SALIR` -> `OK|Sesion finalizada`
- SQL -> `OK|rows=N|ms=X.XXX`, cabecera de columnas, filas y `<EOF>`.
- Errores -> `ERROR|fase|linea:columna|mensaje` con fase `lexical`, `syntax`, `semantic`,
  `execution` o `protocol`.

## TUI gráfica

`db_tui` es la interfaz FTXUI de pantalla completa: panel de control, entrada SQL, tabla de
resultados, barra de estado y paneles plegables de depuración con el protocolo crudo y el estado
de la sesión.

```bash
xmake run db_tui 127.0.0.1 5433
```

## Cliente ANSI

`db_client` usa colores ANSI si la salida es una terminal y no existe `NO_COLOR`. El prompt es
magenta, las tablas tienen cabecera cian, los resultados verdes y los errores rojos. Cada error
muestra su fase y el módulo que lo produjo:

```text
✖ [ANALIZADOR · sql.select_analyzer]  línea 1:8
  column 'nope' does not exist in table 'estudiantes'
```

## Verificación

```bash
xmake check
xmake test
xmake lint
```

`xmake lint` es la puerta de merge: clang-format, build y clang-tidy. CI ejecuta lint, tests en
debug y release, `seed` y un smoke test TCP.

Benchmark de Index Scan contra Full Scan:

```bash
xmake f -c -m release
xmake run benchmarks
xmake run benchmarks --benchmark_filter=1000/
```

Mide latencia, páginas por operación, accesos al índice y speedup sobre `HeapFile` real. Los
números de debug no son representativos.

## Estructura

```text
src/
  storage/   page, page_source, relation_file, buffer_pool, heap_file,
             tuple, row_id, table_catalog, wal (Noop)
  index/     btree, btree_node, index contract
  sql/       source, error, ast, lexer, select_ll1, select_query, select_analyzer
  execution/ executor
  network/   protocol, server, client
apps/
  seed/       genera datos y construye índices de demo
  db_server/  servidor TCP
  db_client/  cliente interactivo
benchmarks/   Index Scan vs Full Scan
tests/        GoogleTest
```

## Limitaciones conocidas

- El servidor ejecuta `SELECT` con **SeqScan**; el B-Tree se usa en `seed` y en el benchmark.
- El índice no se persiste: se reconstruye al generar los datos.
- No hay `INSERT`/`UPDATE`/`DELETE`, transacciones, WAL real ni catálogo de sistema.
- El buffer pool se conserva con `NoopWal` para la demo de la Fase 1.

## Documentación

- `AGENTS.md`: comandos, estilo y reglas de contribución.
- `docs/`: documentación generada con `xmake docs`.
- El informe de arquitectura y decisiones vive en el contexto local `.agents/` y no se versiona.
