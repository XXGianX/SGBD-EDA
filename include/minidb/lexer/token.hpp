#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace minidb::lexer {

enum class TokenType : std::uint8_t {
    // Palabras reservadas
    kSelect,
    kFrom,
    kWhere,
    kAnd,
    kOr,
    // Identificadores y literales
    kIdentifier,
    kIntegerLiteral,
    kDecimalLiteral,
    kStringLiteral,
    // Operadores relacionales
    kEqual,
    kNotEqual,
    kLess,
    kGreater,
    kLessEqual,
    kGreaterEqual,
    // Puntuación
    kComma,
    kSemicolon,
    kStar,
    kLeftParen,
    kRightParen,
    // Fin de entrada
    kEndOfFile,
};

[[nodiscard]] std::string_view TokenTypeName(TokenType type);

struct Token {
    TokenType type = TokenType::kEndOfFile;
    std::string lexeme;
    std::size_t line = 1;
    std::size_t column = 1;

    bool operator==(const Token&) const = default;
};

enum class LexErrorKind : std::uint8_t {
    kInvalidCharacter,   // carácter fuera del alfabeto del lenguaje
    kUnterminatedString, // comilla simple sin cerrar
    kMalformedNumber,    // 12.  1.2.3  12abc
    kInvalidOperator,    // '!' que no forma parte de '!='
};

[[nodiscard]] std::string_view LexErrorKindName(LexErrorKind kind);

struct LexError {
    LexErrorKind kind = LexErrorKind::kInvalidCharacter;
    std::string message;
    std::string lexeme;  // texto ofensivo, tal como aparece en la entrada
    std::size_t line = 1;
    std::size_t column = 1;
};

struct LexResult {
    std::vector<Token> tokens;
    std::vector<LexError> errors;

    [[nodiscard]] bool Ok() const { return errors.empty(); }
};

}  
