cmake_minimum_required(VERSION 3.20)

project(minidb
    VERSION 1.0.0
    DESCRIPTION "Mini sistema gestor de base de datos persistente"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MINIDB_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(MINIDB_BUILD_TESTS "Build the unit and integration tests" ON)

# Warnings applied to every target. -Wconversion and -Wsign-conversion are
# deliberately enabled: this codebase does a lot of narrowing arithmetic on page
# offsets (size_t -> uint16_t), and those are exactly the warnings that catch
# slot-directory bugs.
add_library(minidb_warnings INTERFACE)
target_compile_options(minidb_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wsign-conversion
    -Wnull-dereference)

# Sanitizers live here instead of a dedicated cmake/ module: it is four lines.
add_library(minidb_sanitizers INTERFACE)
if(MINIDB_ENABLE_SANITIZERS)
    target_compile_options(minidb_sanitizers INTERFACE
        -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(minidb_sanitizers INTERFACE
        -fsanitize=address,undefined)
endif()

add_library(minidb_core
    src/common/serialization.cpp
    src/common/value.cpp
    src/storage/disk_manager.cpp
    src/buffer/lru_replacer.cpp
    src/buffer/buffer_pool_manager.cpp
    src/catalog/schema.cpp
    src/storage/record.cpp
    src/storage/table_page.cpp
    src/catalog/catalog.cpp
    src/storage/table_heap.cpp
    src/index/bplus_tree.cpp
    src/lexer/lexer.cpp)

target_include_directories(minidb_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(minidb_core PUBLIC minidb_warnings minidb_sanitizers)

# Fase 2 - analizador léxico: demo independiente del motor.
add_executable(lexer_demo src/lexer_demo.cpp)
target_link_libraries(lexer_demo PRIVATE minidb_core)

# TODO: habilitar cuando se suban los fuentes que faltan (src/database, parser,
# execution, vector, index/hash_index y src/btree_demo.cpp); hoy solo existe
# src/main.cpp, que depende de minidb/database/database.hpp.
# add_executable(minidb src/main.cpp)
# target_link_libraries(minidb PRIVATE minidb_core)
# add_executable(btree_demo src/btree_demo.cpp)
# target_link_libraries(btree_demo PRIVATE minidb_core)

if(MINIDB_BUILD_TESTS)
    find_package(GTest REQUIRED)
    enable_testing()
    include(GoogleTest)

    # Each test file becomes its own CTest target so a failure names the
    # component that broke.
    set(MINIDB_TEST_SOURCES
        tests/serialization_test.cpp
        tests/disk_manager_test.cpp
        tests/buffer_pool_test.cpp
        tests/table_page_test.cpp
        tests/table_heap_test.cpp
        tests/bplus_tree_test.cpp
        tests/lexer_test.cpp)

    foreach(test_source IN LISTS MINIDB_TEST_SOURCES)
        get_filename_component(test_name ${test_source} NAME_WE)
        add_executable(${test_name} ${test_source})
        target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
        target_link_libraries(${test_name} PRIVATE minidb_core GTest::gtest_main)
        # PRE_TEST enumerates the cases when ctest runs rather than at build
        # time. The default POST_BUILD mode races with parallel builds and can
        # silently register a stale, partial list of tests, which would hide
        # failures.
        gtest_discover_tests(${test_name} DISCOVERY_MODE PRE_TEST)
    endforeach()
endif()

# --- INTEGRACIÓN LAB 5: PARSER LL(1) ---

# Compilar el ejecutable del test incluyendo la implementación del parser
add_executable(ll1_parser_test 
    parser_ll1/ll1_parser_test.cpp 
    parser_ll1/ll1_parser.cpp
)

# Incluir las rutas de headers necesarias (parser local e include general)
target_include_directories(ll1_parser_test PRIVATE 
    ${CMAKE_CURRENT_SOURCE_DIR}/parser_ll1
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Enlazar únicamente con Google Test
target_link_libraries(ll1_parser_test PRIVATE 
    GTest::gtest 
    GTest::gtest_main
)

# Registrar la prueba
add_test(NAME ll1_parser_test COMMAND ll1_parser_test)

#  ANALIZADOR SEMÁNTICO Y AST ---
add_executable(semantic_test
    semantic_analyzer/sdt_parser.cpp
    semantic_analyzer/semantic_analyzer.cpp
    semantic_analyzer/semantic_test.cpp
)

target_include_directories(semantic_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/semantic_analyzer
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(semantic_test PRIVATE
    minidb_core
    GTest::gtest_main
)

gtest_discover_tests(semantic_test DISCOVERY_MODE PRE_TEST)


# =====================================================================================
# TRABAJO FINAL - Motor de ejecución en disco + servidor TCP concurrente
# =====================================================================================
find_package(Threads REQUIRED)

# Compilador de consultas (Lexer + Parser LL(1)/SDT + Analizador semántico) como biblioteca.
add_library(minidb_compiler
    semantic_analyzer/sdt_parser.cpp
    semantic_analyzer/semantic_analyzer.cpp)
target_include_directories(minidb_compiler PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(minidb_compiler PUBLIC minidb_core)

# /execution_engine: StorageEngine/TableScanner, ExpressionEvaluator, QueryExecutor, pipeline.
add_library(minidb_exec
    execution_engine/storage_engine.cpp
    execution_engine/expression_evaluator.cpp
    execution_engine/query_executor.cpp
    execution_engine/query_pipeline.cpp)
target_link_libraries(minidb_exec PUBLIC minidb_compiler Threads::Threads)

# /network: protocolo de tramas, TcpServer (hilo por cliente) y TcpClient.
add_library(minidb_net
    network/protocol.cpp
    network/tcp_server.cpp
    network/tcp_client.cpp)
target_link_libraries(minidb_net PUBLIC minidb_exec Threads::Threads)

# Generador del dataset (3 tablas, >= 1000 registros) y utilidades de prueba.
add_library(minidb_sample_data tools/sample_data.cpp)
target_link_libraries(minidb_sample_data PUBLIC minidb_exec)

add_executable(db_server network/db_server_main.cpp)
target_link_libraries(db_server PRIVATE minidb_net)

add_executable(db_client network/db_client_main.cpp)
target_link_libraries(db_client PRIVATE minidb_net)

add_executable(db_populate tools/db_populate_main.cpp)
target_link_libraries(db_populate PRIVATE minidb_sample_data)

if(MINIDB_BUILD_TESTS)
    foreach(test_source tests/execution_engine_test.cpp tests/network_test.cpp)
        get_filename_component(test_name ${test_source} NAME_WE)
        add_executable(${test_name} ${test_source})
        target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
        target_link_libraries(${test_name} PRIVATE minidb_net minidb_sample_data GTest::gtest_main)
        gtest_discover_tests(${test_name} DISCOVERY_MODE PRE_TEST)
    endforeach()
endif()
