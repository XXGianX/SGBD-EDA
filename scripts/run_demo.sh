#!/usr/bin/env bash
# Compila desde cero, genera el dataset, levanta db_server y ejecuta la batería de
# concurrencia. Uso: bash scripts/run_demo.sh [puerto]
set -euo pipefail
cd "$(dirname "$0")/.."
PORT="${1:-5432}"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"

rm -rf data
./build/db_populate --out data

./build/db_server --port "$PORT" --data data > server.log 2>&1 &
SERVER_PID=$!
trap 'kill -INT $SERVER_PID 2>/dev/null || true; wait $SERVER_PID 2>/dev/null || true' EXIT
sleep 1

echo; echo "---- Demostración con db_client ----"
./build/db_client 127.0.0.1 "$PORT" -e "SELECT id, nombre, edad FROM usuarios WHERE edad > 68 AND activo = true;"
./build/db_client 127.0.0.1 "$PORT" -e "SELECT * FROM productos WHERE id = 42;"
./build/db_client 127.0.0.1 "$PORT" -e "SELECT * FROM usuarios WHERE edad > 500;"
./build/db_client 127.0.0.1 "$PORT" -e "SELECT * FROM fantasmas;"

echo; echo "---- Batería de concurrencia ----"
python3 scripts/concurrency_test.py --port "$PORT" --data data --clients 6
