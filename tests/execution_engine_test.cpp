// Pruebas del motor de ejecución: lectura de disco, evaluador WHERE/SELECT, errores
// por fase y lecturas concurrentes. Los resultados se comparan contra un ORÁCULO
// independiente (las filas de texto con las que se generó el dataset).

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "execution_engine/query_pipeline.hpp"
#include "execution_engine/storage_engine.hpp"
#include "test_helpers.hpp"
#include "tools/sample_data.hpp"

namespace minidb::exec {
namespace {

using Row = std::vector<std::string>;

class ExecutionEngineTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        dir_ = std::filesystem::temp_directory_path() / ("minidb_exec_test_" + std::to_string(::getpid()));
        tables_ = tools::GenerateDataset(dir_, tools::DatasetSizes{}, /*write_csv=*/false);
        storage_ = std::make_unique<StorageEngine>(dir_);
    }
    static void TearDownTestSuite() {
        storage_.reset();
        std::error_code ignored;
        std::filesystem::remove_all(dir_, ignored);
    }

    static const tools::GeneratedTable& Table(const std::string& name) {
        for (const auto& t : tables_) {
            if (t.name == name) return t;
        }
        throw std::runtime_error("tabla de prueba inexistente");
    }

    /// Filas esperadas: filtra el oráculo y proyecta las columnas pedidas.
    static std::vector<Row> Expected(const std::string& table, const std::vector<std::string>& cols,
                                     const std::function<bool(const Row&)>& pred) {
        const auto& t = Table(table);
        std::vector<std::size_t> idx;
        for (const auto& c : cols) {
            idx.push_back(static_cast<std::size_t>(std::ranges::find(t.columns, c) - t.columns.begin()));
        }
        std::vector<Row> out;
        for (const auto& row : t.rows) {
            if (!pred(row)) continue;
            Row r;
            for (const auto i : idx) r.push_back(row[i]);
            out.push_back(std::move(r));
        }
        return out;
    }

    static PipelineResponse Run(const std::string& sql) { return RunQuery(*storage_, sql); }

    static std::filesystem::path dir_;
    static std::vector<tools::GeneratedTable> tables_;
    static std::unique_ptr<StorageEngine> storage_;
};

std::filesystem::path ExecutionEngineTest::dir_;
std::vector<tools::GeneratedTable> ExecutionEngineTest::tables_;
std::unique_ptr<StorageEngine> ExecutionEngineTest::storage_;

// Literal FLOAT -> float32, igual que la regla del evaluador (comparación en simple precisión).
float F(const std::string& text) { return std::stof(text); }

TEST_F(ExecutionEngineTest, DatasetHasAtLeastOneThousandRowsPerTable) {
    ASSERT_EQ(storage_->Tables().size(), 3U);
    for (const auto* t : storage_->Tables()) {
        EXPECT_GE(t->record_count, 1000U) << t->name;
        EXPECT_TRUE(t->has_btree_index) << t->name;
    }
}

TEST_F(ExecutionEngineTest, SelectStarReturnsEveryRowWithCorrectTypes) {
    for (const std::string name : {"usuarios", "productos", "pedidos"}) {
        const auto r = Run("SELECT * FROM " + name + ";");
        ASSERT_TRUE(r.ok) << name;
        EXPECT_EQ(r.result.rows, Table(name).rows) << name;  // tipos y valores exactos tras deserializar
    }
}

TEST_F(ExecutionEngineTest, PartialProjectionKeepsRequestedOrder) {
    const auto r = Run("SELECT activo, nombre FROM usuarios;");
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.result.column_names, (std::vector<std::string>{"activo", "nombre"}));
    EXPECT_EQ(r.result.rows, Expected("usuarios", {"activo", "nombre"}, [](const Row&) { return true; }));
}

