#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "execution_engine/storage_engine.hpp"
#include "semantic_analyzer/ast.hpp"

namespace minidb::exec {

struct QueryResult {
    std::vector<std::string> column_names;
    std::vector<std::string> column_types;
    std::vector<std::vector<std::string>> rows;  // ya formateadas como texto
    double elapsed_ms = 0.0;                     // tiempo de ejecución en el servidor
    bool used_index = false;                     // true si se usó el Árbol B+
    std::uint64_t tuples_examined = 0;
    std::uint64_t pages_read = 0;
};

/// Orquestador por consulta: abre un TableScanner propio, recorre la tabla (o consulta
/// el índice B+), evalúa el WHERE con ExpressionEvaluator, proyecta la lista SELECT y
/// mide el tiempo. No guarda estado entre consultas, por lo que se puede instanciar
/// por hilo o por sesión.
class QueryExecutor {
public:
    explicit QueryExecutor(const StorageEngine& storage) : storage_(storage) {}

    /// `stmt` debe haber pasado el analizador semántico (AST decorado y con * expandido).
    [[nodiscard]] QueryResult Execute(const semantic::SelectStmtNode& stmt) const;

private:
    const StorageEngine& storage_;
};

}  // namespace minidb::exec
