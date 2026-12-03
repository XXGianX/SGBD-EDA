#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "execution_engine/query_pipeline.hpp"

namespace minidb::net {

/// Protocolo de mensajería sobre TCP
/// ---------------------------------
/// Cada mensaje (petición o respuesta) es una TRAMA:
///
///     +----------------------+---------------------------+
///     | longitud (4 bytes BE)|  payload (longitud bytes) |
///     +----------------------+---------------------------+
///
/// El prefijo de longitud (big-endian) delimita la trama sin depender del contenido,
/// por lo que el receptor lee de forma fragmentada (recv devuelve menos bytes que los
/// pedidos) hasta completarla. No hay delimitador <EOF> que pueda aparecer dentro de
/// un dato.
///
/// Petición : payload = sentencia SQL en UTF-8 (terminada en ';').
/// Respuesta: payload de texto, líneas separadas por '\n', campos por '\t':
///
///   OK                                   ERROR <TIPO>
///   COLUMNS \t c1 \t c2 ...              MSG \t <mensaje 1>
///   TYPES   \t t1 \t t2 ...              MSG \t <mensaje 2> ...
///   ROW     \t v1 \t v2 ...   (n veces)
///   STATS   \t rows=N \t time_ms=X \t index=0|1 \t examined=M \t pages=P
///
/// TIPO ∈ {LEXICO, SINTACTICO, SEMANTICO, EJECUCION, INTERNO, SERVIDOR}.
/// Los valores escapan '\\', '\t' y '\n' como "\\\\", "\\t" y "\\n".
inline constexpr std::size_t kMaxFrameBytes = 256U * 1024U * 1024U;
inline constexpr std::size_t kMaxRequestBytes = 1U * 1024U * 1024U;

enum class IoStatus { kOk, kClosed, kError, kTooLarge };

/// Envía una trama completa (reintenta ante envíos parciales y EINTR; no genera SIGPIPE).
[[nodiscard]] bool SendFrame(int fd, std::string_view payload);

/// Recibe una trama completa, soportando lecturas fragmentadas.
[[nodiscard]] IoStatus RecvFrame(int fd, std::string& payload, std::size_t max_bytes = kMaxFrameBytes);

[[nodiscard]] std::string EscapeField(std::string_view text);
[[nodiscard]] std::string UnescapeField(std::string_view text);

[[nodiscard]] std::string EncodeResponse(const exec::PipelineResponse& response);
[[nodiscard]] std::string EncodeError(std::string_view kind, std::string_view message);

/// Respuesta ya decodificada (lado cliente).
struct DecodedResponse {
    bool ok = false;
    std::string error_kind;
    std::vector<std::string> messages;
    std::vector<std::string> columns;
    std::vector<std::string> types;
    std::vector<std::vector<std::string>> rows;
    std::size_t row_count = 0;
    double server_time_ms = 0.0;
    bool used_index = false;
    std::uint64_t examined = 0;
    std::uint64_t pages = 0;
};

[[nodiscard]] DecodedResponse DecodeResponse(std::string_view payload);

}  // namespace minidb::net
