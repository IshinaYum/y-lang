// yc_tests.cpp : yc のテスト
#include "pch.h"

#include <fstream>

#include <CppUnitTest.h>

#include "command_line.h"
#include "compiler.h"
#include "errors.h"
#include "source_files.h"
#include "text.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

/// <summary>テストの間だけ存在する一時ディレクトリ。</summary>
class TemporaryDirectory {
public:
	/// <summary>ディレクトリを作る。</summary>
	TemporaryDirectory()
	{
		static int count = 0;
		path_ = std::filesystem::temp_directory_path()
			/ (L"yc_tests_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L"_" + std::to_wstring(++count));
		std::filesystem::create_directories(path_);
	}

	/// <summary>ディレクトリを中身ごと削除する。</summary>
	~TemporaryDirectory()
	{
		std::error_code error;
		std::filesystem::remove_all(path_, error);
	}

	TemporaryDirectory(const TemporaryDirectory&) = delete;
	TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

	/// <summary>ファイルを作り、そのパスを返す。</summary>
	std::wstring write(const std::wstring& name, std::string_view content = "") const
	{
		const std::filesystem::path file = path_ / name;
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << content;
		return file.wstring();
	}

	/// <summary>ディレクトリのパスを返す。</summary>
	const std::filesystem::path& path() const
	{
		return path_;
	}

private:
	std::filesystem::path path_;
};

/// <summary>処理が、指定した終了コードの FatalError を投げることを確認する。</summary>
template <typename Function>
void assertFatal(yc::ExitCode expected, Function&& function)
{
	try {
		function();
	} catch (const yc::FatalError& error) {
		Assert::AreEqual(static_cast<int>(expected), static_cast<int>(error.exitCode()));
		return;
	}
	Assert::Fail(L"FatalError が発生しない");
}

/// <summary>yc.exe の実行結果。</summary>
struct ProcessResult {
	/// <summary>終了コード。</summary>
	int exitCode = -1;
	/// <summary>標準出力。</summary>
	std::string output;
	/// <summary>標準エラー出力。</summary>
	std::string error;
};

/// <summary>テストの DLL と同じフォルダにある yc.exe を実行する。</summary>
/// <param name="arguments">コマンドラインの引数。</param>
/// <param name="directory">作業フォルダ。出力を受け取るファイルもここに作る。</param>
ProcessResult runCompiler(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	HMODULE module = nullptr;
	Assert::IsTrue(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&runCompiler), &module));
	wchar_t modulePath[MAX_PATH];
	Assert::AreNotEqual(DWORD{ 0 }, GetModuleFileNameW(module, modulePath, MAX_PATH));
	const std::filesystem::path executable = std::filesystem::path(modulePath).parent_path() / L"yc.exe";
	Assert::IsTrue(std::filesystem::exists(executable), L"yc.exe が無い。ソリューション全体をビルドすること");

	const std::filesystem::path outputPath = directory.path() / L"stdout.txt";
	const std::filesystem::path errorPath = directory.path() / L"stderr.txt";
	SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
	const auto create = [&](const std::filesystem::path& path) {
		return CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	};
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdOutput = create(outputPath);
	startup.hStdError = create(errorPath);

	std::wstring commandLine = L"\"" + executable.wstring() + L"\" " + arguments;
	PROCESS_INFORMATION process{};
	const BOOL started = CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
		nullptr, directory.path().c_str(), &startup, &process);
	CloseHandle(startup.hStdOutput);
	CloseHandle(startup.hStdError);
	Assert::IsTrue(started, L"yc.exe を起動できない");

	const DWORD wait = WaitForSingleObject(process.hProcess, 30000);
	if (wait != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 99);
	DWORD exitCode = 0;
	GetExitCodeProcess(process.hProcess, &exitCode);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	Assert::AreEqual(DWORD{ WAIT_OBJECT_0 }, wait, L"yc.exe が終了しない");
	return { static_cast<int>(exitCode), yc::readSourceFile(outputPath.wstring()), yc::readSourceFile(errorPath.wstring()) };
}

} // namespace

