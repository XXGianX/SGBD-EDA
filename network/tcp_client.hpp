#pragma once

#include <cstdint>
#include <string>

namespace minidb::net {

/// Cliente TCP bloqueante. RAII: el destructor cierra el socket.
class TcpClient {
public:
    TcpClient() = default;
    ~TcpClient();

    TcpClient(const TcpClient&) = delete;
    TcpClient& operator=(const TcpClient&) = delete;

    /// Conecta por IP o nombre de host. Devuelve false y rellena `error` si falla.
    [[nodiscard]] bool Connect(const std::string& host, std::uint16_t port, std::string& error);

    /// Envía una consulta y espera la respuesta completa (una trama). False si se perdió la conexión.
    [[nodiscard]] bool Query(const std::string& sql, std::string& response, std::string& error);

    void Close();
    [[nodiscard]] bool IsConnected() const { return fd_ >= 0; }
    [[nodiscard]] int Fd() const { return fd_; }

private:
    int fd_ = -1;
};

}  // namespace minidb::net
