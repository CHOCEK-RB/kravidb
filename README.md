<div align="center">
  <img src="./assets/banner.svg" alt="kravidb" width="100%">

  <br><br>

  <a href="https://en.cppreference.com/w/cpp/23"><img src="https://img.shields.io/badge/C%2B%2B-23-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++23"></a>
  <a href="https://xmake.io"><img src="https://img.shields.io/badge/build-xmake-2563EB?style=flat-square" alt="xmake"></a>
  <a href="https://clang.llvm.org/"><img src="https://img.shields.io/badge/clang-22-38BDF8?style=flat-square&logo=llvm&logoColor=white" alt="Clang 22"></a>
  <a href="https://github.com/CHOCEK-RB/kravidb/actions/workflows/ci.yml"><img src="https://github.com/CHOCEK-RB/kravidb/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <img src="https://img.shields.io/badge/tests-374%20passed-brightgreen?style=flat-square" alt="Tests">
  <img src="https://img.shields.io/badge/version-0.1.0-22D3EE?style=flat-square" alt="Version 0.1.0">

  <br><br>

  <p><i>Un motor de base de datos desarrollado desde cero para el curso de Estructuras de Datos y Algoritmos.</i></p>

  <a href="#-sobre-el-proyecto">Sobre el proyecto</a> &nbsp;•&nbsp;
  <a href="#-inicio-rápido">Inicio rápido</a> &nbsp;•&nbsp;
  <a href="#-árbol-b-y-grado-t">Árbol B & Grado t</a> &nbsp;•&nbsp;
  <a href="#-visualizador-web-y-api">Visualizador & API</a> &nbsp;•&nbsp;
  <a href="#-analizador-léxico-sql">Lexer SQL</a> &nbsp;•&nbsp;
  <a href="#-pruebas-y-benchmarks">Pruebas & Benchmarks</a> &nbsp;•&nbsp;
  <a href="#-estructura">Estructura</a> &nbsp;•&nbsp;
  <a href="#-calidad-de-código">Calidad de código</a> &nbsp;•&nbsp;
  <a href="#-flujo-de-trabajo">Flujo de trabajo</a>
</div>

<br>

---

## 📖 Sobre el proyecto

**kravidb** es un motor de base de datos que se construye paso a paso, implementando desde adentro los componentes de una base de datos real: el **motor de almacenamiento**, el manejo de **páginas** en disco, la **indexación** y la ejecución de **consultas**.

El proyecto aprovecha lo más moderno de **C++23** —incluyendo **módulos** y la librería estándar importada con `import std;`— para lograr un código limpio, de compilación rápida y fácil de mantener.

<br>

## ✨ Características

