// Pruebas del módulo de red: tramas fragmentadas, codificación de respuestas, y un
// servidor real en el puerto efímero atendiendo varios clientes (incluida una
// desconexión abrupta y consultas inválidas).

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

#include "execution_engine/query_pipeline.hpp"
#include "execution_engine/storage_engine.hpp"
#include "network/protocol.hpp"
#include "network/tcp_client.hpp"
#include "network/tcp_server.hpp"
#include "tools/sample_data.hpp"

namespace minidb::net {
namespace {

TEST(ProtocolTest, FrameSurvivesByteByByteFragmentation) {
    int fds[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    const std::string payload(5000, 'x');
    std::thread writer([&] {
        const std::uint32_t len = static_cast<std::uint32_t>(payload.size());
        const unsigned char header[4] = {static_cast<unsigned char>(len >> 24), static_cast<unsigned char>(len >> 16),
                                         static_cast<unsigned char>(len >> 8), static_cast<unsigned char>(len)};
        for (const unsigned char b : header) {  // un byte por send: lectura fragmentada
            ASSERT_EQ(::send(fds[1], &b, 1, 0), 1);
        }
        for (std::size_t i = 0; i < payload.size(); i += 7) {
            const std::size_t n = std::min<std::size_t>(7, payload.size() - i);
            ASSERT_EQ(::send(fds[1], payload.data() + i, n, 0), static_cast<ssize_t>(n));
        }
    });
    std::string received;
    EXPECT_EQ(RecvFrame(fds[0], received), IoStatus::kOk);
    EXPECT_EQ(received, payload);
    writer.join();
    ::close(fds[0]);
    ::close(fds[1]);
}

TEST(ProtocolTest, TwoFramesBackToBackAreSeparated) {
    int fds[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    ASSERT_TRUE(SendFrame(fds[1], "uno"));
    ASSERT_TRUE(SendFrame(fds[1], "dos\ncon salto"));
    std::string a;
    std::string b;
    EXPECT_EQ(RecvFrame(fds[0], a), IoStatus::kOk);
    EXPECT_EQ(RecvFrame(fds[0], b), IoStatus::kOk);
    EXPECT_EQ(a, "uno");
    EXPECT_EQ(b, "dos\ncon salto");
    ::close(fds[1]);
    std::string c;
    EXPECT_EQ(RecvFrame(fds[0], c), IoStatus::kClosed);  // cierre limpio entre tramas
    ::close(fds[0]);
}

TEST(ProtocolTest, TruncatedFrameIsAnErrorAndOversizedIsRejected) {
    int fds[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    const unsigned char header[4] = {0, 0, 0, 100};  // promete 100 bytes
    ASSERT_EQ(::send(fds[1], header, 4, 0), 4);
    ASSERT_EQ(::send(fds[1], "abc", 3, 0), 3);
    ::close(fds[1]);  // ... y se va sin completar
    std::string out;
    EXPECT_EQ(RecvFrame(fds[0], out), IoStatus::kError);
    ::close(fds[0]);

    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    ASSERT_TRUE(SendFrame(fds[1], std::string(2000, 'z')));
    EXPECT_EQ(RecvFrame(fds[0], out, 1000), IoStatus::kTooLarge);
    ::close(fds[0]);
    ::close(fds[1]);
}

TEST(ProtocolTest, EscapeRoundTripAndResponseRoundTrip) {
    const std::string nasty = "a\tb\nc\\d\re";
    EXPECT_EQ(UnescapeField(EscapeField(nasty)), nasty);

    exec::PipelineResponse ok;
    ok.ok = true;
    ok.result.column_names = {"id", "nombre"};
    ok.result.column_types = {"INT", "VARCHAR"};
    ok.result.rows = {{"1", "Ana\tQ"}, {"2", "Luis"}};
    ok.result.elapsed_ms = 1.25;
    ok.result.used_index = true;
    const DecodedResponse d = DecodeResponse(EncodeResponse(ok));
    ASSERT_TRUE(d.ok);
    EXPECT_EQ(d.columns, ok.result.column_names);
    EXPECT_EQ(d.rows, ok.result.rows);
    EXPECT_EQ(d.row_count, 2U);
    EXPECT_TRUE(d.used_index);

    exec::PipelineResponse err;
    err.error_kind = "SEMANTICO";
    err.messages = {"mensaje 1", "mensaje\t2"};
    const DecodedResponse e = DecodeResponse(EncodeResponse(err));
    EXPECT_FALSE(e.ok);
    EXPECT_EQ(e.error_kind, "SEMANTICO");
    EXPECT_EQ(e.messages, err.messages);
}

class ServerTest : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() / ("minidb_net_test_" + std::to_string(::getpid()));
        tables_ = tools::GenerateDataset(dir_, tools::DatasetSizes{}, false);
        storage_ = std::make_unique<exec::StorageEngine>(dir_);
        server_ = std::make_unique<TcpServer>(
            0,
            [this](const SessionInfo&, const std::string& sql) {
                return EncodeResponse(exec::RunQuery(*storage_, sql));
            },
            nullptr, 64);
        port_ = server_->Start();
        runner_ = std::thread([this] { server_->Run(); });
    }
    void TearDown() override {
        server_->Stop();
        runner_.join();
        server_.reset();
        storage_.reset();
        std::error_code ignored;
        std::filesystem::remove_all(dir_, ignored);
    }

    DecodedResponse Ask(TcpClient& client, const std::string& sql) {
        std::string payload;
        std::string error;
        EXPECT_TRUE(client.Query(sql, payload, error)) << error;
        return DecodeResponse(payload);
    }

    std::filesystem::path dir_;
    std::vector<tools::GeneratedTable> tables_;
    std::unique_ptr<exec::StorageEngine> storage_;
    std::unique_ptr<TcpServer> server_;
    std::thread runner_;
    std::uint16_t port_ = 0;
};

TEST_F(ServerTest, SingleClientQueryAndErrors) {
    TcpClient c;
    std::string err;
    ASSERT_TRUE(c.Connect("127.0.0.1", port_, err)) << err;
    const auto ok = Ask(c, "SELECT id, edad FROM usuarios WHERE id = 5;");
    ASSERT_TRUE(ok.ok);
    ASSERT_EQ(ok.rows.size(), 1U);
    EXPECT_EQ(ok.rows[0][0], "5");
    EXPECT_EQ(Ask(c, "SELECT @;").error_kind, "LEXICO");
    EXPECT_EQ(Ask(c, "SELECT * FROM;").error_kind, "SINTACTICO");
    EXPECT_EQ(Ask(c, "SELECT * FROM nada;").error_kind, "SEMANTICO");
    EXPECT_TRUE(Ask(c, "SELECT * FROM usuarios WHERE edad > 999;").ok);  // 0 filas, la conexión sigue viva
}

TEST_F(ServerTest, FiveToTwelveConcurrentClientsGetTheirOwnExactResults) {
    constexpr int kClients = 12;
    constexpr int kQueries = 20;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int k = 0; k < kClients; ++k) {
        threads.emplace_back([&, k] {
            TcpClient c;
            std::string err;
            if (!c.Connect("127.0.0.1", port_, err)) { ++failures; return; }
            for (int i = 0; i < kQueries; ++i) {
                const int threshold = 18 + ((k * 7 + i * 3) % 50);
                std::string payload;
                if (!c.Query("SELECT id FROM usuarios WHERE edad = " + std::to_string(threshold) + ";", payload, err)) {
                    ++failures;
                    return;
                }
                const DecodedResponse d = DecodeResponse(payload);
                std::size_t expected = 0;
                for (const auto& row : tables_[0].rows) expected += (std::stoi(row[2]) == threshold) ? 1U : 0U;
                if (!d.ok || d.rows.size() != expected) ++failures;
                for (const auto& row : d.rows) {  // cada fila debe cumplir MI filtro: sin mezcla de tramas
                    if (std::stoi(tables_[0].rows[std::stoul(row[0]) - 1][2]) != threshold) ++failures;
                }
            }
        });
    }
    for (auto& t : threads) t.join();
    EXPECT_EQ(failures.load(), 0);
}

TEST_F(ServerTest, AbruptDisconnectDoesNotAffectOtherClientsAndFreesTheSession) {
    TcpClient survivor;
    std::string err;
    ASSERT_TRUE(survivor.Connect("127.0.0.1", port_, err));

    for (int i = 0; i < 5; ++i) {
        TcpClient victim;
        ASSERT_TRUE(victim.Connect("127.0.0.1", port_, err));
        // Envía una consulta pesada y se va SIN leer la respuesta (equivale a Ctrl+C).
        ASSERT_TRUE(SendFrame(victim.Fd(), "SELECT * FROM pedidos;"));
        victim.Close();
        // Y otro que se va a mitad de una trama.
        TcpClient half;
        ASSERT_TRUE(half.Connect("127.0.0.1", port_, err));
        const unsigned char header[4] = {0, 0, 0, 50};
        ASSERT_EQ(::send(half.Fd(), header, 4, 0), 4);
        half.Close();
        EXPECT_TRUE(Ask(survivor, "SELECT * FROM usuarios WHERE id = 3;").ok);
    }

    // Los hilos de las sesiones muertas se cosechan: quedan solo los clientes vivos.
    for (int i = 0; i < 100 && server_->ActiveClients() > 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT_EQ(server_->ActiveClients(), 1U);
    EXPECT_TRUE(Ask(survivor, "SELECT * FROM productos WHERE id = 9;").ok);
}

TEST_F(ServerTest, OversizedRequestIsRejectedAndServerKeepsServing) {
    TcpClient big;
    std::string err;
    ASSERT_TRUE(big.Connect("127.0.0.1", port_, err));
    std::string payload;
    const std::string huge(kMaxRequestBytes + 10, 'a');
    ASSERT_TRUE(SendFrame(big.Fd(), huge));
    EXPECT_EQ(RecvFrame(big.Fd(), payload), IoStatus::kOk);
    EXPECT_EQ(DecodeResponse(payload).error_kind, "SERVIDOR");

    TcpClient fine;
    ASSERT_TRUE(fine.Connect("127.0.0.1", port_, err));
    EXPECT_TRUE(Ask(fine, "SELECT id FROM usuarios WHERE id = 1;").ok);
}

}  // namespace
}  // namespace minidb::net
