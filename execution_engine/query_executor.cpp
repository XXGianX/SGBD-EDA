#include "execution_engine/query_executor.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <optional>

#include "execution_engine/execution_error.hpp"
#include "execution_engine/expression_evaluator.hpp"

namespace minidb::exec {
namespace {

using semantic::DataType;

std::string FormatCell(const Value& cell, DataType type) {
    switch (type) {
        case DataType::kInt:
            if (const auto* p = std::get_if<std::int32_t>(&cell)) return std::to_string(*p);
            break;
        case DataType::kFloat:
            if (const auto* p = std::get_if<float>(&cell)) {
                std::array<char, 48> buffer{};
                const auto res = std::to_chars(buffer.data(), buffer.data() + buffer.size(), *p);
                return std::string(buffer.data(), res.ptr);  // representación más corta que reproduce el valor
            }
            break;
        case DataType::kVarchar:
            if (const auto* p = std::get_if<std::string>(&cell)) return *p;
            break;
        case DataType::kBoolean:
            if (const auto* p = std::get_if<std::int32_t>(&cell)) return *p != 0 ? "true" : "false";
            break;
        default:
            break;
    }
    throw ExecutionError("Valor en disco incompatible con el tipo de la columna proyectada");
}

/// Busca, entre las conjunciones de nivel superior del WHERE (a AND b AND ...), una
/// igualdad `clave_primaria = <entero>` que permita ir directo al índice.
std::optional<std::int32_t> FindPrimaryKeyEquality(const semantic::ExprNode* node,
                                                   std::size_t pk_ordinal) {
    const auto* bin = dynamic_cast<const semantic::BinaryExprNode*>(node);
    if (bin == nullptr) {
        return std::nullopt;
    }
    const std::string op = semantic::CatalogManager::ToLower(bin->op);
    if (op == "and") {
        if (auto left = FindPrimaryKeyEquality(bin->left.get(), pk_ordinal)) return left;
        return FindPrimaryKeyEquality(bin->right.get(), pk_ordinal);
    }
    if (op != "=") {
        return std::nullopt;
    }
    const auto try_pair = [&](const semantic::ExprNode* a,
                              const semantic::ExprNode* b) -> std::optional<std::int32_t> {
        const auto* col = dynamic_cast<const semantic::ColumnNode*>(a);
        const auto* lit = dynamic_cast<const semantic::LiteralNode*>(b);
        if (col == nullptr || lit == nullptr || !col->ordinal.has_value() ||
            *col->ordinal != pk_ordinal || lit->inferred_type != DataType::kInt) {
            return std::nullopt;
        }
        std::int64_t parsed = 0;
        const auto res = std::from_chars(lit->value.data(), lit->value.data() + lit->value.size(), parsed);
        if (res.ec != std::errc() || parsed < INT32_MIN || parsed > INT32_MAX) {
            return std::nullopt;  // fuera del dominio INT: el escaneo dará 0 filas sin error
        }
        return static_cast<std::int32_t>(parsed);
    };
    if (auto k = try_pair(bin->left.get(), bin->right.get())) return k;
    return try_pair(bin->right.get(), bin->left.get());
}

}  // namespace

QueryResult QueryExecutor::Execute(const semantic::SelectStmtNode& stmt) const {
    const auto started = std::chrono::steady_clock::now();

    std::unique_ptr<TableScanner> scanner = storage_.OpenScanner(stmt.table_name);
    const Schema& schema = scanner->GetSchema();

    QueryResult result;
    for (const auto& col : stmt.columns) {
        if (!col->ordinal.has_value()) {
            throw ExecutionError("La columna '" + col->name + "' no fue resuelta por el analizador semántico");
        }
        result.column_names.push_back(schema.GetColumn(*col->ordinal).name);
        result.column_types.push_back(semantic::DataTypeName(col->inferred_type));
    }

    const auto process = [&](const Record& row) {
        ++result.tuples_examined;
        if (!ExpressionEvaluator::EvaluatePredicate(stmt.where_clause.get(), row)) {
            return;
        }
        std::vector<std::string> out;
        out.reserve(stmt.columns.size());
        for (const auto& col : stmt.columns) {
            out.push_back(FormatCell(row.GetValue(*col->ordinal), col->inferred_type));
        }
        result.rows.push_back(std::move(out));
    };

    std::optional<std::int32_t> key;
    if (scanner->HasIndex()) {
        key = FindPrimaryKeyEquality(stmt.where_clause.get(), schema.PrimaryKeyIndex());
    }

    if (key.has_value()) {
        result.used_index = true;
        if (const auto row = scanner->LookupByKey(*key)) {
            process(*row);  // el WHERE completo se reevalúa sobre la tupla recuperada
        }
    } else {
        while (const auto row = scanner->Next()) {
            process(*row);
        }
    }

    result.pages_read = scanner->DiskReads();
    result.elapsed_ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - started).count();
    return result;
}

}  // namespace minidb::exec
