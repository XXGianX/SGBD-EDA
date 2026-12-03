#include "network/protocol.hpp"

#include <sys/socket.h>
#include <sys/types.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <sstream>

namespace minidb::net {
namespace {

bool SendAll(int fd, const char* data, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
        const ssize_t n = ::send(fd, data + sent, size - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;  // EPIPE / ECONNRESET: el cliente se fue
        }
        if (n == 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

IoStatus RecvAll(int fd, char* data, std::size_t size, bool* got_any) {
    std::size_t received = 0;
    while (received < size) {
        const ssize_t n = ::recv(fd, data + received, size - received, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return IoStatus::kError;
        }
        if (n == 0) {
            return (received == 0 && !*got_any) ? IoStatus::kClosed : IoStatus::kError;
        }
        received += static_cast<std::size_t>(n);
        *got_any = true;
    }
    return IoStatus::kOk;
}

std::vector<std::string_view> Split(std::string_view text, char sep) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t pos = text.find(sep, start);
        if (pos == std::string_view::npos) {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, pos - start));
        start = pos + 1;
    }
}

std::string FormatMs(double ms) {
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "%.3f", ms);
    return buf.data();
}

}  // namespace

bool SendFrame(int fd, std::string_view payload) {
    if (payload.size() > kMaxFrameBytes) return false;
    const auto len = static_cast<std::uint32_t>(payload.size());
    const std::array<char, 4> header = {
        static_cast<char>((len >> 24) & 0xFFU), static_cast<char>((len >> 16) & 0xFFU),
        static_cast<char>((len >> 8) & 0xFFU), static_cast<char>(len & 0xFFU)};
    return SendAll(fd, header.data(), header.size()) && SendAll(fd, payload.data(), payload.size());
}

IoStatus RecvFrame(int fd, std::string& payload, std::size_t max_bytes) {
    std::array<char, 4> header{};
    bool got_any = false;
    if (const IoStatus st = RecvAll(fd, header.data(), header.size(), &got_any); st != IoStatus::kOk) {
        return st;
    }
    const auto b = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(header[i])); };
    const std::uint32_t len = (b(0) << 24) | (b(1) << 16) | (b(2) << 8) | b(3);
    if (len > max_bytes) {
        return IoStatus::kTooLarge;
    }
    payload.assign(len, '\0');
    got_any = true;  // ya se leyó la cabecera: una desconexión aquí es una trama truncada
    if (len == 0) return IoStatus::kOk;
    return RecvAll(fd, payload.data(), len, &got_any);
}

std::string EscapeField(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string UnescapeField(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            ++i;
            switch (text[i]) {
                case 't': out += '\t'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                default: out += text[i]; break;
            }
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string EncodeError(std::string_view kind, std::string_view message) {
    std::string out = "ERROR\t";
    out += kind;
    out += "\nMSG\t";
    out += EscapeField(message);
    out += '\n';
    return out;
}

std::string EncodeResponse(const exec::PipelineResponse& response) {
    std::string out;
    if (!response.ok) {
        out = "ERROR\t" + response.error_kind + "\n";
        for (const auto& m : response.messages) {
            out += "MSG\t" + EscapeField(m) + "\n";
        }
        return out;
    }
    const exec::QueryResult& r = response.result;
    out = "OK\nCOLUMNS";
    for (const auto& c : r.column_names) out += "\t" + EscapeField(c);
    out += "\nTYPES";
    for (const auto& t : r.column_types) out += "\t" + t;
    out += '\n';
    for (const auto& row : r.rows) {
        out += "ROW";
        for (const auto& v : row) out += "\t" + EscapeField(v);
        out += '\n';
    }
    out += "STATS\trows=" + std::to_string(r.rows.size()) + "\ttime_ms=" + FormatMs(r.elapsed_ms) +
           "\tindex=" + (r.used_index ? "1" : "0") + "\texamined=" + std::to_string(r.tuples_examined) +
           "\tpages=" + std::to_string(r.pages_read) + "\n";
    return out;
}

DecodedResponse DecodeResponse(std::string_view payload) {
    DecodedResponse out;
    bool header_seen = false;
    for (const std::string_view line : Split(payload, '\n')) {
        if (line.empty()) continue;
        const auto fields = Split(line, '\t');
        const std::string_view tag = fields[0];
        if (!header_seen) {
            header_seen = true;
            if (tag == "OK") {
                out.ok = true;
                continue;
            }
            if (tag == "ERROR") {
                out.ok = false;
                out.error_kind = fields.size() > 1 ? std::string(fields[1]) : "DESCONOCIDO";
                continue;
            }
            out.ok = false;
            out.error_kind = "PROTOCOLO";
            out.messages.emplace_back("Respuesta con formato desconocido");
            return out;
        }
        if (tag == "MSG") {
            out.messages.push_back(fields.size() > 1 ? UnescapeField(fields[1]) : "");
        } else if (tag == "COLUMNS") {
            for (std::size_t i = 1; i < fields.size(); ++i) out.columns.push_back(UnescapeField(fields[i]));
        } else if (tag == "TYPES") {
            for (std::size_t i = 1; i < fields.size(); ++i) out.types.emplace_back(fields[i]);
        } else if (tag == "ROW") {
            std::vector<std::string> row;
            for (std::size_t i = 1; i < fields.size(); ++i) row.push_back(UnescapeField(fields[i]));
            out.rows.push_back(std::move(row));
        } else if (tag == "STATS") {
            for (std::size_t i = 1; i < fields.size(); ++i) {
                const std::string_view f = fields[i];
                const std::size_t eq = f.find('=');
                if (eq == std::string_view::npos) continue;
                const std::string key(f.substr(0, eq));
                const std::string val(f.substr(eq + 1));
                if (key == "rows") out.row_count = static_cast<std::size_t>(std::stoull(val));
                else if (key == "time_ms") out.server_time_ms = std::stod(val);
                else if (key == "index") out.used_index = (val == "1");
                else if (key == "examined") out.examined = std::stoull(val);
                else if (key == "pages") out.pages = std::stoull(val);
            }
        }
    }
    if (!header_seen) {
        out.error_kind = "PROTOCOLO";
        out.messages.emplace_back("Respuesta vacía");
    }
    return out;
}

}  // namespace minidb::net
