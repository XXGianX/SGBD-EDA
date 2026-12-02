#include "execution_engine/expression_evaluator.hpp"

#include <charconv>
#include <string_view>
#include <variant>

#include "execution_engine/execution_error.hpp"

namespace minidb::exec {
namespace {

using semantic::DataType;

enum class Op { kEq, kNe, kLt, kGt, kLe, kGe, kAnd, kOr };

Op ParseOp(const std::string& text) {
    const std::string op = semantic::CatalogManager::ToLower(text);
    if (op == "=") return Op::kEq;
    if (op == "<>" || op == "!=") return Op::kNe;
    if (op == "<") return Op::kLt;
    if (op == ">") return Op::kGt;
    if (op == "<=") return Op::kLe;
    if (op == ">=") return Op::kGe;
    if (op == "and") return Op::kAnd;
    if (op == "or") return Op::kOr;
    throw ExecutionError("Operador desconocido en tiempo de ejecución: '" + text + "'");
}

EvalValue FromLiteral(const semantic::LiteralNode& lit) {
    EvalValue v;
    v.type = lit.inferred_type;
    const std::string_view text = lit.value;
    switch (lit.inferred_type) {
        case DataType::kInt: {
            std::int64_t parsed = 0;
            const auto res = std::from_chars(text.data(), text.data() + text.size(), parsed);
            if (res.ec != std::errc() || res.ptr != text.data() + text.size()) {
                throw ExecutionError("Literal entero fuera de rango: " + lit.value);
            }
            v.i = parsed;
            break;
        }
        case DataType::kFloat: {
            double parsed = 0.0;
            const auto res = std::from_chars(text.data(), text.data() + text.size(), parsed);
            if (res.ec != std::errc() || res.ptr != text.data() + text.size()) {
                throw ExecutionError("Literal decimal inválido: " + lit.value);
            }
            v.d = parsed;
            break;
        }
        case DataType::kVarchar:
            v.s = lit.value;
            break;
        case DataType::kBoolean:
            v.b = (semantic::CatalogManager::ToLower(lit.value) == "true");
            break;
        default:
            throw ExecutionError("Literal sin tipo resuelto: " + lit.value);
    }
    return v;
}

bool IsNumeric(const EvalValue& v) { return v.type == DataType::kInt || v.type == DataType::kFloat; }

template <typename T>
bool ApplyOrdered(const T& a, Op op, const T& b) {
    switch (op) {
        case Op::kEq: return !(a < b) && !(b < a);
        case Op::kNe: return (a < b) || (b < a);
        case Op::kLt: return a < b;
        case Op::kGt: return b < a;
        case Op::kLe: return !(b < a);
        case Op::kGe: return !(a < b);
        default: break;
    }
    throw ExecutionError("Operador lógico usado como comparación");
}

bool Compare(const EvalValue& l, Op op, const EvalValue& r) {
    if (IsNumeric(l) && IsNumeric(r)) {
        // Promoción numérica INT -> FLOAT (marcada por el analizador semántico).
        if (l.from_f32 || r.from_f32) {
            // Una columna FLOAT se almacena en binary32: se compara en simple precisión
            // para que `precio = 19.99` coincida con el 19.99 que se guardó.
            const auto to_f = [](const EvalValue& v) {
                return v.type == DataType::kInt ? static_cast<float>(v.i)
                                                : static_cast<float>(v.d);
            };
            return ApplyOrdered<float>(to_f(l), op, to_f(r));
        }
        if (l.type == DataType::kFloat || r.type == DataType::kFloat) {
            const auto to_d = [](const EvalValue& v) {
                return v.type == DataType::kInt ? static_cast<double>(v.i) : v.d;
            };
            return ApplyOrdered<double>(to_d(l), op, to_d(r));
        }
        return ApplyOrdered<std::int64_t>(l.i, op, r.i);
    }
    if (l.type == DataType::kVarchar && r.type == DataType::kVarchar) {
        return ApplyOrdered<std::string>(l.s, op, r.s);  // orden byte a byte (UTF-8)
    }
    if (l.type == DataType::kBoolean && r.type == DataType::kBoolean &&
        (op == Op::kEq || op == Op::kNe)) {
        return (op == Op::kEq) ? (l.b == r.b) : (l.b != r.b);
    }
    throw ExecutionError("Comparación entre tipos incompatibles en tiempo de ejecución");
}

EvalValue MakeBool(bool b) {
    EvalValue v;
    v.type = DataType::kBoolean;
    v.b = b;
    return v;
}

}  // namespace

EvalValue ExpressionEvaluator::FromColumn(const semantic::ColumnNode& column, const Record& row) {
    if (!column.ordinal.has_value() || *column.ordinal >= row.Size()) {
        throw ExecutionError("La columna '" + column.name + "' no fue resuelta por el analizador semántico");
    }
    const Value& cell = row.GetValue(*column.ordinal);
    EvalValue v;
    v.type = column.inferred_type;
    switch (column.inferred_type) {
        case DataType::kInt:
            if (const auto* p = std::get_if<std::int32_t>(&cell)) { v.i = *p; return v; }
            break;
        case DataType::kFloat:
            if (const auto* p = std::get_if<float>(&cell)) {
                v.d = static_cast<double>(*p);
                v.from_f32 = true;
                return v;
            }
            break;
        case DataType::kVarchar:
            if (const auto* p = std::get_if<std::string>(&cell)) { v.s = *p; return v; }
            break;
        case DataType::kBoolean:
            if (const auto* p = std::get_if<std::int32_t>(&cell)) { v.b = (*p != 0); return v; }
            break;
        default:
            break;
    }
    throw ExecutionError("El valor en disco de la columna '" + column.name +
                         "' no coincide con su tipo en el catálogo");
}

EvalValue ExpressionEvaluator::Evaluate(const semantic::ExprNode& expr, const Record& row) {
    if (const auto* col = dynamic_cast<const semantic::ColumnNode*>(&expr)) {
        return FromColumn(*col, row);
    }
    if (const auto* lit = dynamic_cast<const semantic::LiteralNode*>(&expr)) {
        return FromLiteral(*lit);
    }
    if (const auto* bin = dynamic_cast<const semantic::BinaryExprNode*>(&expr)) {
        const Op op = ParseOp(bin->op);
        if (op == Op::kAnd || op == Op::kOr) {
            const EvalValue left = Evaluate(*bin->left, row);
            if (left.type != DataType::kBoolean) {
                throw ExecutionError("Operando no booleano en AND/OR");
            }
            if (op == Op::kAnd && !left.b) return MakeBool(false);  // cortocircuito
            if (op == Op::kOr && left.b) return MakeBool(true);
            const EvalValue right = Evaluate(*bin->right, row);
            if (right.type != DataType::kBoolean) {
                throw ExecutionError("Operando no booleano en AND/OR");
            }
            return MakeBool(right.b);
        }
        const EvalValue left = Evaluate(*bin->left, row);
        const EvalValue right = Evaluate(*bin->right, row);
        return MakeBool(Compare(left, op, right));
    }
    throw ExecutionError("Nodo de expresión desconocido");
}

bool ExpressionEvaluator::EvaluatePredicate(const semantic::ExprNode* where, const Record& row) {
    if (where == nullptr) {
        return true;
    }
    const EvalValue result = Evaluate(*where, row);
    if (result.type != DataType::kBoolean) {
        throw ExecutionError("La cláusula WHERE no produjo un valor booleano");
    }
    return result.b;
}

}  // namespace minidb::exec
