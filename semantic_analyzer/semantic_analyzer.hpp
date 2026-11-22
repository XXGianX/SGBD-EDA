#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "ast.hpp"
#include "catalog_manager.hpp"

namespace minidb::semantic {

struct SemanticError {
    std::string error_type;
    std::string lexeme;
    std::string message;
    std::size_t line = 1;
    std::size_t column = 1;

    [[nodiscard]] std::string Format() const {
        return "Error semántico [" + error_type + "] en " + std::to_string(line) + ":" +
               std::to_string(column) + " ('" + lexeme + "'): " + message;
    }
};

struct SemanticResult {
    bool valid = false;
    std::vector<SemanticError> errors;
};

class SemanticAnalyzer {
public:
    explicit SemanticAnalyzer(const CatalogManager& catalog) : catalog_(catalog) {}

    [[nodiscard]] SemanticResult Analyze(SelectStmtNode& stmt);

private:
    const CatalogManager& catalog_;
    std::vector<SemanticError> errors_;

    void ReportError(std::string type,
                     std::string lexeme,
                     std::string msg,
                     std::size_t line,
                     std::size_t col);

    DataType CheckExpr(ExprNode& expr, const std::string& table_name);
};

}  // namespace minidb::semantic