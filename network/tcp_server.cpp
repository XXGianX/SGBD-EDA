#include "network/tcp_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <exception>
#include <stdexcept>

#include "network/protocol.hpp"

namespace minidb::net {

TcpServer::TcpServer(std::uint16_t port, RequestHandler handler, LogFunction log, std::size_t max_clients)
    : port_(port), handler_(std::move(handler)), log_(std::move(log)), max_clients_(max_clients) {}

TcpServer::~TcpServer() {
    Stop();
    {
        const std::lock_guard<std::mutex> lock(sessions_mutex_);
        for (auto& s : sessions_) ::shutdown(s->fd, SHUT_RDWR);
    }
    for (auto& s : sessions_) {
        if (s->thread.joinable()) s->thread.join();
        ::close(s->fd);
    }
    sessions_.clear();
    if (listen_fd_ >= 0) ::close(listen_fd_);
}

void TcpServer::Log(const std::string& message) const {
    if (log_) log_(message);
}

std::uint16_t TcpServer::Start() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) throw std::runtime_error(std::string("socket: ") + std::strerror(errno));

    const int yes = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port_);
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error("bind al puerto " + std::to_string(port_) + ": " + std::strerror(errno));
    }
    if (::listen(listen_fd_, 128) < 0) {
        throw std::runtime_error(std::string("listen: ") + std::strerror(errno));
    }
    socklen_t len = sizeof(addr);
    ::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len);
    port_ = ntohs(addr.sin_port);
    return port_;
}

void TcpServer::ReapFinished() {
    std::list<std::unique_ptr<Session>> finished;
    {
        const std::lock_guard<std::mutex> lock(sessions_mutex_);
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if ((*it)->done.load()) {
                finished.push_back(std::move(*it));
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& s : finished) {  // fuera del lock: join puede tardar un instante
        if (s->thread.joinable()) s->thread.join();
        ::close(s->fd);  // el fd se cierra DESPUÉS del join: nunca se reutiliza mientras un hilo lo usa
    }
}

void TcpServer::Run() {
    if (listen_fd_ < 0) Start();

    while (!stop_requested_.load()) {
        pollfd pfd{listen_fd_, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, 200);  // despierta cada 200 ms para ver Stop() y cosechar hilos
        ReapFinished();
        if (ready < 0) {
            if (errno == EINTR) continue;
            Log(std::string("poll: ") + std::strerror(errno));
            break;
        }
        if (ready == 0) continue;

        sockaddr_in peer_addr{};
        socklen_t peer_len = sizeof(peer_addr);
        const int fd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&peer_addr), &peer_len);
        if (fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) continue;
            Log(std::string("accept: ") + std::strerror(errno));
            continue;
        }
        const int one = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        std::array<char, INET_ADDRSTRLEN> ip{};
        ::inet_ntop(AF_INET, &peer_addr.sin_addr, ip.data(), ip.size());
        const std::string peer = std::string(ip.data()) + ":" + std::to_string(ntohs(peer_addr.sin_port));

        if (active_clients_.load() >= max_clients_) {
            (void)SendFrame(fd, EncodeError("SERVIDOR", "Servidor lleno: demasiados clientes conectados"));
            ::close(fd);
            Log("conexión rechazada (servidor lleno): " + peer);
            continue;
        }

        auto session = std::make_unique<Session>();
        session->id = ++total_clients_;
        session->fd = fd;
        session->peer = peer;
        ++active_clients_;
        Session* raw = session.get();
        {
            const std::lock_guard<std::mutex> lock(sessions_mutex_);
            sessions_.push_back(std::move(session));
        }
        raw->thread = std::thread([this, raw] { ServeClient(*raw); });
    }

    // Apagado ordenado: desbloquear recv() de todas las sesiones y esperarlas.
    {
        const std::lock_guard<std::mutex> lock(sessions_mutex_);
        for (auto& s : sessions_) ::shutdown(s->fd, SHUT_RDWR);
    }
    std::list<std::unique_ptr<Session>> remaining;
    {
        const std::lock_guard<std::mutex> lock(sessions_mutex_);
        remaining.swap(sessions_);
    }
    for (auto& s : remaining) {
        if (s->thread.joinable()) s->thread.join();
        ::close(s->fd);
    }
}

void TcpServer::ServeClient(Session& session) {
    const SessionInfo info{session.id, session.peer};
    Log("cliente #" + std::to_string(info.id) + " conectado desde " + info.peer + " (activos: " +
        std::to_string(active_clients_.load()) + ")");

    std::string request;
    std::string reason = "desconexión";
    while (!stop_requested_.load()) {
        const IoStatus st = RecvFrame(session.fd, request, kMaxRequestBytes);
        if (st == IoStatus::kClosed) break;
        if (st == IoStatus::kTooLarge) {
            (void)SendFrame(session.fd, EncodeError("SERVIDOR", "Consulta demasiado grande"));
            reason = "trama excesiva";
            break;
        }
        if (st != IoStatus::kOk) {
            reason = "desconexión abrupta";
            break;
        }

        std::string response;
        try {
            response = handler_(info, request);
        } catch (const std::exception& e) {
            response = EncodeError("INTERNO", e.what());
        } catch (...) {
            response = EncodeError("INTERNO", "Error interno desconocido");
        }
        if (!SendFrame(session.fd, response)) {
            reason = "el cliente cerró durante el envío";
            break;
        }
    }

    ::shutdown(session.fd, SHUT_RDWR);
    --active_clients_;
    Log("cliente #" + std::to_string(info.id) + " (" + info.peer + ") cerrado: " + reason +
        " (activos: " + std::to_string(active_clients_.load()) + ")");
    session.done.store(true);  // la última acción del hilo: a partir de aquí lo cosecha Run()
}

}  // namespace minidb::net