<table>
  <tr>
    <td width="50%" valign="top">

  🧩 **Arquitectura modular**  
  Basada en módulos de C++23 (`.cppm`), sin cabeceras heredadas.

  💾 **Motor de almacenamiento**  
  Páginas ranuradas (*slotted pages*) de 4KB con buffer contiguo en memoria.

  🌳 **Índice Árbol B (CLRS)**  
  Búsqueda balanceada $O(\log n)$ y división proactiva en inserciones masivas.

  ⚡ **Compilación moderna**  
  Con [xmake](https://xmake.io): sin `Makefile` ni `CMake`.

   </td>
    <td width="50%" valign="top">

  🛡️ **Seguridad de memoria**  
  AddressSanitizer y UBSan activos en modo debug.

  🎯 **Calidad garantizada**  
  `clang-format`, `clang-tidy` y CI automático en cada commit.

  🔍 **Cero descuidos**  
  Los *warnings* se tratan como errores (`-Wall -Werror`).

  🖥️ **Visualizador interactivo**  
  Inspección en vivo del árbol B, métricas y volcado hexadecimal de páginas.

   </td>
  </tr>
</table>

<br>

## 🛠️ Stack tecnológico

| Herramienta | Versión | Propósito |
|:---|:---:|:---|
| **C++** | `23` | Lenguaje principal — módulos y `std` importado |
| **Clang** | `17+ / 22` | Compilador de desarrollo y CI |
| **xmake** | `2.8+` | Sistema de construcción |
| **clang-format** | `17+` | Formateo automático del código |
| **clang-tidy** | `17+` | Análisis estático |
| **GoogleTest** | `1.15+` | Suite de pruebas unitarias automatizadas |
| **Google Benchmark** | `1.8+` | Micro-benchmarking de operaciones de almacenamiento |
| **FTXUI** | `7.0.3` | Interfaz de terminal del visor de tokens SQL |
| **Bun** | `1.0+` | Bundler y entorno para el visualizador web |

<br>

## 🚀 Inicio rápido

> [!NOTE]
> Necesitas **clang++ 17+**, **xmake 2.8+**, **clang-format 17+** y **clang-tidy 17+** instalados.

```bash
# Clonar el repositorio
git clone https://github.com/CHOCEK-RB/kravidb.git
cd kravidb

# Compilar el proyecto
xmake

# Ejecutar el binario
xmake run kravidb
```

<div align="center">

**Salida esperada**

</div>

```console
Booting: Starting kravidb storage engine v0.1.0
StorageEngine initialized with 4096-byte pages and BTree degree 64.
```

<br>

## 🔤 Analizador léxico SQL

`apps/sql_lexer` es un visor de tokens independiente del motor. Recibe una sentencia SQL,
la tokeniza con `kravidb::sql::tokenize` y muestra cada token con su categoría, lexema,
posición y offset. No ejecuta consultas ni valida tablas o columnas.

### Uso

```bash
# Compilar el visor
xmake build kravidb_lexer

# TUI interactiva (stdin es una terminal)
xmake run kravidb_lexer

# Tokenizar un archivo
xmake run kravidb_lexer --file consulta.sql

# Tokenizar stdin (modo estático, sin TUI)
printf "SELECT 1;" | xmake run kravidb_lexer
```

### Reglas léxicas

| Aspecto | Regla |
|:---|:---|
| Mayúsculas | Palabras reservadas e identificadores sin comillas son ASCII *case-insensitive*; el lexer normaliza a minúsculas. La columna `LEXEME` muestra el texto original del fuente. |
| Identificadores | Empiezan con letra ASCII o `_`; continúan con letras, dígitos o `_`. Longitud máxima: 63 bytes. |
| Espacios | Espacio, tabulador, salto de línea, retorno de carro, form feed y vertical tab se ignoran. |
| Enteros | Dígitos con signo `-` opcional. |
| Decimales | Un punto seguido de al menos un dígito. Se conserva el texto exacto. |
| Cadenas | Comillas simples; `''` representa una comilla. Pueden ocupar varias líneas. NUL no es válido. |
| Operadores | `=`, `<>`, `!=`, `<`, `<=`, `>`, `>=`. `!` solo no es válido. |
| Puntuación | `,`, `;`, `(`, `)`, `*`. |
| Comentarios | No soportados; `--` y `/* ... */` producen un error léxico. |
| Caracteres inválidos | Cualquier carácter fuera de las reglas anteriores produce `SQLSTATE 42601` con su posición. |

### Tokens

| Categoría | Ejemplos |
|:---|:---|
| `KEYWORD` | `SELECT`, `FROM`, `WHERE`, `AND`, `OR` |
| `IDENTIFIER` | `users`, `id`, `name_2` |
| `INTEGER` | `42`, `-7` |
| `DECIMAL` | `3.14`, `-0.5` |
| `STRING` | `'ada'`, `'it''s'` |
| `EQUAL`, `NOT_EQUAL`, `LESS`, `LESS_EQUAL`, `GREATER`, `GREATER_EQUAL` | `=`, `<>`/`!=`, `<`, `<=`, `>`, `>=` |
| `COMMA`, `LPAREN`, `RPAREN`, `STAR`, `SEMICOLON` | `,`, `(`, `)`, `*`, `;` |
| `EOF` | Final de la entrada |

`EOF` es un token centinela distinto del punto y coma: el `;` se clasifica como
`SEMICOLON` y `EOF` se agrega después, incluso si la sentencia no termina en `;`. La tabla
muestra ambas filas y el flujo resumido termina con `<EOF>`.

Palabras reservadas: `add`, `alter`, `and`, `bigint`, `boolean`, `column`, `create`, `decimal`,
`delete`, `drop`, `exists`, `false`, `float`, `from`, `if`, `index`, `insert`, `int`, `int8`,
`integer`, `into`, `is`, `key`,
`not`, `null`, `numeric`, `or`, `primary`, `select`, `set`, `table`, `text`, `unique`,
`true`, `update`, `values`, `varchar`, `where`.

`INT` e `INTEGER` son alias de `BIGINT`. `FLOAT` y `BOOLEAN` son tipos
declarables; `TRUE` y `FALSE` son literales booleanos.

### Posiciones y errores

`Token::position` es un offset de byte en base 1. La aplicación lo convierte a
`línea:columna` para mostrarlo; `EOF` apunta a `tamaño + 1`. El lexer es todo o nada: ante
un error no devuelve un vector parcial de tokens. La salida muestra `SQLSTATE`, mensaje,
línea, columna y un `^` bajo el carácter problemático. En modo estático un error léxico
termina con código `1`; los errores de uso o de archivo terminan con `2`.

Las pruebas del analizador (26 casos de lexer dentro de la suite SQL) se ejecutan con:

```bash
xmake test
```

<br>

## Análisis sintáctico de SELECT (LL(1) + SDT)

El recorrido de una consulta es `texto → lexer → tokens → LL(1)+SDT → AST →
analyzer`. Solo las sentencias que empiezan con `SELECT` pasan por el motor
LL(1); `INSERT`, `UPDATE`, `DELETE`, `CREATE`, `DROP` y `ALTER` conservan el
parser recursivo.

`kravidb::sql::parse_select_ll1(tokens)` analiza exactamente un `SELECT`, con `;`
opcional y un token final `end_of_input`, y construye su `SelectStmt` en la misma
pasada mediante una traducción dirigida por la sintaxis (SDT) S-atribuida: al
expandir una producción se apila un marcador de reducción debajo de su lado
derecho, los terminales reconocidos empujan su token a una pila de valores y, al
desapilar el marcador, se ejecuta la acción semántica de la producción. No hay
una segunda pasada: el AST sale directamente del LL(1). `validate_select(tokens)`
sigue disponible como envoltorio que solo acepta o rechaza.

La gramática está representada como datos en `src/sql/select_ll1.cpp`:

```text
statement      → SELECT targets FROM table where_opt semicolon_opt EOF
targets        → * | target targets_tail
target         → identifier
targets_tail   → , target targets_tail | ε
table          → identifier
where_opt      → WHERE expr | ε
expr           → and_expr or_tail
or_tail        → OR and_expr or_tail | ε
and_expr       → predicate and_tail
and_tail       → AND predicate and_tail | ε
predicate      → primary predicate_tail
predicate_tail → comparison primary | IS not_opt NULL | ε
not_opt        → NOT | ε
primary        → ( expr ) | identifier | literal
literal        → integer | decimal | string | NULL | TRUE | FALSE
comparison     → = | <> | < | <= | > | >=
semicolon_opt  → ; | ε
```

`!=` y `<>` comparten token. La tabla `M[no terminal, siguiente terminal]` se
construye con FIRST/FOLLOW y detección de conflictos. Los terminales distinguen
`TokenKind` y `Keyword`, porque todas las palabras reservadas comparten categoría.
El motor usa una pila explícita, sin recursión, y ofrece un callback opcional de
traza:

```cpp
auto select = kravidb::sql::parse_select_ll1(tokens, [](const auto& step) {
  // step.action: expand, match, accept o error.
  // step.token_index, step.stack_size y step.production permiten seguir el análisis.
});
// select: SqlResult<SelectStmt>, listo para el analyzer.
```

Los marcadores del SDT no aparecen en la traza: `step.stack` solo contiene
símbolos de la gramática. Las listas conservan el orden del texto y `AND`/`OR` se
asocian a la izquierda. La tabla producción → acción está en
[`parser_ll1/GRAMMAR.md`](parser_ll1/GRAMMAR.md).

### Tipos en el análisis semántico

El analyzer resuelve los OIDs `int8`, `varchar`, `numeric`, `float8` y `bool`
del catálogo a los tipos SQL `bigint`, `varchar`, `decimal`, `float` y `boolean`.
Las comparaciones numéricas admiten promoción implícita
`BIGINT → DECIMAL → FLOAT`; el árbol tipado conserva el tipo original de cada
operando. `BOOLEAN` solo es comparable con `BOOLEAN`, salvo `NULL`, que es
compatible con cualquier tipo. `WHERE`, `AND` y `OR` requieren booleanos o `NULL`.

Por ejemplo, `weight > 3`, `weight > 3.5` y `active = TRUE` son válidos si
`weight` es FLOAT y `active` es BOOLEAN. `name > 3` (con `name` VARCHAR) y
`active AND weight` fallan con SQLSTATE `42804`.

Este soporte se limita a metadatos y análisis: los valores FLOAT/BOOLEAN todavía
no tienen encoding de filas ni soporte de executor/API. `RelCache` puede
representar sus esquemas, pero estos no validan tuplas físicas de esos tipos.
Los catálogos nuevos incluyen ambos tipos en `kd_type`; abrir un catálogo antiguo
sin esas entradas produce `XX001`, sin migrarlo ni reescribirlo automáticamente.

### Política de proyecciones repetidas

La lista explícita de `SELECT` **rechaza**, no advierte, columnas repetidas.
Después de resolver cada nombre se comprueba su `attnum`: `SELECT id, id FROM t`
y `SELECT ID, id FROM t` fallan con SQLSTATE `42701` en la segunda aparición.
`SELECT id, name FROM t` y `SELECT * FROM t` siguen siendo válidos. Los nombres
se resuelven de izquierda a derecha antes de detectar duplicados, por lo que
`SELECT nope, nope FROM t` devuelve `42703` si `nope` no existe.
El parser ya rechaza mezclar `*` con columnas explícitas.

### Vista semántica en terminal

`apps/sql_semantic` es un visor FTXUI del resultado del analyzer. Muestra el
catálogo demo, el AST decorado con tipos y posiciones, y la resolución de cada
columna a su `attnum`. No ejecuta la consulta: solo resuelve metadatos y tipos.

```bash
# TUI interactiva
xmake build kravidb_semantic
xmake run kravidb_semantic

# AST decorado por consola; exit 1 si hay error léxico, sintáctico o semántico
xmake run kravidb_semantic --print --query "SELECT * FROM students;"
```

La TUI usa un catálogo en memoria con `students`, `courses` y `enrollments`;
las columnas cubren `BIGINT`, `VARCHAR`, `FLOAT` y `BOOLEAN`. Teclas: `e` o `/`
para editar, `Enter` para analizar, `d` para el siguiente demo y `q` para salir.
En terminales angostas se ocultan las posiciones; `--print` siempre las incluye.
La descripción completa está en [`semantic_analyzer/README.md`](semantic_analyzer/README.md).

## 🌳 Árbol B y Grado $t$

### Planner de lectura

`sql.planner::plan_select` recibe un `Query` ya analizado, estadísticas de páginas
y tuplas, y descriptores de índices **publicados y utilizables** proporcionados
por el dueño del almacenamiento. Devuelve un plan diagnóstico
`Projection -> Filter -> SeqScan|IndexScan` con costos y filas estimadas;
`explain_plan` lo presenta como texto (no como SQL).

Solo se usan comparaciones de igualdad/rango sobre el primer atributo del índice,
entre columnas y constantes BIGINT/VARCHAR del mismo tipo. Se normalizan
comparaciones invertidas y se conservan los filtros completos para revalidación.
No se extraen condiciones parciales de `OR`, `<>`, NULL ni coerciones DECIMAL.
Un índice declarado en el catálogo no implica por sí solo un índice físico.
La conexión con índices durables depende de #45; este módulo no ejecuta scans.

El modelo usa costo secuencial de página 1, página aleatoria 4 y CPU por tupla
0.01. La selectividad de igualdad única es `1/N`, la no única `0.01`, y la de
rango `1/3`. Son estimaciones, no mediciones; una tabla pequeña puede favorecer
`SeqScan` incluso cuando existe índice.
### Scan de heap publicado (read-only)

`storage.heap_scan` expone `HeapScan` sobre `BufferPool` y `PageSource`.
`next()` devuelve un `TupleTableSlot` dueño de sus valores (`BIGINT`, `VARCHAR`,
`DECIMAL` exacto y `NULL`), con header y TID físico. El slot sigue siendo válido
después de liberar o reemplazar la página del buffer.

El scan recorre bloques y slots en orden físico, omite páginas vacías y entradas
`unused`/`dead`, valida checksum y layout, y toma locks compartidos. Su contrato
es una generación **publicada e inmutable** durante todo el recorrido; no
implementa snapshots MVCC ni permite inferir el estado de transacciones.
Rechaza redirects o `t_xmax != 0` con `0A000`, y tuplas malformadas o cuyo
`t_ctid` no apunta a sí mismo con `XX001`. Los slots son base cero.

`HeapScan::stats()` cuenta solicitudes de páginas al buffer, items examinados
y filas devueltas. Las solicitudes no se presentan como lecturas físicas:
los hits/misses reales están en `BufferPool::stats()`. El loader de generaciones
se integrará con este contrato cuando esté disponible (#43).

El índice implementa un Árbol B conforme a la especificación clásica de Cormen, Leiserson, Rivest y Stein (**CLRS**), parametrizado por su grado mínimo $t \ge 2$:

- Cada nodo interno contiene entre $t - 1$ y $2t - 1$ claves ordenadas, y entre $t$ y $2t$ punteros a hijos.
- **Grado por defecto ($t = 64$):**
  1. **Capacidad de nodo:** Almacena entre 63 y 127 claves de tipo `int64_t` y hasta 128 punteros por nodo.
  2. **Alineación y caché:** Un nodo de $t=64$ agrupa claves y punteros en bloques contiguos de memoria que aprovechan las líneas de caché de CPU (L1/L2/L3) y el tamaño típico de bloque de almacenamiento secundario.
  3. **Profundidad mínima del árbol:** Para un volumen masivo de $1\,000\,000$ de registros, la altura máxima del árbol no excede $h \le \lceil \log_{64}(10^6) \rceil \approx 3$. Esto garantiza que cualquier búsqueda por clave concluye en como máximo 3 saltos de nodo ($< 150 \text{ ns}$).
  4. **Grado dinámico en visualización:** La API arranca en $t = 2$ para que el visualizador muestre divisiones y permite reconfigurarlo entre $t = 2$ y $t = 64$; $t = 64$ es el default del índice en producción.

<br>

## 🌐 Visualizador Web y API

`kravidb_api` expone el motor de almacenamiento mediante HTTP con [cpp-httplib](https://github.com/yhirose/cpp-httplib) y monta el visualizador web interactivo en Svelte para operar en un único puerto (**8080**):

```bash
# 1. Compilar los archivos estáticos del frontend (requiere Bun)
cd web && VITE_USE_MOCK=false bun run build && cd ..

# 2. Iniciar el servidor API y visualizador en un único origen
xmake run kravidb_api 8080
```

Abre [http://localhost:8080](http://localhost:8080) en el navegador para interactuar con el motor en tiempo real.

### Rutas principales de la API REST

#### Inspección de páginas físicas (sin seeds ni mocks)

Para inspeccionar una carpeta **ya publicada e inmutable** que contiene archivos
de relaciones (`17000`, `17000.1`, etc.), inicia el servidor con
`KRAVIDB_PAGE_ROOT` apuntando a esa carpeta. En PowerShell:

```powershell
$env:KRAVIDB_PAGE_ROOT = "C:\ruta\generacion-publicada"
xmake run kravidb_api 8080
```

En este modo, `/api/v1/health` y `/api/v1/config` informan
`mode: "readonly_pages"`, `data_dir` y `page_size: 8192`.
`GET /api/v1/pages/0?relation=17000` devuelve el bloque **base cero** con su
`pd_lsn`, checksum, header, items y todos sus bytes en `raw_hex`. Una relación
o página ausente devuelve 404; IDs inválidos 400; corrupción de página 500
con `XX001`. No se crean archivos ni se cargan filas demo. Las rutas de
escritura y del visualizador legado quedan deshabilitadas para no mezclar datos.

Esto inspecciona archivos publicados, no ensambla una base ni hace recovery.
La selección automática de la generación activa corresponde a #52.
Sin la variable se conserva el visualizador legado en memoria, cuyo LSN es
ahora `0` (sin WAL asignado), nunca un valor sintético derivado del ID.
Para volver al demo en PowerShell: `Remove-Item Env:KRAVIDB_PAGE_ROOT`.

| Método | Ruta | Descripción |
|:---|:---|:---|
| `GET` | `/api/v1/health` | Comprobación de estado del servicio |
| `GET` | `/api/v1/config` | Configuración actual (grado $t$, tamaño de página) |
| `POST` | `/api/v1/config` | Modifica el grado $t$ y reconstruye el árbol dinámicamente |
| `GET` | `/api/v1/btree` | Jerarquía completa de nodos y claves para renderizado |
| `POST` | `/api/v1/btree/insert` | Inserción de tupla: `{"key": 42, "payload": "..."}` |
| `GET` | `/api/v1/btree/search?key=42` | Traza del recorrido en el árbol e índices consultados |
| `GET` | `/api/v1/page/:id` | Volcado hexadecimal y directorio de ranuras de la página `:id` |
| `POST` | `/api/v1/reset` | Reinicia y re-siembra el motor de almacenamiento |

<br>

## 🧪 Pruebas y Benchmarks

### Pruebas automatizadas (GoogleTest)

La suite de pruebas contiene **374 casos automatizados** cubriendo desbordamiento de nodos, división de raíz, inserciones masivas ($10^4$ y $10^5$ claves), integridad de `RowID`, serialización de tuplas, validación de esquemas y rutas de la API con AddressSanitizer y UndefinedBehaviorSanitizer:

```bash
# Ejecutar la suite completa de pruebas unitarias
xmake test

# Para ver el detalle paso a paso de cada caso
./build/linux/x86_64/debug/kravidb_tests
```

### Benchmarks (Index Scan vs Full Table Scan)

El arnés comparativo en [`benchmarks/benchmark.cpp`](benchmarks/benchmark.cpp) evalúa el rendimiento sobre conjuntos sintéticos de datos ($N = 10^3 \dots 10^6$ registros):

```bash
# Reconfigurar en modo release (sin sanitizers que distorsionen la latencia)
xmake f -c -m release
xmake run benchmarks
```

**Resultado representativo ($N = 1\,000\,000$ registros):**
- **Index Scan (`Table::find_by_index`):** $\sim 132 \text{ ns/op}$ con $O(\log N)$ accesos a nodo.
- **Full Table Scan (`Table::scan_all`):** $\sim 5.2 \text{ ms/op}$ con $O(N)$ lecturas secuenciales de páginas.
- **Aceleración:** El índice B-Tree es aproximadamente **$40\,000 \times$ más rápido** que el escaneo completo de la tabla.

<br>

## 📂 Estructura

```
kravidb/
├── assets/                   # Recursos gráficos (banner, diagramas)
├── apps/
│   ├── cli/main.cpp          # Punto de entrada de la CLI
│   ├── api/main.cpp          # Punto de entrada del servidor HTTP
│   ├── sql_lexer/main.cpp    # Visor de tokens SQL con FTXUI
│   ├── sql_parser/main.cpp   # Visor de la traza LL(1) con FTXUI
│   └── sql_semantic/main.cpp # Visor del catálogo, AST decorado y errores semánticos
├── parser_ll1/               # Documentación del parser LL(1)
│   └── GRAMMAR.md            # Gramática, FIRST/FOLLOW, tabla M[A,a] y acciones del SDT
├── semantic_analyzer/        # Documentación del analyzer y su visor
│   └── README.md             # Flujo, catálogo demo, uso y alcance
├── benchmarks/               # Arnés de rendimiento Google Benchmark
│   └── benchmark.cpp         # Comparativa Index Scan vs Full Table Scan
├── docs/
│   └── md/                   # Documentación generada con `xmake docs` (ignorada)
├── src/
│   ├── kravidb.cppm          # Preludio público exportador del motor
│   ├── sql/                  # Lexer, parser, analyzer y formateador SQL
│   │   └── explain.*         # AST decorado para consola y FTXUI
│   ├── api/                  # API HTTP REST (cpp-httplib)
│   │   ├── json.{cpp,cppm}   # Serializador JSON ligero
│   │   ├── request.*         # Parser del subconjunto JSON de las rutas
│   │   ├── handlers.*        # Handlers puros, sin transporte
│   │   ├── serialization.*   # Mapeo de estado del motor al contrato web
│   │   └── server.{cpp,cppm} # Rutas REST y montaje de activos estáticos
│   ├── index/                # Módulo de indexación B-Tree
│   │   ├── btree.{cpp,cppm}  # Lógica de inserción, split preventivo y búsqueda
│   │   ├── btree_node.cppm   # Definición de nodos internos y hojas
│   │   └── index.cppm        # Contrato abstracto Index
│   └── storage/              # Módulo de almacenamiento paged & slotted
│       ├── engine.{cpp,cppm} # Fachada StorageEngine unificadora
│       ├── page.cppm         # Página física de 8 KiB: header, ItemId y checksum
│       ├── page_manager.*    # Buffer contiguo de páginas de 4KB y ranuras
│       ├── record_store.cppm # Contrato abstracto RecordStore
│       ├── row_id.cppm       # Empaquetado uint64 de PageID y SlotID
│       ├── schema.cppm       # Definición de columnas y catálogo de tipos
│       ├── table.{cpp,cppm}  # Abstracción de tabla con validación de tuplas
│       └── tuple.cppm        # Serializador binario INT y VARCHAR
├── tests/                    # Suite de 374 pruebas unitarias con GoogleTest
├── web/                      # Visualizador interactivo en Svelte + Vite
├── .github/workflows/
│   └── ci.yml                # Pipeline de integración continua
├── .githooks/
│   └── pre-commit            # Validación antes de cada commit
├── .clang-format             # Reglas de formateo
├── .clang-tidy               # Reglas de análisis estático
├── xmake.lua                 # Configuración de construcción
└── README.md
```

<br>

## ✅ Calidad de código

Todos los *pull requests* pasan por **GitHub Actions** (`.github/workflows/ci.yml`). Cada commit debe superar las verificaciones de **formato** y **compilación** antes de poder fusionarse.

> [!TIP]
> Activa el hook local **una sola vez** y cada `git commit` validará formato, compilación y análisis estático de forma automática:
> ```bash
> git config core.hooksPath .githooks
> ```

<details>
<summary><b>🔧 Verificaciones manuales</b> — los mismos comandos que corre la CI</summary>

<br>

```bash
# 1. Formatear todos los archivos fuente automáticamente
find src apps tests -name "*.cpp" -o -name "*.cppm" | xargs clang-format -i

# 2. Verificar el formato (comprobación de CI)
find src apps tests -name "*.cpp" -o -name "*.cppm" | xargs clang-format --dry-run --Werror

# 3. Compilación limpia con AddressSanitizer / UBSan
xmake f -c -m debug
xmake
xmake run kravidb

# 4. Análisis estático con clang-tidy
find src apps -name "*.cpp" -o -name "*.cppm" | xargs clang-tidy -p .
```

</details>

<br>

## 🔄 Modos de compilación

| Modo | Comando | Características |
|:---|:---|:---|
| 🐞 **Debug** | `xmake f -m debug` | Símbolos de depuración · sin optimización · ASan + UBSan |
| 🚀 **Release** | `xmake f -m release` | Optimización máxima · símbolos ocultos |

```bash
# Cambiar a modo release y compilar
xmake f -c -m release
xmake
```

<br>

## 🌿 Flujo de trabajo

El proyecto trabaja sobre dos ramas principales, `main` y `dev`. La CI se dispara en cada *push* y *pull request* hacia ellas.

```mermaid
flowchart LR
    A[Rama desde dev] --> B[Cambios + checks locales]
    B --> C[Pull request a dev]
    C --> D{CI en verde?}
    D -->|Sí| E[Merge]
    D -->|No| B
```

> [!IMPORTANT]
> Espera a que la CI pase en verde ✅ antes de fusionar cualquier *pull request*.

<br>

---

<div align="center">

**kravidb** · Proyecto del curso de EDA · equipo **CHOCEK-RB**

<sub>Hecho con 💙 y mucho C++</sub>

</div>
