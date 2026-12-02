#include "execution_engine/query_pipeline.hpp"

#include <algorithm>
#include <cctype>
#include <exception>

#include "execution_engine/execution_error.hpp"
#include "semantic_analyzer/sdt_parser.hpp"
#include "semantic_analyzer/semantic_analyzer.hpp"

namespace minidb::exec {
namespace {

PipelineResponse Fail(std::string kind, std::vector<std::string> messages) {
    PipelineResponse r;
    r.ok = false;
    r.error_kind = std::move(kind);
    r.messages = std::move(messages);
    return r;
}

bool IsBlank(std::string_view text) {
    return std::ranges::all_of(text, [](unsigned char c) { return std::isspace(c) != 0; });
}

}  // namespace

PipelineResponse RunQuery(const StorageEngine& storage, std::string_view sql) {
    try {
        if (IsBlank(sql)) {
            return Fail("SINTACTICO", {"La consulta está vacía"});
        }

        // SDTParser::ParseSQL no es const (usa operator[] sobre sus tablas), así que cada
        // hilo trabaja con su propia instancia; construirla una vez por hilo basta.
        thread_local semantic::SDTParser parser;
        semantic::ParseResult parsed = parser.ParseSQL(sql);
        if (!parsed.success) {
            const bool syntactic = !parsed.errors.empty() &&
                                   parsed.errors.front().starts_with("Error sintáctico");
            return Fail(syntactic ? "SINTACTICO" : "LEXICO", parsed.errors);
        }

        semantic::SemanticAnalyzer analyzer(storage.SemanticCatalog());
        const semantic::SemanticResult sem = analyzer.Analyze(*parsed.ast);
        if (!sem.valid) {
            std::vector<std::string> msgs;
            msgs.reserve(sem.errors.size());
            for (const auto& e : sem.errors) {
                msgs.push_back(e.Format());
            }
            return Fail("SEMANTICO", std::move(msgs));
        }

        const QueryExecutor executor(storage);
        PipelineResponse ok;
        ok.ok = true;
        ok.result = executor.Execute(*parsed.ast);
        return ok;
    } catch (const ExecutionError& e) {
        return Fail("EJECUCION", {e.what()});
    } catch (const std::exception& e) {
        return Fail("EJECUCION", {std::string("Fallo al ejecutar la consulta: ") + e.what()});
    } catch (...) {
        return Fail("INTERNO", {"Error interno desconocido"});
    }
}

}  // namespace minidb::exec
