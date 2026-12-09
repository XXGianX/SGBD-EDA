#include "semantic_analyzer.hpp"

#include <memory>
#include <unordered_set>

namespace minidb::semantic {

void SemanticAnalyzer::ReportError(std::string type,
                                   std::string lexeme,
                                   std::string msg,
                                   std::size_t line,
                                   std::size_t col) {
    errors_.push_back(
        SemanticError{std::move(type), std::move(lexeme), std::move(msg), line, col});
}
// resolucion de alcance 
SemanticResult SemanticAnalyzer::Analyze(SelectStmtNode& stmt) {
    errors_.clear();

    // 1. Existencia de tabla en cláusula FROM
    const TableMeta* table = catalog_.FindTable(stmt.table_name);
    if (!table) {
        ReportError("TABLA_INEXISTENTE",
                    stmt.table_name,
                    "La tabla '" + stmt.table_name + "' no existe en el catálogo del sistema.",
                    stmt.table_line,
                    stmt.table_column);
        return SemanticResult{false, errors_};
    }

    // 2. Expansión de comodín (*) o resolución y detección de duplicados en SELECT
    if (stmt.is_star) {
        stmt.columns.clear();
        stmt.columns.reserve(table->columns.size());
        for (const auto& col_meta : table->columns) {
            auto node = std::make_unique<ColumnNode>(col_meta.name, stmt.line, stmt.column);
            node->inferred_type = col_meta.type;
            node->ordinal = col_meta.ordinal;
            stmt.columns.push_back(std::move(node));
        }
    } else {
        std::unordered_set<std::string> seen_cols;
        for (auto& col_node : stmt.columns) {
            const std::string lower_name = CatalogManager::ToLower(col_node->name);
            if (seen_cols.contains(lower_name)) {
                ReportError("COLUMNA_DUPLICADA",
                            col_node->name,
                            "La columna '" + col_node->name +
                                "' está proyectada más de una vez en SELECT.",
                            col_node->line,
                            col_node->column);
            } else {
                seen_cols.insert(lower_name);
            }

            const ColumnMeta* col_meta = catalog_.FindColumn(stmt.table_name, col_node->name);
            if (!col_meta) {
                col_node->inferred_type = DataType::kError;
                ReportError("COLUMNA_INEXISTENTE",
                            col_node->name,
                            "La columna '" + col_node->name + "' no pertenece a la tabla '" +
                                stmt.table_name + "'.",
                            col_node->line,
                            col_node->column);
            } else {
                col_node->inferred_type = col_meta->type;
                col_node->ordinal = col_meta->ordinal;
            }
        }
    }

    // 3. Resolución de identificadores y verificación/coerción de tipos en WHERE
    if (stmt.where_clause) {
        CheckExpr(*stmt.where_clause, stmt.table_name);
    }

    return SemanticResult{errors_.empty(), errors_};
}

DataType SemanticAnalyzer::CheckExpr(ExprNode& expr, const std::string& table_name) {
    if (auto* col = dynamic_cast<ColumnNode*>(&expr)) {
        const ColumnMeta* meta = catalog_.FindColumn(table_name, col->name);
        if (!meta) {
            col->inferred_type = DataType::kError;
            ReportError("COLUMNA_INEXISTENTE",
                        col->name,
                        "La columna '" + col->name +
                            "' referenciada en WHERE no pertenece a la tabla '" + table_name + "'.",
                        col->line,
                        col->column);
            return DataType::kError;
        }
        col->inferred_type = meta->type;
        col->ordinal = meta->ordinal;
        return meta->type;
    }

    if (auto* lit = dynamic_cast<LiteralNode*>(&expr)) {
        return lit->inferred_type;
    }

    if (auto* bin = dynamic_cast<BinaryExprNode*>(&expr)) {
        const DataType lhs_type = CheckExpr(*bin->left, table_name);
        const DataType rhs_type = CheckExpr(*bin->right, table_name);

        if (lhs_type == DataType::kError || rhs_type == DataType::kError) {
            bin->inferred_type = DataType::kError;
            return DataType::kError;
        }

        const std::string op_lower = CatalogManager::ToLower(bin->op);

        // Operadores lógicos (AND, OR): exigen BOOLEAN en ambos operandos
        if (op_lower == "and" || op_lower == "or") {
            if (lhs_type != DataType::kBoolean || rhs_type != DataType::kBoolean) {
                bin->inferred_type = DataType::kError;
                ReportError("TIPO_INCOMPATIBLE",
                            bin->op,
                            "El operador lógico '" + bin->op +
                                "' requiere operandos BOOLEAN, pero recibió " +
                                DataTypeName(lhs_type) + " y " + DataTypeName(rhs_type) + ".",
                            bin->line,
                            bin->column);
                return DataType::kError;
            }
            bin->inferred_type = DataType::kBoolean;
            return DataType::kBoolean;
        }

        // Operadores relacionales (=, <>, <, >, <=, >=)
        const bool lhs_num = (lhs_type == DataType::kInt || lhs_type == DataType::kFloat);
        const bool rhs_num = (rhs_type == DataType::kInt || rhs_type == DataType::kFloat);

        if (lhs_num && rhs_num) {
            if (lhs_type != rhs_type) {
                bin->coerced_to_float = true;  // Promoción numérica INT -> FLOAT
            }
            bin->inferred_type = DataType::kBoolean;
            return DataType::kBoolean;
        }

        if (lhs_type == DataType::kVarchar && rhs_type == DataType::kVarchar) {
            bin->inferred_type = DataType::kBoolean;
            return DataType::kBoolean;
        }

        if (lhs_type == DataType::kBoolean && rhs_type == DataType::kBoolean &&
            (bin->op == "=" || bin->op == "<>")) {
            bin->inferred_type = DataType::kBoolean;
            return DataType::kBoolean;
        }

        bin->inferred_type = DataType::kError;
        ReportError("TIPO_INCOMPATIBLE",
                    bin->op,
                    "Incompatibilidad de tipos en '" + bin->op + "': no se puede comparar " +
                        DataTypeName(lhs_type) + " con " + DataTypeName(rhs_type) + ".",
                    bin->line,
                    bin->column);
        return DataType::kError;
    }

    expr.inferred_type = DataType::kError;
    return DataType::kError;
}

}  // namespace minidb::semantic