/// <summary>コマンドラインの解析のテスト。</summary>
TEST_CLASS(CommandLineTests)
{
public:
	/// <summary>既定値。</summary>
	TEST_METHOD(Defaults)
	{
		const yc::CommandLine result = yc::parseCommandLine({ L"main.y" });
		Assert::IsFalse(result.showHelp || result.showVersion || result.checkOnly || result.dumpAst);
		Assert::IsTrue(result.analysis.intType == yca::IntType::Int32);
		Assert::IsTrue(result.analysis.charType == yca::CharType::Char16);
		Assert::IsTrue(result.analysis.stringType == yca::StringType::String16);
		Assert::IsTrue(result.analysis.stringNewline == yca::StringNewline::Lf);
		Assert::AreEqual(size_t{ 1 }, result.sourceFiles.size());
	}

	/// <summary>オプションとソースファイルを、順序によらず指定できること。</summary>
	TEST_METHOD(AllOptions)
	{
		const yc::CommandLine result = yc::parseCommandLine({ L"a.y", L"--check", L"--dump-ast", L"--int-type=int64", L"b.y",
			L"--char-type=char8", L"--string-type=string32", L"--string-newline=crlf", L"--src-dir=x", L"--src-dir=y=z" });
		Assert::IsTrue(result.checkOnly && result.dumpAst);
		Assert::IsTrue(result.analysis.intType == yca::IntType::Int64);
		Assert::IsTrue(result.analysis.charType == yca::CharType::Char8);
		Assert::IsTrue(result.analysis.stringType == yca::StringType::String32);
		Assert::IsTrue(result.analysis.stringNewline == yca::StringNewline::CrLf);
		Assert::IsTrue(result.sourceFiles == std::vector<std::wstring>{ L"a.y", L"b.y" });
		Assert::IsTrue(result.sourceDirectories == std::vector<std::wstring>{ L"x", L"y=z" });
	}

	/// <summary>--help と --version には、ソースファイルが不要なこと。</summary>
	TEST_METHOD(HelpAndVersion)
	{
		Assert::IsTrue(yc::parseCommandLine({ L"-h" }).showHelp);
		Assert::IsTrue(yc::parseCommandLine({ L"--help" }).showHelp);
		Assert::IsTrue(yc::parseCommandLine({ L"--version" }).showVersion);
	}

	/// <summary>コマンドラインの誤り。</summary>
	TEST_METHOD(Errors)
	{
		const std::vector<std::vector<std::wstring>> cases = {
			{},
			{ L"--check" },
			{ L"a.y", L"--unknown" },
			{ L"a.y", L"-x" },
			{ L"a.y", L"-" },
			{ L"a.y", L"--Check" },
			{ L"a.y", L"--check=1" },
			{ L"a.y", L"--check", L"--check" },
			{ L"-h", L"--help" },
			{ L"a.y", L"--int-type" },
			{ L"a.y", L"--int-type=" },
			{ L"a.y", L"--int-type=int16" },
			{ L"a.y", L"--int-type=INT32" },
			{ L"a.y", L"--int-type=int32", L"--int-type=int64" },
			{ L"--src-dir" },
			{ L"a.y", L"-o", L"a.exe" },
			{ L"a.y", L"--target=dll" },
		};
		for (const auto& arguments : cases) {
			assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine(arguments); });
		}
	}
};

/// <summary>ソースファイルの検索と読み込みのテスト。</summary>
TEST_CLASS(SourceFileTests)
{
public:
	/// <summary>子ディレクトリも含めてパスの順に並べ、.y 以外は含めないこと。</summary>
	TEST_METHOD(SearchDirectory)
	{
		const TemporaryDirectory directory;
		const std::wstring c = directory.write(L"c.y");
		const std::wstring b = directory.write(L"b\\x.Y");
		const std::wstring a = directory.write(L"A.y");
		directory.write(L"d.yy");
		directory.write(L"d.txt");

		yc::CommandLine commandLine;
		commandLine.sourceDirectories = { directory.path().wstring() };
		Assert::IsTrue(yc::collectSourceFiles(commandLine) == std::vector<std::wstring>{ a, b, c });
	}

	/// <summary>同じファイルは、大文字と小文字や書き方が違っても 1 回だけ含めること。</summary>
	TEST_METHOD(RemoveDuplicates)
	{
		const TemporaryDirectory directory;
		const std::wstring a = directory.write(L"a.y");
		const std::wstring b = directory.write(L"b.y");

		yc::CommandLine commandLine;
		commandLine.sourceFiles = { b, (directory.path() / L"." / L"B.Y").wstring() };
		commandLine.sourceDirectories = { directory.path().wstring(), directory.path().wstring() };
		Assert::IsTrue(yc::collectSourceFiles(commandLine) == std::vector<std::wstring>{ b, a });
	}

	/// <summary>ディレクトリの指定の誤り。</summary>
	TEST_METHOD(DirectoryErrors)
	{
		const TemporaryDirectory directory;
		const std::wstring file = directory.write(L"sub\\a.txt");
		for (const std::wstring& path : { (directory.path() / L"none").wstring(), file, directory.path().wstring() }) {
			yc::CommandLine commandLine;
			commandLine.sourceDirectories = { path };
			assertFatal(yc::ExitCode::CommandLineError, [&] { yc::collectSourceFiles(commandLine); });
		}
	}

	/// <summary>ファイルの内容を変えずに読み込むこと。</summary>
	TEST_METHOD(ReadFile)
	{
		const TemporaryDirectory directory;
		const std::string content = "\xEF\xBB\xBF" "a\r\nb\n" + std::string(100000, 'x');
		Assert::IsTrue(content == yc::readSourceFile(directory.write(L"a.y", content)));
		Assert::IsTrue(yc::readSourceFile(directory.write(L"b.y")).empty());
		assertFatal(yc::ExitCode::InternalError, [&] { yc::readSourceFile((directory.path() / L"none.y").wstring()); });
	}
};

