// compiler.cpp : コンパイル全体の処理
#include "pch.h"
#include "compiler.h"

#include "code_generator.h"
#include "command_line.h"
#include "linker.h"
#include "metadata.h"
#include "object_cache.h"
#include "object_writer.h"
#include "reference_files.h"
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

/// <summary>診断を、警告のオプションに従って標準エラー出力に表示する。</summary>
/// <returns>エラーがある場合は true。</returns>
bool showDiagnostics(const yca::IResult& result, const CommandLine& commandLine, const std::vector<std::string>& names)
{
	const yca::Diagnostic* diagnostics = nullptr;
	uint32_t count = 0;
	check(result.getDiagnostics(&diagnostics, &count));

	bool hasError = false;
	std::string output;
	for (uint32_t i = 0; i < count; ++i) {
		yca::Diagnostic diagnostic = diagnostics[i];
		if (diagnostic.severity == yca::Severity::Warning) {
			if (!isWarningEnabled(commandLine, diagnostic.code)) continue;
			if (commandLine.warningsAsErrors) diagnostic.severity = yca::Severity::Error;
		}
		output += formatDiagnostic(names.at(diagnostic.sourceIndex), diagnostic);
		hasError = hasError || diagnostic.severity == yca::Severity::Error;
	}
	writeError(output);
	return hasError;
}

/// <summary>参照する DLL のメタデータを yca に渡す。読めない場合は FatalError を投げる。</summary>
void addReferences(yca::IAnalyzer& analyzer, const std::vector<std::wstring>& references)
{
	for (const std::wstring& path : references) {
		const std::string metadata = readReferenceMetadata(path);
		const std::string name = toUtf8(std::filesystem::path(absolutePath(path)).filename().wstring());
		const yca::Status status = analyzer.addReference(name.data(), static_cast<uint32_t>(name.size()), metadata.data(), static_cast<uint32_t>(metadata.size()));
		if (status == yca::Status::InvalidMetadata) {
			throw FatalError(ExitCode::InternalError, "参照する DLL '" + toUtf8(path) + "' のメタデータが壊れています");
		}
		if (status == yca::Status::UnsupportedMetadata) {
			throw FatalError(ExitCode::InternalError, "参照する DLL '" + toUtf8(path) + "' のメタデータの形式に、この yc は対応していません");
		}
		if (status == yca::Status::AbiMismatch) {
			yca::AbiConflict conflict{};
			check(ycaGetAbiConflict(&analyzer, &conflict));
			throw FatalError(ExitCode::CommandLineError, describeAbiConflict(conflict));
		}
		check(status);
	}
}

/// <summary>出力ファイルのパスを返す。</summary>
std::wstring outputPath(const CommandLine& commandLine)
{
	if (!commandLine.output.empty()) return commandLine.output;
	return std::filesystem::path(commandLine.sourceFiles.front()).filename()
		.replace_extension(commandLine.target == Target::Dll ? L".dll" : L".exe").wstring();
}

