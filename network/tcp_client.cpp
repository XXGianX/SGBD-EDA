#include "network/tcp_client.hpp"

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>

#include "network/protocol.hpp"

namespace minidb::net {

TcpClient::~TcpClient() { Close(); }

void TcpClient::Close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool TcpClient::Connect(const std::string& host, std::uint16_t port, std::string& error) {
    Close();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    const int rc = ::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result);
    if (rc != 0) {
        error = std::string("No se pudo resolver '") + host + "': " + ::gai_strerror(rc);
        return false;
    }
    for (const addrinfo* p = result; p != nullptr; p = p->ai_next) {
        const int fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        if (::connect(fd, p->ai_addr, p->ai_addrlen) == 0) {
            const int one = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            fd_ = fd;
            break;
        }
        error = std::strerror(errno);
        ::close(fd);
    }
    ::freeaddrinfo(result);
    if (fd_ < 0) {
        error = "No se pudo conectar a " + host + ":" + std::to_string(port) +
                (error.empty() ? "" : " (" + error + ")");
        return false;
    }
    return true;
}

bool TcpClient::Query(const std::string& sql, std::string& response, std::string& error) {
    if (fd_ < 0) {
        error = "No hay conexión con el servidor";
        return false;
    }
    if (!SendFrame(fd_, sql)) {
        error = "Se perdió la conexión al enviar la consulta";
        Close();
        return false;
    }
    const IoStatus st = RecvFrame(fd_, response);
    if (st != IoStatus::kOk) {
        error = (st == IoStatus::kClosed) ? "El servidor cerró la conexión"
                                          : "Se perdió la conexión al recibir la respuesta";
        Close();
        return false;
    }
    return true;
}

}  // namespace minidb::net
