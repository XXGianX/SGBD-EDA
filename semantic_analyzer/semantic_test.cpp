#include <gtest/gtest.h>

#include <iostream>
#include <string_view>

#include "sdt_parser.hpp"
#include "semantic_analyzer.hpp"

namespace minidb::semantic {
namespace {

CatalogManager BuildTestCatalog() {
    CatalogManager catalog;

    // Tabla 1: usuarios (INT, VARCHAR, INT, BOOLEAN)
    catalog.RegisterTable("usuarios", "data/usuarios.tbl", {
        {"id", "usuarios", DataType::kInt, 0, true, false},
        {"nombre", "usuarios", DataType::kVarchar, 1, false, false},
        {"edad", "usuarios", DataType::kInt, 2, false, true},
        {"activo", "usuarios", DataType::kBoolean, 3, false, false}
    });

    // Tabla 2: productos (INT, VARCHAR, FLOAT, INT)
    catalog.RegisterTable("productos", "data/productos.tbl", {
        {"id", "productos", DataType::kInt, 0, true, false},
        {"titulo", "productos", DataType::kVarchar, 1, false, false},
        {"precio", "productos", DataType::kFloat, 2, false, false},
        {"stock", "productos", DataType::kInt, 3, false, true}
    });

    // Tabla 3: pedidos (INT, INT, FLOAT)
    catalog.RegisterTable("pedidos", "data/pedidos.tbl", {
        {"id", "pedidos", DataType::kInt, 0, true, false},
        {"usuario_id", "pedidos", DataType::kInt, 1, false, false},
        {"total", "pedidos", DataType::kFloat, 2, false, false}
    });

    return catalog;
}

SemanticResult RunPipeline(std::string_view sql,
                           const CatalogManager& catalog,
                           ParseResult& parse_out) {
    std::cout << "\n==========================================================\n";
    std::cout << "SQL: " << sql << "\n";
    SDTParser parser;
    parse_out = parser.ParseSQL(sql);
    if (!parse_out.success) {
        for (const auto& err : parse_out.errors) {
            std::cout << "  " << err << "\n";
        }
        return SemanticResult{false, {}};
    }

    SemanticAnalyzer analyzer(catalog);
    SemanticResult sem = analyzer.Analyze(*parse_out.ast);
    if (sem.valid) {
        std::cout << "[AST DECORADO VALIDO]\n";
        parse_out.ast->Print(std::cout);
    } else {
        for (const auto& err : sem.errors) {
            std::cout << "  " << err.Format() << "\n";
        }
    }
    return sem;
}

TEST(SemanticAnalyzerTest, ValidQueryWithWhereAndNumericCoercion) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT titulo, precio FROM productos WHERE precio > 100 AND stock >= 5;",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_TRUE(res.valid);
    ASSERT_EQ(parsed.ast->columns.size(), 2U);
    EXPECT_EQ(parsed.ast->columns[0]->inferred_type, DataType::kVarchar);
    EXPECT_EQ(parsed.ast->columns[1]->inferred_type, DataType::kFloat);

    auto* root_and = dynamic_cast<BinaryExprNode*>(parsed.ast->where_clause.get());
    ASSERT_NE(root_and, nullptr);
    EXPECT_EQ(root_and->inferred_type, DataType::kBoolean);

    auto* left_gt = dynamic_cast<BinaryExprNode*>(root_and->left.get());
    ASSERT_NE(left_gt, nullptr);
    EXPECT_TRUE(left_gt->coerced_to_float);  // FLOAT (precio) > INT (100)
}

TEST(SemanticAnalyzerTest, ValidSelectStarExpansion) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT * FROM usuarios WHERE activo = true;",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_TRUE(res.valid);
    ASSERT_EQ(parsed.ast->columns.size(), 4U);
    EXPECT_EQ(parsed.ast->columns[0]->name, "id");
    EXPECT_EQ(parsed.ast->columns[0]->inferred_type, DataType::kInt);
    EXPECT_EQ(parsed.ast->columns[1]->name, "nombre");
    EXPECT_EQ(parsed.ast->columns[1]->inferred_type, DataType::kVarchar);
    EXPECT_EQ(parsed.ast->columns[2]->name, "edad");
    EXPECT_EQ(parsed.ast->columns[2]->inferred_type, DataType::kInt);
    EXPECT_EQ(parsed.ast->columns[3]->name, "activo");
    EXPECT_EQ(parsed.ast->columns[3]->inferred_type, DataType::kBoolean);
}

TEST(SemanticAnalyzerTest, ErrorNonExistentTable) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT id FROM clientes;",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_FALSE(res.valid);
    ASSERT_EQ(res.errors.size(), 1U);
    EXPECT_EQ(res.errors[0].error_type, "TABLA_INEXISTENTE");
}

TEST(SemanticAnalyzerTest, ErrorNonExistentColumnInSelectAndWhere) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT precio FROM usuarios WHERE descuento > 10;",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_FALSE(res.valid);
    ASSERT_EQ(res.errors.size(), 2U);
    EXPECT_EQ(res.errors[0].error_type, "COLUMNA_INEXISTENTE");
    EXPECT_EQ(res.errors[1].error_type, "COLUMNA_INEXISTENTE");
}

TEST(SemanticAnalyzerTest, ErrorDuplicateProjectedColumn) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT nombre, nombre FROM usuarios;",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_FALSE(res.valid);
    ASSERT_EQ(res.errors.size(), 1U);
    EXPECT_EQ(res.errors[0].error_type, "COLUMNA_DUPLICADA");
}

TEST(SemanticAnalyzerTest, ErrorTypeMismatchIntVsVarchar) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT id FROM usuarios WHERE edad = 'veinte';",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_FALSE(res.valid);
    ASSERT_EQ(res.errors.size(), 1U);
    EXPECT_EQ(res.errors[0].error_type, "TIPO_INCOMPATIBLE");
}

TEST(SemanticAnalyzerTest, ErrorTypeMismatchVarcharVsInt) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT id FROM usuarios WHERE nombre > 100;",
        catalog,
        parsed);

    ASSERT_TRUE(parsed.success);
    ASSERT_FALSE(res.valid);
    ASSERT_EQ(res.errors.size(), 1U);
    EXPECT_EQ(res.errors[0].error_type, "TIPO_INCOMPATIBLE");
}

TEST(SemanticAnalyzerTest, StopBeforeSemanticOnSyntaxOrLexError) {
    const CatalogManager catalog = BuildTestCatalog();
    ParseResult parsed;
    const SemanticResult res = RunPipeline(
        "SELECT id FROM tabla_que_no_existe WHERE ;",
        catalog,
        parsed);

    ASSERT_FALSE(parsed.success);
    EXPECT_TRUE(res.errors.empty());  // No llegó a ejecutar análisis semántico
}

}  // namespace
}  // namespace minidb::semantic