/// <summary>出力ファイルに対応する PDB のパスを返す。</summary>
std::wstring pdbPath(const std::wstring& output)
{
	return std::filesystem::path(output).replace_extension(L".pdb").wstring();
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

/// <summary>ファイルを移動する。移動先にファイルがある場合は置き換える。</summary>
/// <remarks>
/// 終了した直後の EXE などを、ウイルス対策ソフトなどが短い時間だけ開いていることがある。
/// 他のプログラムが使用中の場合は、少し待って再試行する。
/// </remarks>
/// <returns>移動できた場合は true。</returns>
bool tryMoveFile(const std::filesystem::path& from, const std::filesystem::path& to)
{
	constexpr DWORD interval = 50; // ミリ秒
	constexpr int maxRetries = 20;
	for (int retry = 0;; ++retry) {
		if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return true;
		const DWORD error = GetLastError();
		// 実行中の EXE や読み込み中の DLL は ERROR_ACCESS_DENIED になる
		const bool isInUse = error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION
			|| error == ERROR_USER_MAPPED_FILE;
		std::error_code ignored;
		if (!isInUse || retry >= maxRetries || std::filesystem::is_directory(to, ignored)) return false;
		Sleep(interval);
	}
}

/// <summary>ファイルを移動する。移動先にファイルがある場合は置き換える。失敗した場合は FatalError を投げる。</summary>
void moveFile(const std::filesystem::path& from, const std::filesystem::path& to, const std::filesystem::path& output)
{
	if (tryMoveFile(from, to)) return;
	throw FatalError(ExitCode::InternalError, "出力ファイル '" + toUtf8(output.wstring()) + "' に書き込めません。実行中またはデバッグ中の場合は終了してください");
}

/// <summary>リンクの結果を出力先へ移動する。一方でも書けない場合は、両方とも前回のものを残す。</summary>
/// <param name="linked">中間フォルダの EXE または DLL。</param>
/// <param name="output">EXE または DLL の出力先。</param>
/// <param name="debug">PDB も移動する場合は true。</param>
void moveOutputs(const std::filesystem::path& linked, const std::filesystem::path& output, bool debug)
{
	if (!debug) {
		moveFile(linked, output, output);
		return;
	}
	const std::filesystem::path linkedPdb = pdbPath(linked.wstring());
	const std::filesystem::path pdb = pdbPath(output.wstring());
	const std::filesystem::path previous = linkedPdb.wstring() + L".previous";
	std::error_code error;
	if (std::filesystem::is_directory(pdb, error)) {
		throw FatalError(ExitCode::InternalError, "出力ファイル '" + toUtf8(pdb.wstring()) + "' と同じ名前のディレクトリがあります");
	}
	const bool hasPrevious = std::filesystem::exists(pdb, error);
	if (hasPrevious) moveFile(pdb, previous, pdb);
	try {
		moveFile(linkedPdb, pdb, pdb);
		moveFile(linked, output, output);
	} catch (const FatalError&) {
		DeleteFileW(pdb.c_str());
		if (hasPrevious) tryMoveFile(previous, pdb);
		throw;
	}
	if (hasPrevious) DeleteFileW(previous.c_str());
}

/// <summary>解析の終わったソースから、EXE または DLL を作る。</summary>
/// <param name="commandLine">コマンドラインの指定。</param>
/// <param name="sources">ソースファイルのパス。</param>
/// <param name="referenceCount">参照する DLL の数。</param>
/// <param name="debugSources">デバッグ情報に使う、ソースごとのパスと内容。-g が無い場合は空。</param>
/// <param name="result">エラーの無い解析結果。</param>
void build(const CommandLine& commandLine, const std::vector<std::wstring>& sources, size_t referenceCount, const std::vector<DebugSource>& debugSources, const yca::IResult& result)
{
	std::vector<const yca::INode*> roots(sources.size());
	for (size_t i = 0; i < sources.size(); ++i) {
		check(result.getRoot(static_cast<uint32_t>(i), &roots[i]));
	}
	std::vector<const yca::INode*> references(referenceCount);
	for (size_t i = 0; i < referenceCount; ++i) {
		check(result.getReferenceRoot(static_cast<uint32_t>(i), &references[i]));
	}
	const yca::INode* builtin = nullptr;
	check(result.getBuiltinRoot(&builtin));
	std::vector<const yca::INode*> libraries(result.getLibraryCount());
	for (size_t i = 0; i < libraries.size(); ++i) {
		check(result.getLibraryRoot(static_cast<uint32_t>(i), &libraries[i]));
	}
	const Program program(std::move(roots), references, *builtin, std::move(libraries));

	const std::filesystem::path output = absolutePath(outputPath(commandLine));
	const std::filesystem::path outputDirectory = output.parent_path();
	createDirectories(outputDirectory.wstring());
	ObjectCache cache(commandLine.objectDirectory.empty()
		? (outputDirectory / L"obj" / output.filename()).wstring() : absolutePath(commandLine.objectDirectory));

	const auto debugSourceOf = [&](size_t index) { return commandLine.debug ? &debugSources[index] : nullptr; };
	const CodeOptions options{ .isDll = commandLine.target == Target::Dll, .isWholeProgram = commandLine.optimize, .abiId = commandLine.abiId };
	std::set<std::string> usedAbis;
	const auto compile = [&](ObjectModule& module, std::wstring_view name) {
		usedAbis.merge(importAbis(module.module(), program));
		compileModule(module, cache, name);
	};
	if (options.isWholeProgram) {
		ObjectModule module(commandLine.optimize);
		for (size_t i = 0; i < sources.size(); ++i) {
			generateSource(module.module(), program, i, options, debugSourceOf(i));
		}
		generateRuntime(module.module(), program, options);
		compile(module, L"$program");
	} else {
		for (size_t i = 0; i < sources.size(); ++i) {
			ObjectModule module(commandLine.optimize);
			generateSource(module.module(), program, i, options, debugSourceOf(i));
			compile(module, std::filesystem::path(sources[i]).filename().wstring());
		}
		ObjectModule module(commandLine.optimize);
		generateRuntime(module.module(), program, options);
		compile(module, L"$runtime");
	}

	LinkRequest request;
	request.inputs.assign(cache.used().begin(), cache.used().end());
	size_t importCount = 0;
	for (const auto& [library, names] : program.imports()) {
		const std::wstring path = cache.pathOf(L"import" + std::to_wstring(++importCount) + L".lib");
		writeImportLibrary(library, names, toUtf8(path));
		request.inputs.push_back(path);
	}
	request.inputs.push_back(cache.pathOf(L"metadata.res"));
	writeFile(request.inputs.back(), createMetadataResource(createMetadata(program, commandLine.abiId, std::move(usedAbis))));
	// 失敗したときに前回の出力を残すため、中間フォルダに出力してから移動する。
	// 中間フォルダと出力先が同じ場合に備えて、さらに下のフォルダを使う
	const std::filesystem::path linked = std::filesystem::path(cache.pathOf(L"link")) / output.filename();
	createDirectories(linked.parent_path().wstring());
	request.responseFile = cache.pathOf(L"link.rsp");
	request.output = linked.wstring();
	if (commandLine.debug) {
		request.pdb = pdbPath(request.output);
		request.recordedPdb = pdbPath(output.wstring());
	}
	request.isDll = options.isDll;
	request.isWindowsSubsystem = commandLine.subsystem == Subsystem::Windows;
	link(request);
	moveOutputs(linked, output, commandLine.debug);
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
	const std::vector<std::wstring> references = collectReferences(commandLine);
	const bool debug = commandLine.debug && !commandLine.checkOnly;
	if (!commandLine.checkOnly) {
		const std::wstring output = outputPath(commandLine);
		checkOutputPath(output, sources);
		checkReferenceOutput(references, output);
		if (debug) {
			checkReferenceOutput(references, pdbPath(output));
			checkOutputPath(pdbPath(output), sources);
			if (isSamePath(output, pdbPath(output))) {
				throw FatalError(ExitCode::CommandLineError, "出力ファイル '" + toUtf8(output) + "' が、デバッグ情報の PDB ファイルと同じです");
			}
		}
	}

	addReferences(*analyzer, references);
	std::vector<std::string> names;
	std::vector<DebugSource> debugSources;
	for (const std::wstring& path : sources) {
		std::string text = readSourceFile(path);
		const std::string& name = names.emplace_back(toUtf8(path));
		check(analyzer->addSource(name.data(), static_cast<uint32_t>(name.size()), text.data(), static_cast<uint32_t>(text.size())));
		if (debug) debugSources.push_back({ toUtf8(absolutePath(path)), std::move(text) });
	}

	const yca::IResult* result = nullptr;
	check(analyzer->analyze(&result));
	if (commandLine.dumpAst) dumpAst(*result, names);
	if (showDiagnostics(*result, commandLine, names)) return ExitCode::CompileError;

	if (!commandLine.checkOnly) build(commandLine, sources, references.size(), debugSources, *result);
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
