---
title: "Motor de Ejecución SQL en Disco y Servidor Concurrente"
subtitle: "Trabajo Final — Estructuras de Datos Avanzadas — Integración Fase 1 y Fase 2"
author: "Integrantes: _Jesús Gustavo Pérez Villasante, Stephano Gian Pierre Delgado Chavez_ — UNSA, Escuela Profesional de Ciencias de la Computación"
date: "Diciembre 2026"
lang: es
geometry: margin=2.3cm
fontsize: 11pt
colorlinks: true
---

# 1. Introducción

Este informe documenta la etapa final del proyecto: la integración de extremo a extremo del compilador de consultas (Lexer, Parser LL(1) y Analizador Semántico, Fase 2) con el motor de almacenamiento en disco (páginas, Buffer Pool, catálogo y Árbol B+, Fase 1), expuesto mediante una arquitectura cliente–servidor concurrente sobre sockets TCP. El servidor ejecuta directamente el AST tipado sobre los archivos reales de disco, sin fase de optimización heurística.

El sistema se compone de dos ejecutables (`db_server`, `db_client`) y una herramienta de datos (`db_populate`), todos en C++20 compilados con `-pthread`.

# 2. Arquitectura integral

![Arquitectura cliente–servidor multihilo](img/arquitectura.png)

Cada conexión entrante es atendida por un `std::thread` propio que ejecuta, de forma independiente, el pipeline:

`RecvFrame` → **Lexer** → **Parser LL(1) con acciones SDT** → **Analizador semántico** → **QueryExecutor** (disco) → `SendFrame`.

| Carpeta | Contenido |
|---|---|
| `/lexer`, `src/lexer` | Analizador léxico (Fase 2) |
| `/parser_ll1`, `/semantic_analyzer` | Parser LL(1), SDT que construye el AST y analizador semántico |
| `/execution_engine` | `StorageEngine`/`TableScanner`, `ExpressionEvaluator`, `QueryExecutor`, `RunQuery` (pipeline) |
| `/network` | Protocolo de tramas, `TcpServer`, `TcpClient`, `db_server`, `db_client` |
| `/tools` | Generador del dataset (`db_populate`) |
| `/tests`, `/scripts` | Pruebas unitarias/integración (GoogleTest) y batería de concurrencia |

# 3. Integración con disco y catálogo (Fase 1)

**Tipos soportados.** El enunciado exige `INT`, `FLOAT`, `VARCHAR` y `BOOLEAN`, mientras que el almacenamiento de la Fase 1 solo persistía `INT`, `VARCHAR` y `VECTOR`. Se extendió el formato de forma compatible (los archivos antiguos siguen siendo legibles): `ColumnType::kFloat` (IEEE 754 binary32, 4 bytes little-endian) y `ColumnType::kBoolean` (1 byte, 0/1). Se modificaron `types.hpp`, `schema.cpp`, `record.cpp` y `catalog.cpp` (validación del byte de tipo); las 172 pruebas previas siguen pasando.

**Catálogo semántico.** Al iniciar, `StorageEngine` descubre los archivos `*.db`, lee la página de catálogo de cada uno (nombre de tabla, columnas, tipos, posición ordinal, clave primaria) y registra cada tabla en el `CatalogManager` del analizador semántico. Así el catálogo semántico no está escrito a mano: refleja el disco.

**Deserialización.** `Record::DeserializeFrom` reconstruye cada tupla según el esquema; el `TableScanner` entrega `Record` con `Value` tipados.

**Acceso secuencial (SeqScan).** `TableHeap::Iterator` recorre la cadena de páginas ranuradas. **Acceso indexado:** si el `WHERE` contiene (entre las conjunciones de nivel superior) una igualdad `clave_primaria = entero`, se consulta el Árbol B+ de la Fase 1 y se recupera el `RecordId`; el resto del `WHERE` se reevalúa sobre la tupla.

# 4. Motor de ejecución y evaluador del AST

* **`ExpressionEvaluator`** (sin estado, métodos estáticos). Recorrido recursivo en postorden de `BinaryExprNode`, `ColumnNode` y `LiteralNode`: cada columna se sustituye por su valor en la tupla actual y se evalúan `=, <>, <, >, <=, >=` y `AND/OR` (con cortocircuito). Promoción numérica INT→FLOAT; las columnas FLOAT se comparan en simple precisión para que `precio = 19.99` coincida con lo almacenado.
* **`QueryExecutor`**. Abre un cursor propio, aplica el filtro, proyecta la lista `SELECT` (ya expandida si fue `*`) y mide el tiempo en milisegundos junto con tuplas leídas y páginas leídas de disco.
* **Corrección de precedencia.** El SDT original plegaba `AND` y `OR` con la misma precedencia (`a OR b AND c` se evaluaba como `(a OR b) AND c`). Se reescribió la gramática con dos niveles (`CONDITION → AND_TERM (OR AND_TERM)*`, `AND_TERM → EXPRESSION (AND EXPRESSION)*`), que sigue siendo LL(1).

