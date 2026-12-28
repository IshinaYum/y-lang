// compiler.cpp : コンパイル全体の処理
#include "pch.h"
#include "compiler.h"

#include "code_generator.h"
#include "command_line.h"
#include "linker.h"
#include "metadata.h"
#include "object_cache.h"
#include "object_writer.h"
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

/// <summary>出力ファイルのパスを返す。</summary>
std::wstring outputPath(const CommandLine& commandLine)
{
	if (!commandLine.output.empty()) return commandLine.output;
	return std::filesystem::path(commandLine.sourceFiles.front()).filename()
		.replace_extension(commandLine.target == Target::Dll ? L".dll" : L".exe").wstring();
}

/// <summary>ソースの内容を、誤って出力ファイルで上書きしないことを確認する。</summary>
void checkOutputPath(const std::wstring& output, const std::vector<std::wstring>& sources)
{
	for (const std::wstring& source : sources) {
		if (isSamePath(output, source)) {
			throw FatalError(ExitCode::CommandLineError, "出力ファイル '" + toUtf8(output) + "' が、ソースファイルと同じです");
		}
	}
}

/// <summary>モジュールのオブジェクトファイルを用意する。同じ内容のものが残っていれば再利用する。</summary>
void compileModule(ObjectModule& module, ObjectCache& cache, std::wstring_view name)
{
	const std::wstring path = cache.use(name, module.fingerprint());
	if (!ObjectCache::isReusable(path)) ObjectCache::store(path, module.compile());
}

/// <summary>解析の終わったソースから、EXE または DLL を作る。</summary>
/// <param name="commandLine">コマンドラインの指定。</param>
/// <param name="sources">ソースファイルのパス。</param>
/// <param name="result">エラーの無い解析結果。</param>
void build(const CommandLine& commandLine, const std::vector<std::wstring>& sources, const yca::IResult& result)
{
	std::vector<const yca::INode*> roots(sources.size());
	for (size_t i = 0; i < sources.size(); ++i) {
		check(result.getRoot(static_cast<uint32_t>(i), &roots[i]));
	}
	const Program program(std::move(roots));
	const std::string metadata = createMetadata(program.sources());

	const std::filesystem::path output = absolutePath(outputPath(commandLine));
	const std::filesystem::path outputDirectory = output.parent_path();
	createDirectories(outputDirectory.wstring());
	ObjectCache cache(commandLine.objectDirectory.empty()
		? (outputDirectory / L"obj" / output.filename()).wstring() : absolutePath(commandLine.objectDirectory));

	const CodeOptions options{ .isDll = commandLine.target == Target::Dll, .isWholeProgram = commandLine.optimize };
	if (options.isWholeProgram) {
		ObjectModule module(commandLine.optimize);
		for (size_t i = 0; i < sources.size(); ++i) {
			generateSource(module.module(), program, i, options);
		}
		generateRuntime(module.module(), program, options);
		compileModule(module, cache, L"$program");
	} else {
		for (size_t i = 0; i < sources.size(); ++i) {
			ObjectModule module(commandLine.optimize);
			generateSource(module.module(), program, i, options);
			compileModule(module, cache, std::filesystem::path(sources[i]).filename().wstring());
		}
		ObjectModule module(commandLine.optimize);
		generateRuntime(module.module(), program, options);
		compileModule(module, cache, L"$runtime");
	}

	LinkRequest request;
	request.inputs.assign(cache.used().begin(), cache.used().end());
	size_t importCount = 0;
	for (const auto& [library, functions] : program.imports()) {
		const std::wstring path = cache.pathOf(L"import" + std::to_wstring(++importCount) + L".lib");
		writeImportLibrary(library, functions, toUtf8(path));
		request.inputs.push_back(path);
	}
	request.inputs.push_back(cache.pathOf(L"metadata.res"));
	writeFile(request.inputs.back(), createMetadataResource(metadata));
	// 失敗したときに前回の出力を残すため、中間フォルダに出力してから移動する。
	// 中間フォルダと出力先が同じ場合に備えて、さらに下のフォルダを使う
	const std::filesystem::path linked = std::filesystem::path(cache.pathOf(L"link")) / output.filename();
	createDirectories(linked.parent_path().wstring());
	request.responseFile = cache.pathOf(L"link.rsp");
	request.output = linked.wstring();
	request.isDll = options.isDll;
	request.isWindowsSubsystem = commandLine.subsystem == Subsystem::Windows;
	link(request);
	if (!MoveFileExW(linked.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
		throw FatalError(ExitCode::InternalError, "出力ファイル '" + toUtf8(output.wstring()) + "' に書き込めません。実行中の場合は終了してください");
	}
	cache.removeUnused();
}

/// <summary>コンパイルする。</summary>
ExitCode compile(const CommandLine& commandLine)
{
	yca::Options options = commandLine.analysis;
	options.requireEntrypoint = commandLine.target == Target::Exe ? 1 : 0;
	yca::IAnalyzer* created = nullptr;
	check(ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
	const std::unique_ptr<yca::IAnalyzer, AnalyzerReleaser> analyzer(created);

	const std::vector<std::wstring> sources = collectSourceFiles(commandLine);
	if (!commandLine.checkOnly) checkOutputPath(outputPath(commandLine), sources);

	std::vector<std::string> names;
	for (const std::wstring& path : sources) {
		const std::string text = readSourceFile(path);
		const std::string& name = names.emplace_back(toUtf8(path));
		check(analyzer->addSource(name.data(), static_cast<uint32_t>(name.size()), text.data(), static_cast<uint32_t>(text.size())));
	}

	const yca::IResult* result = nullptr;
	check(analyzer->analyze(&result));
	if (commandLine.dumpAst) dumpAst(*result, names);
	if (showDiagnostics(*result, names)) return ExitCode::CompileError;

	if (!commandLine.checkOnly) build(commandLine, sources, *result);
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
