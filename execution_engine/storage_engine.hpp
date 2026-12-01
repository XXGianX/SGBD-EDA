#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

#include "minidb/buffer/buffer_pool_manager.hpp"
#include "minidb/catalog/catalog.hpp"
#include "minidb/index/bplus_tree.hpp"
#include "minidb/storage/disk_manager.hpp"
#include "minidb/storage/record.hpp"
#include "minidb/storage/table_heap.hpp"
#include "semantic_analyzer/catalog_manager.hpp"

namespace minidb::exec {

/// Metadatos inmutables de una tabla descubierta en el directorio de datos.
struct TableInfo {
    std::string name;
    std::filesystem::path path;
    Schema schema;
    PageId index_header_page_id = kInvalidPageId;
    bool has_btree_index = false;
    std::uint64_t record_count = 0;
};

/// Tabla + el mutex que la protege. Los lectores toman `shared_lock`; cualquier
/// futuro escritor (INSERT/UPDATE) tomaría `unique_lock` sin cambiar a los lectores.
struct TableEntry {
    TableInfo info;
    mutable std::shared_mutex mutex;
};

/// Cursor de lectura de UNA consulta sobre UNA tabla.
///
/// Estrategia de thread-safety: cada TableScanner abre su propio descriptor de
/// archivo (DiskManager), su propio BufferPoolManager y su propio Catalog. No hay
/// ningún objeto mutable compartido entre hilos, de modo que seekg/read de una
/// consulta nunca pisa el puntero de archivo de otra. Mientras dura el cursor
/// mantiene un std::shared_lock sobre la tabla (lectores concurrentes sin bloqueo
/// mutuo, y compatibles con un escritor exclusivo en el futuro).
class TableScanner {
public:
    TableScanner(const TableInfo& info, std::shared_mutex& table_mutex, std::size_t frames);

    TableScanner(const TableScanner&) = delete;
    TableScanner& operator=(const TableScanner&) = delete;

    [[nodiscard]] const Schema& GetSchema() const { return catalog_.GetSchema(); }
    [[nodiscard]] bool HasIndex() const { return btree_ != nullptr; }

    /// Siguiente tupla (acceso secuencial, SeqScan) o std::nullopt al final.
    [[nodiscard]] std::optional<Record> Next();

    /// Acceso indexado directo por clave primaria (Árbol B+ de la Fase 1).
    [[nodiscard]] std::optional<Record> LookupByKey(std::int32_t key);

    /// Lecturas físicas de página realizadas por este cursor.
    [[nodiscard]] std::uint64_t DiskReads() const { return pool_.Statistics().disk_reads; }

private:
    std::shared_lock<std::shared_mutex> lock_;
    DiskManager disk_;
    BufferPoolManager pool_;
    Catalog catalog_;
    TableHeap heap_;
    TableHeap::Iterator iterator_;
    std::unique_ptr<BPlusTree> btree_;
};

/// Adaptador de almacenamiento thread-safe. Se construye una vez al arrancar el
/// servidor (descubre las tablas *.db y arma el CatalogManager semántico) y a
/// partir de ahí es de solo lectura: todos sus métodos const se pueden llamar
/// desde cualquier hilo.
class StorageEngine {
public:
    explicit StorageEngine(std::filesystem::path data_directory, std::size_t frames_per_scanner = 32);

    [[nodiscard]] const semantic::CatalogManager& SemanticCatalog() const { return semantic_catalog_; }
    [[nodiscard]] const TableInfo* FindTable(const std::string& name) const;
    [[nodiscard]] std::vector<const TableInfo*> Tables() const;
    [[nodiscard]] const std::vector<std::string>& Warnings() const { return warnings_; }

    [[nodiscard]] std::unique_ptr<TableScanner> OpenScanner(const std::string& table_name) const;

private:
    void DiscoverTables();

    std::filesystem::path data_directory_;
    std::size_t frames_per_scanner_;
    std::map<std::string, std::unique_ptr<TableEntry>> tables_;  // clave: nombre en minúsculas
    semantic::CatalogManager semantic_catalog_;
    std::vector<std::string> warnings_;
};

}  // namespace minidb::exec