# 5. Servidor concurrente y protocolo

**Concurrencia.** `TcpServer` usa un esquema *hilo por cliente*. El bucle de `accept` usa `poll` con un tiempo máximo de 200 ms para (a) observar la solicitud de apagado y (b) *cosechar* los hilos terminados (`join` + `close` del socket + borrado de la sesión), de modo que ninguna conexión cerrada deja recursos colgados. `SIGPIPE` se ignora y los envíos usan `MSG_NOSIGNAL`; un cliente caído solo termina su propia sesión. Existe un límite configurable de clientes simultáneos (64 por defecto).

**Protocolo (trama con prefijo de longitud).**

```
+-----------------------+----------------------------+
| longitud (4 bytes BE) | payload (longitud bytes)   |
+-----------------------+----------------------------+
```

La petición es la sentencia SQL. La respuesta es texto con líneas separadas por `\n` y campos por `\t`:

```
OK                              ERROR <LEXICO|SINTACTICO|SEMANTICO|EJECUCION|INTERNO|SERVIDOR>
COLUMNS  c1  c2 ...             MSG  <mensaje>      (una línea por error)
TYPES    t1  t2 ...
ROW      v1  v2 ...   (n veces)
STATS    rows=N  time_ms=X  index=0|1  examined=M  pages=P
```

