#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace minidb::net {

/// Información de la sesión que recibe el manejador de peticiones (para logs).
struct SessionInfo {
    std::uint64_t id = 0;
    std::string peer;  // "ip:puerto"
};

/// Recibe la SQL de un cliente y devuelve el payload de respuesta ya codificado.
/// Se invoca desde el hilo de la sesión; debe ser thread-safe.
using RequestHandler = std::function<std::string(const SessionInfo&, const std::string&)>;
using LogFunction = std::function<void(const std::string&)>;

/// Servidor TCP concurrente: un std::thread por cliente conectado.
///
///  * Aislamiento de fallos: cada sesión corre en su propio hilo y todo error (incluida
///    una desconexión abrupta, ECONNRESET o EPIPE) termina únicamente esa sesión.
///  * Liberación de recursos: el hilo marca su sesión como terminada; el bucle de accept
///    la "cosecha" (join + close del socket + borrado) para que no se acumulen hilos zombis.
///  * Apagado ordenado: Stop() (seguro desde un manejador de señal) despierta el accept,
///    hace shutdown() de los sockets activos para desbloquear los recv y espera a los hilos.
class TcpServer {
public:
    TcpServer(std::uint16_t port, RequestHandler handler, LogFunction log = nullptr,
              std::size_t max_clients = 64);
    ~TcpServer();

    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    /// Crea el socket de escucha (bind + listen). Devuelve el puerto real (útil con puerto 0).
    std::uint16_t Start();

    /// Bucle de accept; bloquea hasta Stop().
    void Run();

    /// Pide la detención (async-signal-safe: solo escribe un atomic).
    void Stop() noexcept { stop_requested_.store(true); }

    [[nodiscard]] std::size_t ActiveClients() const { return active_clients_.load(); }
    [[nodiscard]] std::uint64_t TotalClients() const { return total_clients_.load(); }

private:
    struct Session {
        std::uint64_t id = 0;
        int fd = -1;
        std::string peer;
        std::thread thread;
        std::atomic<bool> done{false};
    };

    void ServeClient(Session& session);
    void ReapFinished();
    void Log(const std::string& message) const;

    std::uint16_t port_;
    RequestHandler handler_;
    LogFunction log_;
    std::size_t max_clients_;
    int listen_fd_ = -1;
    std::atomic<bool> stop_requested_{false};
    std::atomic<std::size_t> active_clients_{0};
    std::atomic<std::uint64_t> total_clients_{0};
    std::mutex sessions_mutex_;
    std::list<std::unique_ptr<Session>> sessions_;
};

}  // namespace minidb::net
