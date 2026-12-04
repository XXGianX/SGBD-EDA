#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace minidb::tools {

struct DatasetSizes {
    std::size_t usuarios = 2000;
    std::size_t productos = 1500;
    std::size_t pedidos = 5000;
};

/// Copia en texto de una tabla generada. Sirve de ORÁCULO independiente para las
/// pruebas: los resultados del servidor se comparan contra estas filas.
struct GeneratedTable {
    std::string name;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;  // FLOAT con la representación más corta de binary32
};

/// Crea (o recrea) usuarios.db, productos.db y pedidos.db en `directory`, cada una con
/// su tabla y un Árbol B+ sobre la clave primaria. Los datos son deterministas (misma
/// semilla => mismo contenido). Si `write_csv` es true también escribe directory/csv/*.csv.
std::vector<GeneratedTable> GenerateDataset(const std::filesystem::path& directory,
                                            const DatasetSizes& sizes, bool write_csv);

}  // namespace minidb::tools
