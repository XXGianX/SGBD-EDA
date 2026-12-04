// db_populate: genera las tablas de prueba (>= 1000 registros cada una) en disco.
// Uso: db_populate [--out data] [--usuarios 2000] [--productos 1500] [--pedidos 5000]

#include <iostream>
#include <string>

#include "tools/sample_data.hpp"

int main(int argc, char** argv) {
    std::string out = "data";
    minidb::tools::DatasetSizes sizes;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string arg = argv[i];
        const std::string value = argv[i + 1];
        if (arg == "--out") out = value;
        else if (arg == "--usuarios") sizes.usuarios = std::stoul(value);
        else if (arg == "--productos") sizes.productos = std::stoul(value);
        else if (arg == "--pedidos") sizes.pedidos = std::stoul(value);
        else {
            std::cerr << "Argumento desconocido: " << arg << "\n";
            return 2;
        }
    }
    try {
        const auto tables = minidb::tools::GenerateDataset(out, sizes, /*write_csv=*/true);
        for (const auto& t : tables) {
            std::cout << "  " << out << "/" << t.name << ".db  " << t.rows.size() << " registros\n";
        }
        std::cout << "CSV de referencia en " << out << "/csv/\n";
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
