// diagnostic_format.cpp : 診断の表示形式
#include "pch.h"
#include "compiler.h"

#include <format>

namespace yc {

std::string formatDiagnostic(std::string_view fileName, const yca::Diagnostic& diagnostic)
{
	return std::format("{}({},{}): {} Y{:08x}: {}\n",
		fileName, diagnostic.line, diagnostic.column,
		diagnostic.severity == yca::Severity::Warning ? "warning" : "error",
		diagnostic.code, std::string_view(diagnostic.message, diagnostic.messageLength));
}

} // namespace yc
