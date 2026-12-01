#pragma once

#include <stdexcept>
#include <string>

namespace minidb::exec {

/// Error ocurrido durante la ejecución de una consulta ya validada (lectura de
/// disco, conversión de literales, tipos inconsistentes en tiempo de ejecución).
/// Es recuperable: la sesión del cliente sigue viva.
class ExecutionError : public std::runtime_error {
public:
    explicit ExecutionError(const std::string& message) : std::runtime_error(message) {}
};

}  // namespace minidb::exec
