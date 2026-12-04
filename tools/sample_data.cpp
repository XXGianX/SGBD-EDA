#include "tools/sample_data.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <utility>

#include "minidb/buffer/buffer_pool_manager.hpp"
#include "minidb/catalog/catalog.hpp"
#include "minidb/index/bplus_tree.hpp"
#include "minidb/storage/disk_manager.hpp"
#include "minidb/storage/record.hpp"
#include "minidb/storage/table_heap.hpp"

namespace minidb::tools {
namespace {

/// Generador xorshift64*: determinista y idéntico en cualquier plataforma.
class Rng {
public:
    explicit Rng(std::uint64_t seed) : state_(seed) {}
    std::uint32_t Next(std::uint32_t bound) {
        state_ ^= state_ >> 12U;
        state_ ^= state_ << 25U;
        state_ ^= state_ >> 27U;
        return static_cast<std::uint32_t>((state_ * 0x2545F4914F6CDD1DULL) >> 33U) % bound;
    }

private:
    std::uint64_t state_;
};

std::string FloatText(float value) {
    std::array<char, 48> buffer{};
    const auto res = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    return std::string(buffer.data(), res.ptr);
}

struct Row {
    Record record;
    std::vector<std::string> text;
};

void WriteTable(const std::filesystem::path& path, const std::string& name, const Schema& schema,
                const std::vector<Row>& rows) {
    std::filesystem::remove(path);
    DiskManager disk(path);
    BufferPoolManager pool(disk, 64);
    Catalog catalog(pool, /*create=*/true);
    const PageId first_page = TableHeap::CreateFirstPage(pool);
    const PageId index_header = BPlusTree::Create(pool);
    catalog.CreateTable(name, schema, first_page, index_header);

    TableHeap heap(pool, catalog);
    std::vector<std::pair<std::int32_t, RecordId>> entries;
    entries.reserve(rows.size());
    for (const Row& row : rows) {
        const RecordId rid = heap.InsertRecord(row.record);
        catalog.IncrementRecordCount();
        entries.emplace_back(std::get<std::int32_t>(row.record.GetValue(schema.PrimaryKeyIndex())), rid);
    }
    BPlusTree tree(pool, index_header);
    tree.BulkLoad(entries);

    catalog.Flush();
    pool.FlushAllPages();
    disk.Flush();
}

void WriteCsv(const std::filesystem::path& path, const GeneratedTable& table) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path);
    for (std::size_t i = 0; i < table.columns.size(); ++i) out << (i ? "," : "") << table.columns[i];
    out << '\n';
    for (const auto& row : table.rows) {
        for (std::size_t i = 0; i < row.size(); ++i) out << (i ? "," : "") << row[i];
        out << '\n';
    }
}

constexpr std::array<const char*, 12> kFirstNames = {"Ana",    "Luis",  "María",  "José",   "Carmen", "Pedro",
                                                     "Lucía",  "Iván",  "Sofía",  "Andrés", "Rosa",   "Hugo"};
constexpr std::array<const char*, 10> kLastNames = {"Quispe", "Mamani",  "Condori", "Huamán", "Flores",
                                                    "Ñahui",  "Cáceres", "Vargas",  "Peralta", "Núñez"};
constexpr std::array<const char*, 8> kCategories = {"Laptop", "Teclado", "Monitor", "Mouse",
                                                    "Cámara", "Parlante", "Disco", "Router"};

}  // namespace

