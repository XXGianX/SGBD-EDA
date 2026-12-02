#include "sdt_parser.hpp"

#include <stack>

namespace minidb::semantic {

SDTParser::SDTParser() {
    InitNames();
    BuildParseTable();
}

void SDTParser::InitNames() {
    term_names_ = {
        {Terminal::kSelect, "SELECT"},     {Terminal::kFrom, "FROM"},
        {Terminal::kWhere, "WHERE"},       {Terminal::kAnd, "AND"},
        {Terminal::kOr, "OR"},             {Terminal::kIdentifier, "IDENTIFIER"},
        {Terminal::kNumber, "NUMBER"},     {Terminal::kString, "STRING"},
        {Terminal::kStar, "*"},            {Terminal::kComma, ","},
        {Terminal::kSemicolon, ";"},       {Terminal::kEq, "="},
        {Terminal::kNeq, "<>"},            {Terminal::kLt, "<"},
        {Terminal::kGt, ">"},              {Terminal::kLe, "<="},
        {Terminal::kGe, ">="},             {Terminal::kEndOfFile, "$"},
        {Terminal::kEpsilon, "EPSILON"},   {Terminal::kInvalid, "INVALID"}
    };

    non_term_names_ = {
        {NonTerminal::kStatement, "STATEMENT"},
        {NonTerminal::kSelectList, "SELECT_LIST"},
        {NonTerminal::kColumnListTail, "COLUMN_LIST_TAIL"},
        {NonTerminal::kWhereClause, "WHERE_CLAUSE"},
        {NonTerminal::kCondition, "CONDITION"},
        {NonTerminal::kConditionTail, "CONDITION_TAIL"},
        {NonTerminal::kAndTerm, "AND_TERM"},
        {NonTerminal::kAndTail, "AND_TAIL"},
        {NonTerminal::kExpression, "EXPRESSION"},
        {NonTerminal::kRelOp, "REL_OP"},
        {NonTerminal::kValue, "VALUE"}
    };
}

void SDTParser::BuildParseTable() {
    auto T = [](Terminal t) { return StackSymbol::T(t); };
    auto NT = [](NonTerminal nt) { return StackSymbol::NT(nt); };
    auto A = [](Action a) { return StackSymbol::Act(a); };

    // STATEMENT -> SELECT @SaveSelectTok SELECT_LIST FROM ID @SetTableTok WHERE_CLAUSE ; @BuildStmt
    parse_table_[NonTerminal::kStatement][Terminal::kSelect] = {
        T(Terminal::kSelect),
        A(Action::kSaveSelectTok),
        NT(NonTerminal::kSelectList),
        T(Terminal::kFrom),
        T(Terminal::kIdentifier),
        A(Action::kSetTableTok),
        NT(NonTerminal::kWhereClause),
        T(Terminal::kSemicolon),
        A(Action::kBuildStmt)
    };

    // SELECT_LIST -> * @SetStar
    parse_table_[NonTerminal::kSelectList][Terminal::kStar] = {
        T(Terminal::kStar),
        A(Action::kSetStar)
    };

    // SELECT_LIST -> ID @ClearCols @AddSelectCol COLUMN_LIST_TAIL
    parse_table_[NonTerminal::kSelectList][Terminal::kIdentifier] = {
        T(Terminal::kIdentifier),
        A(Action::kClearCols),
        A(Action::kAddSelectCol),
        NT(NonTerminal::kColumnListTail)
    };

    // COLUMN_LIST_TAIL -> , ID @AddSelectCol COLUMN_LIST_TAIL
    parse_table_[NonTerminal::kColumnListTail][Terminal::kComma] = {
        T(Terminal::kComma),
        T(Terminal::kIdentifier),
        A(Action::kAddSelectCol),
        NT(NonTerminal::kColumnListTail)
    };
    parse_table_[NonTerminal::kColumnListTail][Terminal::kFrom] = {
        T(Terminal::kEpsilon)
    };

    // WHERE_CLAUSE -> WHERE CONDITION
    parse_table_[NonTerminal::kWhereClause][Terminal::kWhere] = {
        T(Terminal::kWhere),
        NT(NonTerminal::kCondition)
    };
    // WHERE_CLAUSE -> eps @PushNullWhere
    parse_table_[NonTerminal::kWhereClause][Terminal::kSemicolon] = {
        T(Terminal::kEpsilon),
        A(Action::kPushNullWhere)
    };

    // Gramática con precedencia (AND liga más fuerte que OR), igual que en SQL estándar:
    //   CONDITION      -> AND_TERM CONDITION_TAIL
    //   CONDITION_TAIL -> OR @PushOp AND_TERM @FoldLogicExpr CONDITION_TAIL | eps
    //   AND_TERM       -> EXPRESSION AND_TAIL
    //   AND_TAIL       -> AND @PushOp EXPRESSION @FoldLogicExpr AND_TAIL | eps
    // La versión anterior plegaba AND y OR con la misma precedencia, de modo que
    // `a OR b AND c` se evaluaba como `(a OR b) AND c`.
    parse_table_[NonTerminal::kCondition][Terminal::kIdentifier] = {
        NT(NonTerminal::kAndTerm),
        NT(NonTerminal::kConditionTail)
    };

    parse_table_[NonTerminal::kConditionTail][Terminal::kOr] = {
        T(Terminal::kOr),
        A(Action::kPushOp),
        NT(NonTerminal::kAndTerm),
        A(Action::kFoldLogicExpr),
        NT(NonTerminal::kConditionTail)
    };
    parse_table_[NonTerminal::kConditionTail][Terminal::kSemicolon] = {
        T(Terminal::kEpsilon)
    };

    parse_table_[NonTerminal::kAndTerm][Terminal::kIdentifier] = {
        NT(NonTerminal::kExpression),
        NT(NonTerminal::kAndTail)
    };

    parse_table_[NonTerminal::kAndTail][Terminal::kAnd] = {
        T(Terminal::kAnd),
        A(Action::kPushOp),
        NT(NonTerminal::kExpression),
        A(Action::kFoldLogicExpr),
        NT(NonTerminal::kAndTail)
    };
    parse_table_[NonTerminal::kAndTail][Terminal::kOr] = {T(Terminal::kEpsilon)};
    parse_table_[NonTerminal::kAndTail][Terminal::kSemicolon] = {T(Terminal::kEpsilon)};

    // EXPRESSION -> ID @PushColExpr REL_OP @PushOp VALUE @BuildRelExpr
    parse_table_[NonTerminal::kExpression][Terminal::kIdentifier] = {
        T(Terminal::kIdentifier),
        A(Action::kPushColExpr),
        NT(NonTerminal::kRelOp),
        A(Action::kPushOp),
        NT(NonTerminal::kValue),
        A(Action::kBuildRelExpr)
    };

    // REL_OP
    parse_table_[NonTerminal::kRelOp][Terminal::kEq] = {T(Terminal::kEq)};
    parse_table_[NonTerminal::kRelOp][Terminal::kNeq] = {T(Terminal::kNeq)};
    parse_table_[NonTerminal::kRelOp][Terminal::kLt] = {T(Terminal::kLt)};
    parse_table_[NonTerminal::kRelOp][Terminal::kGt] = {T(Terminal::kGt)};
    parse_table_[NonTerminal::kRelOp][Terminal::kLe] = {T(Terminal::kLe)};
    parse_table_[NonTerminal::kRelOp][Terminal::kGe] = {T(Terminal::kGe)};

    // VALUE -> ID @PushValId | NUMBER @PushValNum | STRING @PushValStr
    parse_table_[NonTerminal::kValue][Terminal::kIdentifier] = {
        T(Terminal::kIdentifier),
        A(Action::kPushValId)
    };
    parse_table_[NonTerminal::kValue][Terminal::kNumber] = {
        T(Terminal::kNumber),
        A(Action::kPushValNum)
    };
    parse_table_[NonTerminal::kValue][Terminal::kString] = {
        T(Terminal::kString),
        A(Action::kPushValStr)
    };
}

SDTParser::Terminal SDTParser::MapToken(const minidb::lexer::Token& token) const {
    using TokenType = minidb::lexer::TokenType;
    switch (token.type) {
        case TokenType::kSelect: return Terminal::kSelect;
        case TokenType::kFrom: return Terminal::kFrom;
        case TokenType::kWhere: return Terminal::kWhere;
        case TokenType::kAnd: return Terminal::kAnd;
        case TokenType::kOr: return Terminal::kOr;
        case TokenType::kIdentifier: return Terminal::kIdentifier;
        case TokenType::kIntegerLiteral:
        case TokenType::kDecimalLiteral: return Terminal::kNumber;
        case TokenType::kStringLiteral: return Terminal::kString;
        case TokenType::kStar: return Terminal::kStar;
        case TokenType::kComma: return Terminal::kComma;
        case TokenType::kSemicolon: return Terminal::kSemicolon;
        case TokenType::kEqual: return Terminal::kEq;
        case TokenType::kNotEqual: return Terminal::kNeq;
        case TokenType::kLess: return Terminal::kLt;
        case TokenType::kGreater: return Terminal::kGt;
        case TokenType::kLessEqual: return Terminal::kLe;
        case TokenType::kGreaterEqual: return Terminal::kGe;
        case TokenType::kEndOfFile: return Terminal::kEndOfFile;
        default: return Terminal::kInvalid;
    }
}

ParseResult SDTParser::ParseSQL(std::string_view sql) {
    ParseResult result;

    // 1. Fase Léxica (Lab 4): si hay errores léxicos, detener pipeline.
    minidb::lexer::LexResult lex = minidb::lexer::Tokenize(sql);
    if (!lex.Ok()) {
        for (const auto& err : lex.errors) {
            result.errors.push_back(minidb::lexer::FormatError(err));
        }
        return result;
    }

    const auto& tokens = lex.tokens;
    std::stack<StackSymbol> syn_stack;
    syn_stack.push(StackSymbol::T(Terminal::kEndOfFile));
    syn_stack.push(StackSymbol::NT(NonTerminal::kStatement));

    // Atributos sintetizados durante la derivación SDT
    minidb::lexer::Token last_matched;
    minidb::lexer::Token select_tok;
    minidb::lexer::Token table_tok;
    bool is_star = false;
    std::vector<std::unique_ptr<ColumnNode>> select_cols;
    std::stack<minidb::lexer::Token> op_stack;
    std::stack<std::unique_ptr<ExprNode>> expr_stack;

    std::size_t idx = 0;

    while (!syn_stack.empty()) {
        StackSymbol top = syn_stack.top();
        syn_stack.pop();

        if (top.kind == StackSymbol::Kind::kAction) {
            switch (top.action) {
                case Action::kSaveSelectTok:
                    select_tok = last_matched;
                    break;
                case Action::kSetStar:
                    is_star = true;
                    select_cols.clear();
                    break;
                case Action::kClearCols:
                    is_star = false;
                    select_cols.clear();
                    break;
                case Action::kAddSelectCol:
                    select_cols.push_back(std::make_unique<ColumnNode>(
                        last_matched.lexeme, last_matched.line, last_matched.column));
                    break;
                case Action::kSetTableTok:
                    table_tok = last_matched;
                    break;
                case Action::kPushNullWhere:
                    expr_stack.push(nullptr);
                    break;
                case Action::kPushColExpr:
                    expr_stack.push(std::make_unique<ColumnNode>(
                        last_matched.lexeme, last_matched.line, last_matched.column));
                    break;
                case Action::kPushOp:
                    op_stack.push(last_matched);
                    break;
                case Action::kPushValId: {
                    const std::string lower = CatalogManager::ToLower(last_matched.lexeme);
                    if (lower == "true" || lower == "false") {
                        expr_stack.push(std::make_unique<LiteralNode>(
                            lower, DataType::kBoolean, last_matched.line, last_matched.column));
                    } else {
                        expr_stack.push(std::make_unique<ColumnNode>(
                            last_matched.lexeme, last_matched.line, last_matched.column));
                    }
                    break;
                }
                case Action::kPushValNum: {
                    const DataType num_type =
                        (last_matched.type == minidb::lexer::TokenType::kDecimalLiteral)
                            ? DataType::kFloat
                            : DataType::kInt;
                    expr_stack.push(std::make_unique<LiteralNode>(
                        last_matched.lexeme, num_type, last_matched.line, last_matched.column));
                    break;
                }
                case Action::kPushValStr:
                    expr_stack.push(std::make_unique<LiteralNode>(
                        last_matched.lexeme, DataType::kVarchar, last_matched.line, last_matched.column));
                    break;
                case Action::kBuildRelExpr:
                case Action::kFoldLogicExpr: {
                    auto rhs = std::move(expr_stack.top());
                    expr_stack.pop();
                    auto lhs = std::move(expr_stack.top());
                    expr_stack.pop();
                    auto op = op_stack.top();
                    op_stack.pop();
                    expr_stack.push(std::make_unique<BinaryExprNode>(
                        op.lexeme, std::move(lhs), std::move(rhs), op.line, op.column));
                    break;
                }
                case Action::kBuildStmt: {
                    auto stmt = std::make_unique<SelectStmtNode>(select_tok.line, select_tok.column);
                    stmt->table_name = table_tok.lexeme;
                    stmt->table_line = table_tok.line;
                    stmt->table_column = table_tok.column;
                    stmt->is_star = is_star;
                    stmt->columns = std::move(select_cols);
                    if (!expr_stack.empty()) {
                        stmt->where_clause = std::move(expr_stack.top());
                        expr_stack.pop();
                    }
                    result.ast = std::move(stmt);
                    break;
                }
                case Action::kNone:
                    break;
            }
            continue;
        }

        const Terminal cur_term =
            (idx < tokens.size()) ? MapToken(tokens[idx]) : Terminal::kEndOfFile;

        if (top.kind == StackSymbol::Kind::kTerminal) {
            if (top.term == Terminal::kEpsilon) {
                continue;
            }
            if (top.term == cur_term) {
                if (idx < tokens.size()) {
                    last_matched = tokens[idx];
                }
                ++idx;
            } else {
                const std::size_t line = (idx < tokens.size()) ? tokens[idx].line : 1;
                const std::size_t col = (idx < tokens.size()) ? tokens[idx].column : 1;
                result.errors.push_back(
                    "Error sintáctico en " + std::to_string(line) + ":" + std::to_string(col) +
                    ": se esperaba '" + term_names_[top.term] + "', pero se encontró '" +
                    term_names_[cur_term] + "'");
                return result;
            }
        } else {
            const auto& row = parse_table_[top.non_term];
            const auto it = row.find(cur_term);
            if (it == row.end()) {
                const std::size_t line = (idx < tokens.size()) ? tokens[idx].line : 1;
                const std::size_t col = (idx < tokens.size()) ? tokens[idx].column : 1;
                result.errors.push_back(
                    "Error sintáctico en " + std::to_string(line) + ":" + std::to_string(col) +
                    ": token inesperado '" + term_names_[cur_term] + "' al derivar " +
                    non_term_names_[top.non_term]);
                return result;
            }
            const auto& prod = it->second;
            for (auto rit = prod.rbegin(); rit != prod.rend(); ++rit) {
                syn_stack.push(*rit);
            }
        }
    }

    result.success = (result.ast != nullptr);
    return result;
}

}  // namespace minidb::semantic