TEST_F(ExecutionEngineTest, RelationalOperatorsOnAllTypes) {
    struct Case {
        std::string sql;
        std::string table;
        std::function<bool(const Row&)> pred;
    };
    const std::vector<Case> cases = {
        {"SELECT id FROM usuarios WHERE edad > 40;", "usuarios", [](const Row& r) { return std::stoi(r[2]) > 40; }},
        {"SELECT id FROM usuarios WHERE edad >= 40;", "usuarios", [](const Row& r) { return std::stoi(r[2]) >= 40; }},
        {"SELECT id FROM usuarios WHERE edad < 25;", "usuarios", [](const Row& r) { return std::stoi(r[2]) < 25; }},
        {"SELECT id FROM usuarios WHERE edad <= 25;", "usuarios", [](const Row& r) { return std::stoi(r[2]) <= 25; }},
        {"SELECT id FROM usuarios WHERE edad = 33;", "usuarios", [](const Row& r) { return std::stoi(r[2]) == 33; }},
        {"SELECT id FROM usuarios WHERE edad <> 33;", "usuarios", [](const Row& r) { return std::stoi(r[2]) != 33; }},
        {"SELECT id FROM usuarios WHERE nombre = 'Ana Quispe';", "usuarios", [](const Row& r) { return r[1] == "Ana Quispe"; }},
        {"SELECT id FROM usuarios WHERE nombre > 'M';", "usuarios", [](const Row& r) { return r[1] > "M"; }},
        {"SELECT id FROM usuarios WHERE activo = true;", "usuarios", [](const Row& r) { return r[3] == "true"; }},
        {"SELECT id FROM usuarios WHERE activo <> true;", "usuarios", [](const Row& r) { return r[3] != "true"; }},
        {"SELECT id FROM productos WHERE precio > 500;", "productos", [](const Row& r) { return F(r[2]) > 500.0F; }},
        {"SELECT id FROM productos WHERE precio <= 99.5;", "productos", [](const Row& r) { return F(r[2]) <= F("99.5"); }},
        {"SELECT id FROM productos WHERE stock = 0;", "productos", [](const Row& r) { return std::stoi(r[3]) == 0; }},
    };
    for (const auto& c : cases) {
        const auto r = Run(c.sql);
        ASSERT_TRUE(r.ok) << c.sql;
        EXPECT_EQ(r.result.rows, Expected(c.table, {"id"}, c.pred)) << c.sql;
    }
}

TEST_F(ExecutionEngineTest, FloatEqualityMatchesStoredSinglePrecisionValue) {
    // Toma un precio real del dataset (p. ej. 123.45): `=` debe encontrarlo aunque 123.45 no sea exacto en binario.
    const auto& row = Table("productos").rows[10];
    const auto r = Run("SELECT id, precio FROM productos WHERE precio = " + row[2] + ";");
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.result.rows, Expected("productos", {"id", "precio"},
                                      [&](const Row& x) { return F(x[2]) == F(row[2]); }));
    EXPECT_GE(r.result.rows.size(), 1U);
}

TEST_F(ExecutionEngineTest, IntToFloatPromotion) {
    const auto r = Run("SELECT id FROM pedidos WHERE total > 1000;");  // INT literal vs FLOAT
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.result.rows, Expected("pedidos", {"id"}, [](const Row& x) { return F(x[2]) > 1000.0F; }));
}

TEST_F(ExecutionEngineTest, CompoundFiltersAndPrecedence) {
    const auto both = Run("SELECT id FROM usuarios WHERE edad >= 30 AND activo = true;");
    ASSERT_TRUE(both.ok);
    EXPECT_EQ(both.result.rows, Expected("usuarios", {"id"}, [](const Row& r) {
                  return std::stoi(r[2]) >= 30 && r[3] == "true";
              }));

    // AND liga más fuerte que OR: a OR b AND c  ==  a OR (b AND c)
    const auto prec = Run("SELECT id FROM usuarios WHERE edad < 20 OR edad > 60 AND activo = true;");
    ASSERT_TRUE(prec.ok);
    EXPECT_EQ(prec.result.rows, Expected("usuarios", {"id"}, [](const Row& r) {
                  const int e = std::stoi(r[2]);
                  return e < 20 || (e > 60 && r[3] == "true");
              }));

    const auto mixed = Run("SELECT id FROM usuarios WHERE edad > 60 AND activo = true OR edad < 20 AND activo = false;");
    ASSERT_TRUE(mixed.ok);
    EXPECT_EQ(mixed.result.rows, Expected("usuarios", {"id"}, [](const Row& r) {
                  const int e = std::stoi(r[2]);
                  return (e > 60 && r[3] == "true") || (e < 20 && r[3] == "false");
              }));
}

TEST_F(ExecutionEngineTest, ValidQueryWithNoMatchesReturnsZeroRowsWithoutError) {
    const auto r = Run("SELECT * FROM usuarios WHERE edad > 1000;");
    ASSERT_TRUE(r.ok);
    EXPECT_TRUE(r.result.rows.empty());
    EXPECT_EQ(r.result.column_names.size(), 4U);
}

