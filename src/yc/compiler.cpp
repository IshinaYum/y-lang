// compiler.cpp : コンパイル全体の処理
#include "pch.h"
#include "compiler.h"

#include "command_line.h"
#include "source_files.h"
#include "text.h"

namespace yc {
namespace {

/// <summary>IAnalyzer を release() で解放する削除子。</summary>
struct AnalyzerReleaser {
	/// <summary>解放する。</summary>
	void operator()(yca::IAnalyzer* analyzer) const noexcept
	{
		analyzer->release();
	}
};

/// <summary>yca の呼び出しが成功したことを確認する。失敗した場合は FatalError を投げる。</summary>
void check(yca::Status status)
{
	switch (status) {
	case yca::Status::Ok:
		return;
	case yca::Status::NestingTooDeep:
		throw FatalError(ExitCode::InternalError, "ソースコードの入れ子が深すぎるため、解析できません");
	case yca::Status::OutOfMemory:
		throw FatalError(ExitCode::InternalError, "メモリが不足しています");
	default:
		throw FatalError(ExitCode::InternalError,
			"内部エラーが発生しました（yca の状態コード " + std::to_string(static_cast<int32_t>(status)) + "）");
	}
}

/// <summary>すべてのソースの構文木を標準出力に表示する。</summary>
void dumpAst(const yca::IResult& result, const std::vector<std::string>& names)
{
	for (size_t i = 0; i < names.size(); ++i) {
		const char* text = nullptr;
		uint64_t length = 0;
		check(result.getAstDump(static_cast<uint32_t>(i), &text, &length));
		writeOutput("// " + names[i] + "\n");
		writeOutput({ text, static_cast<size_t>(length) });
	}
}

/// <summary>すべての診断を標準エラー出力に表示する。</summary>
/// <returns>エラーがある場合は true。</returns>
bool showDiagnostics(const yca::IResult& result, const std::vector<std::string>& names)
{
	const yca::Diagnostic* diagnostics = nullptr;
	uint32_t count = 0;
	check(result.getDiagnostics(&diagnostics, &count));

	bool hasError = false;
	std::string output;
	for (uint32_t i = 0; i < count; ++i) {
		output += formatDiagnostic(names.at(diagnostics[i].sourceIndex), diagnostics[i]);
		hasError = hasError || diagnostics[i].severity == yca::Severity::Error;
	}
	writeError(output);
	return hasError;
}

/// <summary>コンパイルする。</summary>
ExitCode compile(const CommandLine& commandLine)
{
	yca::IAnalyzer* created = nullptr;
	check(ycaCreateAnalyzer(YCA_API_VERSION, &commandLine.analysis, &created));
	const std::unique_ptr<yca::IAnalyzer, AnalyzerReleaser> analyzer(created);

	std::vector<std::string> names;
	for (const std::wstring& path : collectSourceFiles(commandLine)) {
		const std::string text = readSourceFile(path);
		const std::string& name = names.emplace_back(toUtf8(path));
		check(analyzer->addSource(name.data(), static_cast<uint32_t>(name.size()), text.data(), static_cast<uint32_t>(text.size())));
	}

	const yca::IResult* result = nullptr;
	check(analyzer->analyze(&result));
	if (commandLine.dumpAst) dumpAst(*result, names);
	if (showDiagnostics(*result, names)) return ExitCode::CompileError;

	// 検査していないものを成功として扱わない
	if (result->getCompletedStage() < yca::AnalysisStage::Semantic) {
		throw FatalError(ExitCode::InternalError, "構文エラーはありませんが、意味解析はまだ実装されていません");
	}
	if (!commandLine.checkOnly) {
		throw FatalError(ExitCode::InternalError, "コード生成はまだ実装されていません");
	}
	return ExitCode::Success;
}

/// <summary>コマンドラインを解析し、指定された処理を行う。</summary>
ExitCode execute(const std::vector<std::wstring>& arguments)
{
	const CommandLine commandLine = parseCommandLine(arguments);
	if (commandLine.showHelp) {
		writeOutput(helpText());
		return ExitCode::Success;
	}
	if (commandLine.showVersion) {
		writeOutput(versionText());
		return ExitCode::Success;
	}
	return compile(commandLine);
}

} // namespace

ExitCode run(const std::vector<std::wstring>& arguments) noexcept
{
	try {
		try {
			return execute(arguments);
		} catch (const FatalError& error) {
			writeError(std::string("yc: error: ") + error.what() + "\n");
			return error.exitCode();
		}
	} catch (...) {
		writeError("yc: error: 内部エラーが発生しました\n");
		return ExitCode::InternalError;
	}
}

} // namespace yc
