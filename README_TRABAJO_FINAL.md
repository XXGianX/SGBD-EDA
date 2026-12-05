# Trabajo Final EDA — Motor de ejecución SQL en disco + servidor TCP concurrente

Integra el compilador de consultas (Lexer → Parser LL(1)/SDT → Semántico) con el
almacenamiento de la Fase 1 y lo expone por TCP con un hilo por cliente.

## Compilar y probar

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure      # 192 pruebas (20 nuevas)
```

## Ejecutar

```bash
./build/db_populate --out data                  # 3 tablas (2000 / 1500 / 5000 registros) + data/csv/
./build/db_server --port 5432 --data data       # terminal 1
./build/db_client 127.0.0.1 5432                # terminales 2..N (REPL, consultas terminan en ;)
python3 scripts/concurrency_test.py --port 5432 --data data --clients 6
```

Demo completa automatizada (compila desde cero, puebla, levanta el servidor y prueba):
`bash scripts/run_demo.sh`

## SQL soportado

`SELECT * | col, ... FROM tabla [WHERE cond];` con `= <> < > <= >=`, `AND`/`OR` (AND con mayor
precedencia) sobre INT, FLOAT, VARCHAR y BOOLEAN (`true`/`false`).

## Estructura nueva

| Ruta | Contenido |
|---|---|
| `execution_engine/` | `StorageEngine`/`TableScanner`, `ExpressionEvaluator`, `QueryExecutor`, `RunQuery` |
| `network/` | protocolo de tramas, `TcpServer`, `TcpClient`, `db_server`, `db_client` |
| `tools/` | generador del dataset (`db_populate`) |
| `tests/execution_engine_test.cpp`, `tests/network_test.cpp` | pruebas |
| `scripts/` | `concurrency_test.py`, `run_demo.sh` |
| `docs/` | `INFORME_FINAL.md/.pdf`, diagrama y evidencias de ejecución |

Cambios en código existente: `ColumnType` ganó `kFloat` y `kBoolean` (Fase 1: `types.hpp`,
`schema.cpp`, `record.cpp`, `catalog.cpp`) y el parser SDT ahora respeta la precedencia AND > OR
(`semantic_analyzer/sdt_parser.*`).