TEST_F(ExecutionEngineTest, PrimaryKeyEqualityUsesBPlusTreeIndex) {
    const auto hit = Run("SELECT * FROM usuarios WHERE id = 1234;");
    ASSERT_TRUE(hit.ok);
    EXPECT_TRUE(hit.result.used_index);
    ASSERT_EQ(hit.result.rows.size(), 1U);
    EXPECT_EQ(hit.result.rows[0], Table("usuarios").rows[1233]);
    EXPECT_EQ(hit.result.tuples_examined, 1U);

    const auto reversed = Run("SELECT nombre FROM usuarios WHERE 1 = 1;");  // sin columna: error semántico/sintáctico
    EXPECT_FALSE(reversed.ok);

    const auto miss = Run("SELECT * FROM usuarios WHERE id = 999999;");
    ASSERT_TRUE(miss.ok);
    EXPECT_TRUE(miss.result.used_index);
    EXPECT_TRUE(miss.result.rows.empty());

    // El resto del WHERE se sigue evaluando sobre la tupla recuperada.
    const auto filtered = Run("SELECT id FROM usuarios WHERE id = 7 AND edad > 1000;");
    ASSERT_TRUE(filtered.ok);
    EXPECT_TRUE(filtered.result.used_index);
    EXPECT_TRUE(filtered.result.rows.empty());

    // Sin igualdad sobre la clave: recorrido secuencial.
    const auto scan = Run("SELECT id FROM usuarios WHERE id > 1990;");
    ASSERT_TRUE(scan.ok);
    EXPECT_FALSE(scan.result.used_index);
    EXPECT_EQ(scan.result.rows.size(), 10U);
}

TEST_F(ExecutionEngineTest, ErrorsAreClassifiedByPhase) {
    EXPECT_EQ(Run("SELECT @ FROM usuarios;").error_kind, "LEXICO");
    EXPECT_EQ(Run("SELECT 'abc FROM usuarios;").error_kind, "LEXICO");
    EXPECT_EQ(Run("SELECT FROM usuarios;").error_kind, "SINTACTICO");
    EXPECT_EQ(Run("SELECT * usuarios;").error_kind, "SINTACTICO");
    EXPECT_EQ(Run("SELECT * FROM usuarios").error_kind, "SINTACTICO");  // falta ';'
    EXPECT_EQ(Run("   ").error_kind, "SINTACTICO");
    EXPECT_EQ(Run("SELECT * FROM fantasma;").error_kind, "SEMANTICO");
    EXPECT_EQ(Run("SELECT nada FROM usuarios;").error_kind, "SEMANTICO");
    EXPECT_EQ(Run("SELECT * FROM usuarios WHERE nombre > 5;").error_kind, "SEMANTICO");
    for (const auto* sql : {"SELECT @ FROM usuarios;", "SELECT * FROM fantasma;"}) {
        EXPECT_FALSE(Run(sql).messages.empty());
    }
    // Tras los errores el motor sigue funcionando.
    EXPECT_TRUE(Run("SELECT id FROM usuarios WHERE id = 1;").ok);
}

TEST_F(ExecutionEngineTest, ConcurrentReadersGetExactlyTheirOwnResults) {
    struct Job {
        std::string sql;
        std::vector<Row> expected;
    };
    std::vector<Job> jobs;
    jobs.push_back({"SELECT id, nombre FROM usuarios WHERE edad > 50;",
                    Expected("usuarios", {"id", "nombre"}, [](const Row& r) { return std::stoi(r[2]) > 50; })});
    jobs.push_back({"SELECT * FROM productos WHERE stock < 20;",
                    Expected("productos", {"id", "titulo", "precio", "stock"},
                             [](const Row& r) { return std::stoi(r[3]) < 20; })});
    jobs.push_back({"SELECT id, total FROM pedidos WHERE total >= 2500;",
                    Expected("pedidos", {"id", "total"}, [](const Row& r) { return F(r[2]) >= 2500.0F; })});
    jobs.push_back({"SELECT * FROM usuarios WHERE id = 42;",
                    Expected("usuarios", {"id", "nombre", "edad", "activo"},
                             [](const Row& r) { return r[0] == "42"; })});
    jobs.push_back({"SELECT id FROM pedidos WHERE usuario_id = 10;",
                    Expected("pedidos", {"id"}, [](const Row& r) { return r[1] == "10"; })});

    constexpr int kThreads = 12;
    constexpr int kIterations = 25;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < kIterations; ++i) {
                const Job& job = jobs[static_cast<std::size_t>(t + i) % jobs.size()];
                const auto r = RunQuery(*storage_, job.sql);
                if (!r.ok || r.result.rows != job.expected) ++failures;
            }
        });
    }
    for (auto& th : threads) th.join();
    EXPECT_EQ(failures.load(), 0);
}

TEST_F(ExecutionEngineTest, ScannerDoesNotModifyTheDataFile) {
    const auto path = storage_->FindTable("usuarios")->path;
    const auto size_before = std::filesystem::file_size(path);
    const auto time_before = std::filesystem::last_write_time(path);
    (void)Run("SELECT * FROM usuarios;");
    EXPECT_EQ(std::filesystem::file_size(path), size_before);
    EXPECT_EQ(std::filesystem::last_write_time(path), time_before);
}

}  // namespace
}  // namespace minidb::exec
