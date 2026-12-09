#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "catalog_manager.hpp"

namespace minidb::semantic {
// Arquitectura de clases del AST
class ASTNode {
public:
    std::size_t line = 1;
    std::size_t column = 1;

    ASTNode(std::size_t l, std::size_t c) : line(l), column(c) {}
    virtual ~ASTNode() = default;

    virtual void Print(std::ostream& out, int indent = 0) const = 0;

protected:
    static std::string Pad(int indent) {
        return std::string(static_cast<std::size_t>(indent) * 2, ' ');
    }
};

class ExprNode : public ASTNode {
public:
    DataType inferred_type = DataType::kUnknown;

    ExprNode(std::size_t l, std::size_t c, DataType type = DataType::kUnknown)
        : ASTNode(l, c), inferred_type(type) {}
};

class ColumnNode : public ExprNode {
public:
    std::string name;
    std::optional<std::size_t> ordinal;

    ColumnNode(std::string col_name, std::size_t l, std::size_t c)
        : ExprNode(l, c, DataType::kUnknown), name(std::move(col_name)) {}

    void Print(std::ostream& out, int indent = 0) const override {
        out << Pad(indent) << "ColumnNode(" << name
            << ") [tipo: " << DataTypeName(inferred_type);
        if (ordinal.has_value()) {
            out << ", pos: " << *ordinal;
        }
        out << "] (" << line << ":" << column << ")\n";
    }
};

class LiteralNode : public ExprNode {
public:
    std::string value;

    LiteralNode(std::string val, DataType type, std::size_t l, std::size_t c)
        : ExprNode(l, c, type), value(std::move(val)) {}

    void Print(std::ostream& out, int indent = 0) const override {
        out << Pad(indent) << "LiteralNode(";
        if (inferred_type == DataType::kVarchar) {
            out << "'" << value << "'";
        } else {
            out << value;
        }
        out << ") [tipo: " << DataTypeName(inferred_type)
            << "] (" << line << ":" << column << ")\n";
    }
};

class BinaryExprNode : public ExprNode {
public:
    std::string op;
    std::unique_ptr<ExprNode> left;
    std::unique_ptr<ExprNode> right;
    bool coerced_to_float = false;

    BinaryExprNode(std::string oper,
                   std::unique_ptr<ExprNode> lhs,
                   std::unique_ptr<ExprNode> rhs,
                   std::size_t l,
                   std::size_t c)
        : ExprNode(l, c, DataType::kUnknown),
          op(std::move(oper)),
          left(std::move(lhs)),
          right(std::move(rhs)) {}

    void Print(std::ostream& out, int indent = 0) const override {
        out << Pad(indent) << "BinaryExprNode(op: '" << op
            << "') [tipo: " << DataTypeName(inferred_type);
        if (coerced_to_float) {
            out << ", coercion: INT->FLOAT";
        }
        out << "] (" << line << ":" << column << ")\n";
        if (left) {
            left->Print(out, indent + 1);
        }
        if (right) {
            right->Print(out, indent + 1);
        }
    }
};

class SelectStmtNode : public ASTNode {
public:
    std::string table_name;
    std::size_t table_line = 1;
    std::size_t table_column = 1;
    bool is_star = false;
    std::vector<std::unique_ptr<ColumnNode>> columns;
    std::unique_ptr<ExprNode> where_clause;

    SelectStmtNode(std::size_t l, std::size_t c) : ASTNode(l, c) {}
    

    void Print(std::ostream& out, int indent = 0) const override {
        out << Pad(indent) << "SelectStmtNode (" << line << ":" << column << ")\n";
        out << Pad(indent + 1) << "FROM: " << table_name
            << " (" << table_line << ":" << table_column << ")\n";
        out << Pad(indent + 1) << "SELECT_LIST"
            << (is_star ? " (expandido desde *):\n" : ":\n");
        for (const auto& col : columns) {
            col->Print(out, indent + 2);
        }
        if (where_clause) {
            out << Pad(indent + 1) << "WHERE:\n";
            where_clause->Print(out, indent + 2);
        } else {
            out << Pad(indent + 1) << "WHERE: <ninguno>\n";
        }
    }
};

}  // namespace minidb::semantic