Los valores escapan `\`, tab y salto de línea. `RecvFrame` lee en bucle hasta completar la trama, por lo que soporta lectura fragmentada; una trama truncada o mayor al máximo (1 MiB para peticiones) se detecta y se rechaza sin afectar a otras sesiones.

**Cliente.** `db_client` es un REPL: acumula líneas hasta un `;` fuera de comillas, envía la consulta y muestra la tabla con bordes, el total de filas, el tiempo de ejecución del servidor y el tiempo de respuesta total medido en el cliente. También admite `-e "SQL"` y `-f archivo.sql`.

# 6. Estrategia de sincronización de acceso a disco

El principio de diseño es **no compartir estado mutable entre hilos**, y proteger con primitivas estándar lo poco que se comparte.

| Recurso | Estrategia |
|---|---|
| Descriptor/puntero de archivo (`seekg/read`) | **No compartido.** Cada consulta crea su propio `TableScanner` con su propio `DiskManager` (descriptor propio), `BufferPoolManager`, `Catalog`, `TableHeap` y `BPlusTree`. Dos hilos nunca tocan el mismo `fstream`. |
| Buffer Pool de la Fase 1 (no thread-safe) | Una instancia **por consulta**: ningún búfer compartido, sin corrupción posible. |
| Archivo de tabla | `std::shared_mutex` por tabla: los lectores toman `std::shared_lock` (lecturas concurrentes sin bloqueo mutuo); un futuro escritor tomaría `unique_lock` sin modificar a los lectores. |
| `CatalogManager` semántico | Se construye al arranque y luego es **solo lectura**; `FindTable/FindColumn` son `const`. |
| AST | Cada hilo construye el suyo y lo trata como inmutable durante la ejecución. |
| `SDTParser` (no const: usa `operator[]` sobre sus tablas) | Una instancia `thread_local` por hilo. |
| `ExpressionEvaluator` | Sin estado (métodos estáticos). |
| Registro de sesiones | `std::mutex` en `TcpServer`; los `join`/`close` se hacen fuera del cierre. |
| Log del servidor | `std::mutex`: una línea nunca se mezcla con otra. |

**Ausencia de interbloqueos.** Cada hilo toma como máximo un `shared_lock` de tabla durante una consulta y nunca pide otro lock mientras lo mantiene; los locks de sesiones y de log son de sección crítica corta y no anidados. No existe orden de adquisición cíclico posible.

**Cierre de descriptores.** El socket de una sesión se cierra únicamente después del `join` de su hilo, evitando reutilización de descriptores mientras alguien aún lo usa.

# 7. Pruebas y evidencias

**Dataset.** `db_populate` crea 3 tablas deterministas con índice B+ sobre la clave primaria: `usuarios(id, nombre, edad, activo)` con **2000** registros, `productos(id, titulo, precio, stock)` con **1500** y `pedidos(id, usuario_id, total)` con **5000**. Escribe además `data/csv/*.csv`, que sirve de **oráculo independiente** para las pruebas.

**Pruebas automáticas (GoogleTest, 192 casos en total; 20 nuevos).**

* `execution_engine_test`: lectura exacta de las 3 tablas (`SELECT *`), proyección parcial, los 6 operadores relacionales sobre INT/VARCHAR/BOOLEAN/FLOAT, promoción INT→FLOAT, igualdad FLOAT, precedencia AND/OR, 0 filas sin error, uso del índice B+, clasificación de errores por fase, 12 hilos × 25 consultas con resultados exactos, y comprobación de que el archivo de datos no se modifica.
* `network_test`: trama byte a byte, tramas consecutivas, trama truncada y sobredimensionada, codificación/decodificación de respuestas, servidor real con 1 cliente, 12 clientes simultáneos (cada fila devuelta cumple *su* filtro), desconexiones abruptas con liberación de hilos, petición sobredimensionada.
* Ejecutadas además con **ThreadSanitizer** (sin data races) y **AddressSanitizer + UBSan** (sin errores).

**Batería de concurrencia (`scripts/concurrency_test.py`)** contra un `db_server` real: 34/34 verificaciones correctas — proyecciones, filtros simples y compuestos sobre los 4 tipos, consultas sin coincidencias, 6 clientes simultáneos sobre las mismas tablas con 34 consultas cada uno (resultado de cada cliente idéntico al oráculo), errores léxicos/sintácticos/semánticos con el servidor y los demás clientes activos, y desconexiones abruptas (socket cerrado sin leer, a mitad de trama, RST, `db_client` terminado con Ctrl+C y `SIGKILL`).

**Captura de ejecución (db_client).**

```
minidb> SELECT * FROM productos WHERE id = 42;
+----+-----------------+--------+-------+
| id | titulo          | precio | stock |
+----+-----------------+--------+-------+
| 42 | Mouse modelo 42 | 236.81 | 47    |
+----+-----------------+--------+-------+
1 fila recuperada | servidor: 0.080 ms | respuesta total: 0.129 ms | índice B+ | 1 tuplas leídas
minidb> SELECT * FROM usuarios WHERE edad > 500;
+----+--------+------+--------+
| id | nombre | edad | activo |
+----+--------+------+--------+
+----+--------+------+--------+
0 filas recuperadas | servidor: 0.449 ms | respuesta total: 0.506 ms | SeqScan | 2000 tuplas leídas
minidb> SELECT * FROM fantasmas;
ERROR [SEMANTICO]
  Error semántico [TABLA_INEXISTENTE] en 1:15 ('fantasmas'): La tabla 'fantasmas' no existe...
```

**Captura del servidor** (`docs/evidencias/server.log`): conexiones y cierres de sesión, incluidas desconexiones abruptas y envíos interrumpidos, sin caída del servidor:

```
[..] cliente #11 conectado desde 127.0.0.1:44320 (activos: 6)
[..] cliente #17 (127.0.0.1:44368) cerrado: desconexión abrupta (activos: 34)
[..] cliente #18 (127.0.0.1:44378) cerrado: el cliente cerró durante el envío (activos: 33)
```

Las capturas completas están en `docs/evidencias/`. _(Agregar aquí capturas de pantalla de varias terminales `db_client` simultáneas tomadas por el grupo.)_

# 8. Limitaciones conocidas

* El Árbol B+ de la Fase 1 solo expone búsqueda exacta; las consultas de rango recorren la tabla secuencialmente.
* La gramática no admite paréntesis en el `WHERE` (el lexer los reconoce, el parser no los usa) ni `ORDER BY`/`JOIN`, fuera del alcance de este trabajo.
* `FLOAT` usa precisión simple (binary32) heredada del formato `Value` de la Fase 1.
* Sockets POSIX: compila en Linux/macOS; en Windows requeriría WSL.
* Esquema de un hilo por cliente (no pool): suficiente para decenas de clientes; el límite `--max-clients` evita el agotamiento.

# 9. Compilación y uso

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/db_populate --out data           # 3 tablas con >= 1000 registros
./build/db_server --port 5432 --data data
./build/db_client 127.0.0.1 5432         # en cada terminal de cliente
ctest --test-dir build --output-on-failure
python3 scripts/concurrency_test.py --port 5432 --data data --clients 6
```

Todo el flujo (compilar desde cero, poblar, levantar el servidor, probar) está automatizado en `scripts/run_demo.sh`.