/// <summary>メッセージの形式のテスト。</summary>
TEST_CLASS(FormatTests)
{
public:
	/// <summary>診断の形式。</summary>
	TEST_METHOD(Diagnostic)
	{
		const std::string message = "構文エラー";
		yca::Diagnostic diagnostic{ 0, 0x00020001, yca::Severity::Error, 10, 5, static_cast<uint32_t>(message.size()), message.data() };
		Assert::AreEqual(std::string("main.y(10,5): error Y00020001: 構文エラー\n"), yc::formatDiagnostic("main.y", diagnostic));
		diagnostic.severity = yca::Severity::Warning;
		diagnostic.code = 0x0004000a;
		Assert::AreEqual(std::string("main.y(10,5): warning Y0004000a: 構文エラー\n"), yc::formatDiagnostic("main.y", diagnostic));
	}

	/// <summary>UTF-16 から UTF-8 への変換。</summary>
	TEST_METHOD(Utf8)
	{
		Assert::AreEqual(std::string("aあ😀"), yc::toUtf8(L"aあ😀"));
		Assert::AreEqual(std::string(), yc::toUtf8(L""));
	}
};

/// <summary>yc.exe を実行するテスト。</summary>
TEST_CLASS(ProcessTests)
{
public:
	/// <summary>使い方とバージョンの表示。両方を指定した場合は使い方を優先すること。</summary>
	TEST_METHOD(Information)
	{
		const TemporaryDirectory directory;
		const ProcessResult help = runCompiler(L"--version --help", directory);
		Assert::AreEqual(0, help.exitCode);
		Assert::IsTrue(help.output.starts_with("使い方: yc"));
		const ProcessResult version = runCompiler(L"--version", directory);
		Assert::AreEqual(0, version.exitCode);
		Assert::IsTrue(version.output.starts_with("yc "));
	}

	/// <summary>コマンドラインの誤りの終了コードと形式。</summary>
	TEST_METHOD(CommandLineError)
	{
		const TemporaryDirectory directory;
		const ProcessResult result = runCompiler(L"--unknown", directory);
		Assert::AreEqual(2, result.exitCode);
		Assert::IsTrue(result.error.starts_with("yc: error: "));
		Assert::IsTrue(result.output.empty());
	}

	/// <summary>コンパイルエラーの終了コードと形式。</summary>
	TEST_METHOD(CompileError)
	{
		const TemporaryDirectory directory;
		directory.write(L"日本語.y", "package p;\npublic func f() { a = ; }");
		const ProcessResult result = runCompiler(L"--check 日本語.y", directory);
		Assert::AreEqual(1, result.exitCode);
		Assert::IsTrue(result.error.starts_with("日本語.y(2,23): error Y00020005: "));
	}

	/// <summary>ファイルを読めない場合の終了コード。</summary>
	TEST_METHOD(MissingFile)
	{
		const TemporaryDirectory directory;
		const ProcessResult result = runCompiler(L"--check none.y", directory);
		Assert::AreEqual(3, result.exitCode);
		Assert::IsTrue(result.error.starts_with("yc: error: "));
	}

	/// <summary>構文木を標準出力に表示すること。</summary>
	TEST_METHOD(DumpAst)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;");
		const ProcessResult result = runCompiler(L"--check --dump-ast a.y", directory);
		Assert::AreEqual(std::string("// a.y\nCompilationUnit (1,1)\n  Package p (1,1)\n"), result.output);
		Assert::AreEqual(1, result.exitCode);
		Assert::IsTrue(result.error.starts_with("a.y(1,1): error Y00030002: "));
	}

	/// <summary>--check は、エラーがなければ成功し、警告は表示だけすること。</summary>
	TEST_METHOD(CheckSucceeds)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { f(); 0 }");
		directory.write(L"b.y", "package p; internal func f() { var a = if (true) 1 else 2i64; }");
		const ProcessResult result = runCompiler(L"--check a.y b.y", directory);
		Assert::AreEqual(0, result.exitCode);
		Assert::IsTrue(result.error.starts_with("b.y(1,40): warning Y00040001: "));
		Assert::IsTrue(result.output.empty());
	}

	/// <summary>オプションが意味解析に反映されること。</summary>
	TEST_METHOD(TypeOptions)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 0 }");
		Assert::AreEqual(1, runCompiler(L"--check --int-type=int64 a.y", directory).exitCode);
	}

	/// <summary>コード生成が未実装の間は、--check が無い場合を成功として扱わないこと。</summary>
	TEST_METHOD(CodeGenerationIsNotImplemented)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 0 }");
		const ProcessResult result = runCompiler(L"a.y", directory);
		Assert::AreEqual(3, result.exitCode);
		Assert::IsTrue(result.error.find("コード生成はまだ実装されていません") != std::string::npos);
	}
};

} // namespace yc_tests
