// db_client: consola interactiva (REPL) que se conecta a db_server por TCP.
//
// Uso: db_client [host] [puerto]            REPL; las consultas terminan en ';'
//      db_client [host] [puerto] -e "SELECT ...;"   ejecuta una sola consulta
//      db_client [host] [puerto] -f consultas.sql   ejecuta un archivo (una consulta por ';')

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "network/protocol.hpp"
#include "network/tcp_client.hpp"

namespace {

std::size_t Utf8Width(const std::string& s) {
    std::size_t n = 0;
    for (const char ch : s) {
        if ((static_cast<unsigned char>(ch) & 0xC0U) != 0x80U) ++n;
    }
    return n;
}

std::string Pad(const std::string& s, std::size_t width) {
    return s + std::string(width > Utf8Width(s) ? width - Utf8Width(s) : 0, ' ');
}

void PrintTable(const minidb::net::DecodedResponse& r) {
    std::vector<std::size_t> widths;
    for (const auto& c : r.columns) widths.push_back(Utf8Width(c));
    for (const auto& row : r.rows) {
        for (std::size_t i = 0; i < row.size() && i < widths.size(); ++i) {
            widths[i] = std::max(widths[i], Utf8Width(row[i]));
        }
    }
    std::string sep = "+";
    for (const auto w : widths) sep += std::string(w + 2, '-') + "+";

    std::cout << sep << "\n|";
    for (std::size_t i = 0; i < r.columns.size(); ++i) std::cout << ' ' << Pad(r.columns[i], widths[i]) << " |";
    std::cout << "\n" << sep << "\n";
    for (const auto& row : r.rows) {
        std::cout << "|";
        for (std::size_t i = 0; i < row.size() && i < widths.size(); ++i) {
            std::cout << ' ' << Pad(row[i], widths[i]) << " |";
        }
        std::cout << "\n";
    }
    std::cout << sep << "\n";
}

/// Devuelve false si se perdió la conexión.
bool RunStatement(minidb::net::TcpClient& client, const std::string& sql) {
    std::string payload;
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    if (!client.Query(sql, payload, error)) {
        std::cerr << "Error de red: " << error << "\n";
        return false;
    }
    const double round_trip =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    const minidb::net::DecodedResponse r = minidb::net::DecodeResponse(payload);
    if (!r.ok) {
        std::cout << "ERROR [" << r.error_kind << "]\n";
        for (const auto& m : r.messages) std::cout << "  " << m << "\n";
        return true;
    }
    PrintTable(r);
    char stats[200];
    std::snprintf(stats, sizeof(stats),
                  "%zu fila%s recuperada%s | servidor: %.3f ms | respuesta total: %.3f ms | %s | %llu tuplas leídas",
                  r.row_count, r.row_count == 1 ? "" : "s", r.row_count == 1 ? "" : "s",
                  r.server_time_ms, round_trip, r.used_index ? "índice B+" : "SeqScan",
                  static_cast<unsigned long long>(r.examined));
    std::cout << stats << "\n";
    return true;
}

/// Divide texto en sentencias terminadas en ';' respetando las comillas simples.
std::vector<std::string> SplitStatements(const std::string& text) {
    std::vector<std::string> out;
    std::string current;
    bool in_string = false;
    for (const char c : text) {
        current += c;
        if (c == '\'') in_string = !in_string;
        if (c == ';' && !in_string) {
            out.push_back(current);
            current.clear();
        }
    }
    const bool blank = current.find_first_not_of(" \t\r\n") == std::string::npos;
    if (!blank) out.push_back(current);  // sin ';': el servidor responderá con error sintáctico
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    std::uint16_t port = 5432;
    std::string one_shot;
    std::string file;

    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-e" && i + 1 < argc) one_shot = argv[++i];
        else if (arg == "-f" && i + 1 < argc) file = argv[++i];
        else if (arg == "-h" || arg == "--help") {
            std::cout << "Uso: db_client [host] [puerto] [-e \"SELECT ...;\" | -f archivo.sql]\n";
            return 0;
        } else positional.push_back(arg);
    }
    if (!positional.empty()) host = positional[0];
    if (positional.size() > 1) port = static_cast<std::uint16_t>(std::stoul(positional[1]));

    minidb::net::TcpClient client;
    std::string error;
    if (!client.Connect(host, port, error)) {
        std::cerr << error << "\n";
        return 1;
    }

    if (!one_shot.empty() || !file.empty()) {
        std::string text = one_shot;
        if (!file.empty()) {
            std::ifstream in(file);
            if (!in) {
                std::cerr << "No se pudo abrir " << file << "\n";
                return 1;
            }
            std::ostringstream ss;
            ss << in.rdbuf();
            text = ss.str();
        }
        for (const auto& stmt : SplitStatements(text)) {
            std::cout << "minidb> " << stmt << "\n";
            if (!RunStatement(client, stmt)) return 1;
        }
        return 0;
    }

    std::cout << "Conectado a " << host << ":" << port
              << ". Escriba consultas terminadas en ';'  (exit o \\q para salir)\n";
    std::string buffer;
    std::string line;
    while (true) {
        std::cout << (buffer.empty() ? "minidb> " : "     -> ") << std::flush;
        if (!std::getline(std::cin, line)) break;
        if (buffer.empty() && (line == "exit" || line == "quit" || line == "\\q")) break;
        buffer += line + "\n";

        // ¿Hay un ';' fuera de comillas? Entonces la consulta está completa.
        bool in_string = false;
        bool complete = false;
        for (const char c : buffer) {
            if (c == '\'') in_string = !in_string;
            if (c == ';' && !in_string) complete = true;
        }
        if (!complete) continue;

        for (const auto& stmt : SplitStatements(buffer)) {
            if (!RunStatement(client, stmt)) return 1;
        }
        buffer.clear();
    }
    std::cout << "Hasta luego.\n";
    return 0;
}