std::vector<GeneratedTable> GenerateDataset(const std::filesystem::path& directory,
                                            const DatasetSizes& sizes, bool write_csv) {
    std::filesystem::create_directories(directory);
    std::vector<GeneratedTable> tables;

    // ---- usuarios(id INT PK, nombre VARCHAR(40), edad INT, activo BOOLEAN)
    {
        const Schema schema({{"id", ColumnType::kInteger, 0, true},
                             {"nombre", ColumnType::kVarchar, 40, false},
                             {"edad", ColumnType::kInteger, 0, false},
                             {"activo", ColumnType::kBoolean, 0, false}});
        Rng rng(0xA11CEULL);
        std::vector<Row> rows;
        GeneratedTable gt{"usuarios", {"id", "nombre", "edad", "activo"}, {}};
        for (std::size_t i = 1; i <= sizes.usuarios; ++i) {
            const auto id = static_cast<std::int32_t>(i);
            const std::string nombre = std::string(kFirstNames[rng.Next(kFirstNames.size())]) + " " +
                                       kLastNames[rng.Next(kLastNames.size())];
            const auto edad = static_cast<std::int32_t>(18 + rng.Next(53));  // 18..70
            const std::int32_t activo = rng.Next(100) < 70 ? 1 : 0;
            rows.push_back({Record({Value(id), Value(nombre), Value(edad), Value(activo)}),
                            {std::to_string(id), nombre, std::to_string(edad), activo ? "true" : "false"}});
        }
        WriteTable(directory / "usuarios.db", "usuarios", schema, rows);
        for (auto& r : rows) gt.rows.push_back(std::move(r.text));
        tables.push_back(std::move(gt));
    }

    // ---- productos(id INT PK, titulo VARCHAR(60), precio FLOAT, stock INT)
    {
        const Schema schema({{"id", ColumnType::kInteger, 0, true},
                             {"titulo", ColumnType::kVarchar, 60, false},
                             {"precio", ColumnType::kFloat, 0, false},
                             {"stock", ColumnType::kInteger, 0, false}});
        Rng rng(0xB0B0ULL);
        std::vector<Row> rows;
        GeneratedTable gt{"productos", {"id", "titulo", "precio", "stock"}, {}};
        for (std::size_t i = 1; i <= sizes.productos; ++i) {
            const auto id = static_cast<std::int32_t>(i);
            const std::string titulo = std::string(kCategories[rng.Next(kCategories.size())]) + " modelo " +
                                       std::to_string(i);
            const float precio = static_cast<float>(100 + rng.Next(99900)) / 100.0F;  // 1.00 .. 999.99
            const auto stock = static_cast<std::int32_t>(rng.Next(501));
            rows.push_back({Record({Value(id), Value(titulo), Value(precio), Value(stock)}),
                            {std::to_string(id), titulo, FloatText(precio), std::to_string(stock)}});
        }
        WriteTable(directory / "productos.db", "productos", schema, rows);
        for (auto& r : rows) gt.rows.push_back(std::move(r.text));
        tables.push_back(std::move(gt));
    }

    // ---- pedidos(id INT PK, usuario_id INT, total FLOAT)
    {
        const Schema schema({{"id", ColumnType::kInteger, 0, true},
                             {"usuario_id", ColumnType::kInteger, 0, false},
                             {"total", ColumnType::kFloat, 0, false}});
        Rng rng(0xC0FFEEULL);
        std::vector<Row> rows;
        GeneratedTable gt{"pedidos", {"id", "usuario_id", "total"}, {}};
        for (std::size_t i = 1; i <= sizes.pedidos; ++i) {
            const auto id = static_cast<std::int32_t>(i);
            const auto usuario = static_cast<std::int32_t>(1 + rng.Next(static_cast<std::uint32_t>(sizes.usuarios)));
            const float total = static_cast<float>(500 + rng.Next(499500)) / 100.0F;  // 5.00 .. 4999.99
            rows.push_back({Record({Value(id), Value(usuario), Value(total)}),
                            {std::to_string(id), std::to_string(usuario), FloatText(total)}});
        }
        WriteTable(directory / "pedidos.db", "pedidos", schema, rows);
        for (auto& r : rows) gt.rows.push_back(std::move(r.text));
        tables.push_back(std::move(gt));
    }

    if (write_csv) {
        for (const auto& t : tables) WriteCsv(directory / "csv" / (t.name + ".csv"), t);
    }
    return tables;
}

}  // namespace minidb::tools
