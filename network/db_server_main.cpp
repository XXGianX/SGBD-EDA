// db_server: servidor SQL concurrente (SELECT) sobre archivos de disco de la Fase 1.
//
// Uso: db_server [--port 5432] [--data data] [--max-clients 64] [--frames 32]

#include <signal.h>

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>

#include "execution_engine/query_pipeline.hpp"
#include "execution_engine/storage_engine.hpp"
#include "network/protocol.hpp"
#include "network/tcp_server.hpp"

namespace {

minidb::net::TcpServer* g_server = nullptr;

extern "C" void HandleSignal(int) {
    if (g_server != nullptr) g_server->Stop();  // solo escribe un atomic: async-signal-safe
}

std::mutex g_log_mutex;

void Log(const std::string& message) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    const std::lock_guard<std::mutex> lock(g_log_mutex);  // una línea de log nunca se mezcla con otra
    std::cout << '[' << std::put_time(&tm, "%H:%M:%S") << "] " << message << std::endl;
}

std::string OneLine(std::string sql) {
    for (char& c : sql) {
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    }
    if (sql.size() > 110) sql = sql.substr(0, 107) + "...";
    return sql;
}

}  // namespace

int main(int argc, char** argv) {
    std::uint16_t port = 5432;
    std::string data_dir = "data";
    std::size_t max_clients = 64;
    std::size_t frames = 32;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Falta el valor de " << arg << "\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--port") port = static_cast<std::uint16_t>(std::stoul(next()));
        else if (arg == "--data") data_dir = next();
        else if (arg == "--max-clients") max_clients = std::stoul(next());
        else if (arg == "--frames") frames = std::stoul(next());
        else if (arg == "-h" || arg == "--help") {
            std::cout << "Uso: db_server [--port 5432] [--data data] [--max-clients 64] [--frames 32]\n";
            return 0;
        } else {
            std::cerr << "Argumento desconocido: " << arg << "\n";
            return 2;
        }
    }

    try {
        ::signal(SIGPIPE, SIG_IGN);  // un cliente caído no debe matar al servidor

        const minidb::exec::StorageEngine storage(data_dir, frames);
        for (const auto& w : storage.Warnings()) Log("aviso: " + w);
        if (storage.Tables().empty()) {
            std::cerr << "No se encontró ninguna tabla en '" << data_dir
                      << "'. Genere los datos con: db_populate --out " << data_dir << "\n";
            return 1;
        }
        for (const auto* t : storage.Tables()) {
            Log("tabla '" + t->name + "': " + std::to_string(t->record_count) + " registros, " +
                std::to_string(t->schema.ColumnCount()) + " columnas, índice B+: " +
                (t->has_btree_index ? "sí" : "no"));
        }

        minidb::net::TcpServer server(
            port,
            [&storage](const minidb::net::SessionInfo& session, const std::string& sql) {
                const minidb::exec::PipelineResponse response = minidb::exec::RunQuery(storage, sql);
                std::ostringstream line;
                line << "cliente #" << session.id << " | " << OneLine(sql) << " -> ";
                if (response.ok) {
                    line << "OK " << response.result.rows.size() << " filas, " << std::fixed
                         << std::setprecision(3) << response.result.elapsed_ms << " ms"
                         << (response.result.used_index ? " (índice B+)" : " (SeqScan)");
                } else {
                    line << "ERROR " << response.error_kind;
                }
                Log(line.str());
                return minidb::net::EncodeResponse(response);
            },
            Log, max_clients);
        g_server = &server;

        struct sigaction sa{};
        sa.sa_handler = HandleSignal;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, nullptr);   // Ctrl+C del servidor: apagado ordenado
        sigaction(SIGTERM, &sa, nullptr);

        const std::uint16_t actual = server.Start();
        Log("db_server escuchando en el puerto " + std::to_string(actual) + " (Ctrl+C para detener)");
        server.Run();
        Log("db_server detenido (" + std::to_string(server.TotalClients()) + " clientes atendidos)");
        g_server = nullptr;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Error fatal: " << e.what() << "\n";
        return 1;
    }
}
