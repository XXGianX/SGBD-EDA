#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ast.hpp"
#include "minidb/lexer/lexer.hpp"

namespace minidb::semantic {

struct ParseResult {
    bool success = false;
    std::unique_ptr<SelectStmtNode> ast;
    std::vector<std::string> errors;
};

class SDTParser {
public:
    SDTParser();

    /// Ejecuta Lexer + Parser LL(1) con acciones SDT.
    /// Si hay errores léxicos o sintácticos, retorna success = false y ast = nullptr.
    [[nodiscard]] ParseResult ParseSQL(std::string_view sql);

private:
    enum class Terminal {
        kSelect,
        kFrom,
        kWhere,
        kAnd,
        kOr,
        kIdentifier,
        kNumber,
        kString,
        kStar,
        kComma,
        kSemicolon,
        kEq,
        kNeq,
        kLt,
        kGt,
        kLe,
        kGe,
        kEndOfFile,
        kEpsilon,
        kInvalid
    };

    enum class NonTerminal {
        kStatement,
        kSelectList,
        kColumnListTail,
        kWhereClause,
        kCondition,
        kConditionTail,   // OR_TAIL: cola de disyunciones (menor precedencia)
        kAndTerm,         // conjunción de expresiones relacionales (mayor precedencia)
        kAndTail,
        kExpression,
        kRelOp,
        kValue
    };

    enum class Action {
        kNone,
        kSaveSelectTok,
        kSetStar,
        kClearCols,
        kAddSelectCol,
        kSetTableTok,
        kPushNullWhere,
        kPushColExpr,
        kPushOp,
        kPushValId,
        kPushValNum,
        kPushValStr,
        kBuildRelExpr,
        kFoldLogicExpr,
        kBuildStmt
    };

    struct StackSymbol {
        enum class Kind { kTerminal, kNonTerminal, kAction } kind;
        Terminal term = Terminal::kInvalid;
        NonTerminal non_term = NonTerminal::kStatement;
        Action action = Action::kNone;

        static StackSymbol T(Terminal t) {
            return {Kind::kTerminal, t, NonTerminal::kStatement, Action::kNone};
        }
        static StackSymbol NT(NonTerminal nt) {
            return {Kind::kNonTerminal, Terminal::kInvalid, nt, Action::kNone};
        }
        static StackSymbol Act(Action a) {
            return {Kind::kAction, Terminal::kInvalid, NonTerminal::kStatement, a};
        }
    };

    std::map<NonTerminal, std::map<Terminal, std::vector<StackSymbol>>> parse_table_;
    std::map<Terminal, std::string> term_names_;
    std::map<NonTerminal, std::string> non_term_names_;

    void InitNames();
    void BuildParseTable();
    [[nodiscard]] Terminal MapToken(const minidb::lexer::Token& token) const;
};

}  // namespace minidb::semantic    