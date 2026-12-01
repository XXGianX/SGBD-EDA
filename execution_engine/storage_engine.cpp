#include "execution_engine/storage_engine.hpp"

#include <algorithm>
#include <exception>

#include "execution_engine/execution_error.hpp"
#include "minidb/common/serialization.hpp"

namespace minidb::exec {
namespace {

// Tipo de página de la cabecera del Árbol B+ (ver src/index/bplus_tree.cpp).
constexpr std::uint8_t kBTreeHeaderPageType = 8;

const std::filesystem::path& RequireExisting(const std::filesystem::path& path) {
    // DiskManager crearía un archivo vacío si no existe; un servidor de solo lectura
    // jamás debe fabricar tablas, así que se comprueba antes.
    if (!std::filesystem::exists(path)) {
        throw ExecutionError("El archivo de la tabla ya no existe: " + path.string());
    }
    return path;
}

semantic::DataType ToDataType(ColumnType type) {
    switch (type) {
        case ColumnType::kInteger: return semantic::DataType::kInt;
        case ColumnType::kVarchar: return semantic::DataType::kVarchar;
        case ColumnType::kFloat: return semantic::DataType::kFloat;
        case ColumnType::kBoolean: return semantic::DataType::kBoolean;
        case ColumnType::kVector: break;
    }
    return semantic::DataType::kUnknown;
}

}  // namespace

// ---------------------------------------------------------------- TableScanner

TableScanner::TableScanner(const TableInfo& info, std::shared_mutex& table_mutex, std::size_t frames)
    : lock_(table_mutex),
      disk_(RequireExisting(info.path)),
      pool_(disk_, frames),
      catalog_(pool_, /*create=*/false),
      heap_(pool_, catalog_),
      iterator_(heap_.Begin()) {
    if (info.has_btree_index) {
        btree_ = std::make_unique<BPlusTree>(pool_, info.index_header_page_id);
    }
}

std::optional<Record> TableScanner::Next() {
    auto next = iterator_.Next();
    if (!next.has_value()) {
        return std::nullopt;
    }
    return std::move(next->second);
}

std::optional<Record> TableScanner::LookupByKey(std::int32_t key) {
    if (!btree_) {
        throw ExecutionError("La tabla no tiene índice B+ disponible");
    }
    const std::optional<RecordId> rid = btree_->Search(key);
    if (!rid.has_value()) {
        return std::nullopt;
    }
    return heap_.GetRecord(*rid);
}

// --------------------------------------------------------------- StorageEngine

StorageEngine::StorageEngine(std::filesystem::path data_directory, std::size_t frames_per_scanner)
    : data_directory_(std::move(data_directory)), frames_per_scanner_(frames_per_scanner) {
    if (frames_per_scanner_ < 8) {
        frames_per_scanner_ = 8;  // el peor caso de la Fase 1 fija 6 páginas a la vez
    }
    DiscoverTables();
}

void StorageEngine::DiscoverTables() {
    if (!std::filesystem::is_directory(data_directory_)) {
        throw ExecutionError("El directorio de datos no existe: " + data_directory_.string());
    }

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(data_directory_)) {
        if (entry.is_regular_file() && entry.path().extension() == ".db") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);

    for (const auto& path : files) {
        try {
            DiskManager disk(path);
            BufferPoolManager pool(disk, 8);
            Catalog catalog(pool, /*create=*/false);
            if (!catalog.HasTable()) {
                warnings_.push_back(path.filename().string() + ": no contiene ninguna tabla");
                continue;
            }

            auto entry = std::make_unique<TableEntry>();
            TableInfo& info = entry->info;
            info.name = catalog.TableName();
            info.path = path;
            info.schema = catalog.GetSchema();
            info.record_count = catalog.RecordCount();
            info.index_header_page_id = catalog.IndexHeaderPageId();

            const bool has_vector = std::ranges::any_of(info.schema.Columns(), [](const Column& c) {
                return c.type == ColumnType::kVector;
            });
            if (has_vector) {
                warnings_.push_back(info.name + ": se omite (columnas VECTOR no soportadas por SELECT)");
                continue;
            }

            if (info.index_header_page_id != kInvalidPageId &&
                info.index_header_page_id < disk.PageCount()) {
                PageGuard guard = FetchGuarded(pool, info.index_header_page_id);
                info.has_btree_index =
                    serialization::ReadU8(guard.Data(), 0) == kBTreeHeaderPageType;
            }

            const std::string key = semantic::CatalogManager::ToLower(info.name);
            if (tables_.contains(key)) {
                warnings_.push_back(path.filename().string() + ": tabla duplicada '" + info.name + "'");
                continue;
            }

            std::vector<semantic::ColumnMeta> columns;
            for (std::size_t i = 0; i < info.schema.ColumnCount(); ++i) {
                const Column& col = info.schema.GetColumn(i);
                semantic::ColumnMeta meta;
                meta.name = col.name;
                meta.table_name = info.name;
                meta.type = ToDataType(col.type);
                meta.ordinal = i;
                meta.is_primary_key = col.is_primary_key;
                meta.nullable = !col.is_primary_key;
                columns.push_back(std::move(meta));
            }
            semantic_catalog_.RegisterTable(info.name, path.string(), columns);
            tables_.emplace(key, std::move(entry));
        } catch (const std::exception& error) {
            warnings_.push_back(path.filename().string() + ": " + error.what());
        }
    }
}

const TableInfo* StorageEngine::FindTable(const std::string& name) const {
    const auto it = tables_.find(semantic::CatalogManager::ToLower(name));
    return it == tables_.end() ? nullptr : &it->second->info;
}

std::vector<const TableInfo*> StorageEngine::Tables() const {
    std::vector<const TableInfo*> result;
    result.reserve(tables_.size());
    for (const auto& [key, entry] : tables_) {
        result.push_back(&entry->info);
    }
    return result;
}

std::unique_ptr<TableScanner> StorageEngine::OpenScanner(const std::string& table_name) const {
    const auto it = tables_.find(semantic::CatalogManager::ToLower(table_name));
    if (it == tables_.end()) {
        throw ExecutionError("La tabla '" + table_name + "' no existe en el almacenamiento");
    }
    return std::make_unique<TableScanner>(it->second->info, it->second->mutex, frames_per_scanner_);
}

}  // namespace minidb::exec
