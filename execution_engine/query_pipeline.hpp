#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "execution_engine/query_executor.hpp"
#include "execution_engine/storage_engine.hpp"

namespace minidb::exec {

/// Resultado de recorrer todo el pipeline: Lexer -> Parser LL(1) -> Semántico -> Ejecutor.
struct PipelineResponse {
    bool ok = false;
    /// LEXICO | SINTACTICO | SEMANTICO | EJECUCION | INTERNO (vacío si ok).
    std::string error_kind;
    std::vector<std::string> messages;
    QueryResult result;
};

/// Ejecuta una sentencia SQL de principio a fin. Nunca lanza excepciones: cualquier
/// fallo se traduce a un PipelineResponse con ok == false, que es lo que permite aislar
/// los errores por sesión. Es seguro llamarla concurrentemente desde varios hilos.
[[nodiscard]] PipelineResponse RunQuery(const StorageEngine& storage, std::string_view sql);

}  // namespace minidb::exec
