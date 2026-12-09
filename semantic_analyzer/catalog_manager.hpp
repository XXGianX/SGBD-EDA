#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace minidb::semantic {
// Definicion de Atributos semanticos
enum class DataType {
    kInt,
    kFloat,
    kVarchar,
    kBoolean,
    kUnknown,
    kError
};

inline std::string DataTypeName(DataType type) {
    switch (type) {
        case DataType::kInt: return "INT";
        case DataType::kFloat: return "FLOAT";
        case DataType::kVarchar: return "VARCHAR";
        case DataType::kBoolean: return "BOOLEAN";
        case DataType::kUnknown: return "UNKNOWN";
        case DataType::kError: return "ERROR";
    }
    return "UNKNOWN";
}

struct ColumnMeta {
    std::string name;
    std::string table_name;
    DataType type = DataType::kUnknown;
    std::size_t ordinal = 0;
    bool is_primary_key = false;
    bool nullable = true;
};

// Estructura del catalogo
struct TableMeta {
    std::string name;
    std::string storage_id;
    std::vector<ColumnMeta> columns;
    std::unordered_map<std::string, std::size_t> col_index;
};

class CatalogManager {
public:
    void RegisterTable(const std::string& name,
                       const std::string& storage_id,
                       const std::vector<ColumnMeta>& cols) {
        TableMeta meta;
        meta.name = name;
        meta.storage_id = storage_id;
        meta.columns.reserve(cols.size());

        for (std::size_t i = 0; i < cols.size(); ++i) {
            ColumnMeta col = cols[i];
            col.table_name = name;
            col.ordinal = i;
            meta.col_index[ToLower(col.name)] = i;
            meta.columns.push_back(std::move(col));
        }

        tables_[ToLower(name)] = std::move(meta);
    }

    [[nodiscard]] const TableMeta* FindTable(const std::string& name) const {
        const auto it = tables_.find(ToLower(name));
        return (it != tables_.end()) ? &it->second : nullptr;
    }

    [[nodiscard]] const ColumnMeta* FindColumn(const std::string& table_name,
                                               const std::string& col_name) const {
        const TableMeta* table = FindTable(table_name);
        if (!table) {
            return nullptr;
        }
        const auto it = table->col_index.find(ToLower(col_name));
        return (it != table->col_index.end()) ? &table->columns[it->second] : nullptr;
    }

    static std::string ToLower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return s;
    }

private:
    std::unordered_map<std::string, TableMeta> tables_;
};

}  // namespace minidb::semantic