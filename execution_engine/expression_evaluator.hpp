#pragma once

#include <cstdint>
#include <string>

#include "minidb/storage/record.hpp"
#include "semantic_analyzer/ast.hpp"

namespace minidb::exec {

/// Valor intermedio resultante de evaluar un nodo del AST contra una tupla.
struct EvalValue {
    semantic::DataType type = semantic::DataType::kUnknown;
    std::int64_t i = 0;   // INT
    double d = 0.0;       // FLOAT
    bool b = false;       // BOOLEAN
    bool from_f32 = false;  // el valor proviene de una columna FLOAT (binary32 en disco)
    std::string s;        // VARCHAR
};

/// Evaluador de expresiones del AST decorado. SIN ESTADO: todos los métodos son
/// estáticos y solo leen el AST (inmutable durante la ejecución) y la tupla, por lo
/// que varios hilos pueden evaluar a la vez sin sincronización.
///
/// Recorrido en postorden: primero los hijos (ColumnNode / LiteralNode / sub-BinaryExprNode)
/// y después el operador del nodo. AND/OR hacen cortocircuito.
class ExpressionEvaluator {
public:
    [[nodiscard]] static EvalValue Evaluate(const semantic::ExprNode& expr, const Record& row);

    /// Cláusula WHERE: nullptr (sin WHERE) equivale a verdadero.
    [[nodiscard]] static bool EvaluatePredicate(const semantic::ExprNode* where, const Record& row);

    /// Valor de una columna de la tupla, interpretado según el tipo que decoró el AST.
    [[nodiscard]] static EvalValue FromColumn(const semantic::ColumnNode& column, const Record& row);
};

}  // namespace minidb::exec
