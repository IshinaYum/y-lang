// yc_tests.cpp : yc のテスト
#include "pch.h"

#include <CppUnitTest.h>

#include "command_line.h"
#include "compiler.h"
#include "errors.h"
#include "project_file.h"
#include "source_files.h"
#include "test_support.h"
#include "text.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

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
		Assert::IsTrue(result.target == yc::Target::Exe && result.subsystem == yc::Subsystem::Console && !result.optimize);
		Assert::IsTrue(result.output.empty() && result.objectDirectory.empty() && result.abiId.empty());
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

	/// <summary>出力に関するオプション。</summary>
	TEST_METHOD(OutputOptions)
	{
		const yc::CommandLine exe = yc::parseCommandLine({ L"--src-dir=x", L"-o", L"out\\a b.exe", L"--obj-dir=tmp", L"--subsystem=windows", L"-O2" });
		Assert::IsTrue(exe.output == L"out\\a b.exe" && exe.objectDirectory == L"tmp");
		Assert::IsTrue(exe.subsystem == yc::Subsystem::Windows && exe.optimize);
		const yc::CommandLine dll = yc::parseCommandLine({ L"a.y", L"--target=dll", L"-O0", L"-g" });
		Assert::IsTrue(dll.target == yc::Target::Dll && !dll.optimize && dll.debug && !exe.debug);
		// --check の場合は出力しないので、-o を省略できる
		Assert::IsTrue(yc::parseCommandLine({ L"--src-dir=x", L"--check" }).checkOnly);
	}

	/// <summary>警告に関するオプション。</summary>
	TEST_METHOD(WarningOptions)
	{
		const yc::CommandLine defaults = yc::parseCommandLine({ L"a.y" });
		Assert::IsTrue(defaults.warningLevel == yc::WarningLevel::Default && !defaults.warningsAsErrors && defaults.disabledWarnings.empty());
		const yc::CommandLine all = yc::parseCommandLine({ L"a.y", L"--warn=all", L"--warn-as-error",
			L"--no-warn=Y00040001", L"--no-warn=00040001", L"--no-warn=Y0004FFFF", L"--no-warn=Y0004000a" });
		Assert::IsTrue(all.warningLevel == yc::WarningLevel::All && all.warningsAsErrors);
		Assert::IsTrue(all.disabledWarnings == std::set<uint32_t>{ 0x00040001, 0x0004000a, 0x0004ffff });
		Assert::IsTrue(yc::parseCommandLine({ L"a.y", L"--warn=none" }).warningLevel == yc::WarningLevel::None);
		Assert::IsTrue(yc::parseCommandLine({ L"a.y", L"--warn=default" }).warningLevel == yc::WarningLevel::Default);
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
			{ L"--src-dir=x" },
			{ L"a.y", L"-o" },
			{ L"a.y", L"-o", L"" },
			{ L"a.y", L"-o", L"--check" },
			{ L"a.y", L"-o", L"dir\\" },
			{ L"a.y", L"-o", L"a.exe", L"-o", L"b.exe" },
			{ L"a.y", L"--obj-dir" },
			{ L"a.y", L"--target=lib" },
			{ L"a.y", L"--subsystem=native" },
			{ L"a.y", L"--subsystem=console", L"--target=dll" },
			{ L"a.y", L"--target=dll", L"--id" },
			{ L"a.y", L"--target=dll", L"--id=" },
			{ L"a.y", L"--target=dll", L"--id=00000000-0000-0000-0000-000000000000" },
			{ L"a.y", L"--target=dll", L"--id=12345678-90ab-cdef-1234-567890abcde" },
			{ L"a.y", L"--target=dll", L"--id=12345678-90ab-cdef-1234-567890abcdef0" },
			{ L"a.y", L"--target=dll", L"--id=12345678-90ab-cdef-1234-567890abcdeg" },
			{ L"a.y", L"--target=dll", L"--id=1234567890abcdef1234567890abcdef" },
			{ L"a.y", L"--target=dll", L"--id=123456789-0ab-cdef-1234-567890abcdef" },
			{ L"a.y", L"--target=dll", L"--id={12345678-90ab-cdef-1234-567890abcdef}" },
			{ L"a.y", L"--target=dll", L"--id=12345678-90ab-cdef-1234-567890abcde\uff11" },
			{ L"a.y", L"--target=dll", L"--id=12345678-90ab-cdef-1234-567890abcdef", L"--id=12345678-90ab-cdef-1234-567890abcdef" },
			{ L"a.y", L"--id=12345678-90ab-cdef-1234-567890abcdef" },
			{ L"a.y", L"--target=exe", L"--id=12345678-90ab-cdef-1234-567890abcdef" },
			{ L"a.y", L"-O1" },
			{ L"a.y", L"-O0", L"-O2" },
			{ L"a.y", L"-O2", L"-O2" },
			{ L"a.y", L"-r" },
			{ L"a.y", L"-r", L"" },
			{ L"a.y", L"-r", L"-g" },
			{ L"a.y", L"-r=b.dll" },
			{ L"a.y", L"-g", L"-g" },
			{ L"a.y", L"--warn" },
			{ L"a.y", L"--warn=ALL" },
			{ L"a.y", L"--warn=all", L"--warn=all" },
			{ L"a.y", L"--warn-as-error=1" },
			{ L"a.y", L"--warn-as-error", L"--warn-as-error" },
			{ L"a.y", L"--no-warn" },
			{ L"a.y", L"--no-warn=" },
			{ L"a.y", L"--no-warn=40001" },
			{ L"a.y", L"--no-warn=0x00040001" },
			{ L"a.y", L"--no-warn=y00040001" },
			{ L"a.y", L"--no-warn=Y0004000g" },
			{ L"a.y", L"--no-warn=Y000400010" },
			{ L"a.y", L"--no-warn=Y00040001,Y00040002" },
			{ L"a.y", L"--no-warn=Y00030001" },
			{ L"a.y", L"--no-warn=Y00040000" },
			{ L"a.y", L"--no-warn=Y00050000" },
		};
		for (const auto& arguments : cases) {
			assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine(arguments); });
		}
	}

	/// <summary>ABI ID を小文字に揃えること。プロジェクトの値を上書きでき、EXE に変えた場合は無視すること。</summary>
	TEST_METHOD(AbiId)
	{
		const std::string expected = "12345678-90ab-cdef-1234-567890abcdef";
		Assert::AreEqual(expected, yc::parseCommandLine({ L"a.y", L"--id=12345678-90AB-cdef-1234-567890ABCDEF", L"--target=dll" }).abiId);

		const TemporaryDirectory directory;
		const std::wstring project = L"--project=" + directory.write(L"lib.yproj", R"({"version":2,"sourceFiles":["a.y"],"target":"dll","id":"12345678-90AB-CDEF-1234-567890abcdef","output":"a.dll"})");
		const std::wstring other = L"--id=11111111-2222-3333-4444-555555555555";
		Assert::AreEqual(expected, yc::parseCommandLine({ project }).abiId);
		Assert::AreEqual(expected, yc::parseCommandLine({ project, L"--target=dll" }).abiId);
		Assert::AreEqual(std::string("11111111-2222-3333-4444-555555555555"), yc::parseCommandLine({ project, other }).abiId);
		Assert::IsTrue(yc::parseCommandLine({ project, L"--target=exe", L"-o", L"a.exe" }).abiId.empty());
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ project, L"--target=exe", L"-o", L"a.exe", other }); });

		const std::wstring executable = L"--project=" + directory.write(L"app.yproj", R"({"version":1,"sourceFiles":["a.y"],"output":"a.exe"})");
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ executable, other }); });
		Assert::IsFalse(yc::parseCommandLine({ executable, other, L"--target=dll", L"-o", L"a.dll" }).abiId.empty());
	}

	/// <summary>--no-std とプロジェクトの standardLibrary の、どちらかを指定すると自動参照しないこと。</summary>
	TEST_METHOD(StandardLibrary)
	{
		Assert::IsTrue(yc::parseCommandLine({ L"a.y" }).standardLibrary);
		Assert::IsFalse(yc::parseCommandLine({ L"a.y", L"--no-std" }).standardLibrary);
		assertFatal(yc::ExitCode::CommandLineError, [] { yc::parseCommandLine({ L"a.y", L"--no-std=1" }); });
		assertFatal(yc::ExitCode::CommandLineError, [] { yc::parseCommandLine({ L"a.y", L"--no-std", L"--no-std" }); });

		const TemporaryDirectory directory;
		const auto project = [&](const std::string& settings) {
			return L"--project=" + directory.write(L"app.yproj", "{\"sourceFiles\":[\"a.y\"],\"output\":\"a.exe\"," + settings + "}");
		};
		Assert::IsTrue(yc::parseCommandLine({ project(R"("version":1)") }).standardLibrary);
		Assert::IsFalse(yc::parseCommandLine({ project(R"("version":1)"), L"--no-std" }).standardLibrary);
		Assert::IsTrue(yc::parseCommandLine({ project(R"("version":2,"standardLibrary":true)") }).standardLibrary);
		Assert::IsFalse(yc::parseCommandLine({ project(R"("version":2,"standardLibrary":false)") }).standardLibrary);
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ project(R"("version":1,"standardLibrary":false)") }); });
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ project(R"("version":2,"standardLibrary":"false")") }); });
	}

	/// <summary>プロジェクトの設定を読み込み、明示したオプションで上書きする。</summary>
	TEST_METHOD(ProjectOptions)
	{
		const TemporaryDirectory directory;
		const std::wstring source = directory.write(L"src\\main.y", "public func entrypoint(): int32 { 0i32 }");
		const std::wstring project = directory.write(L"app.yproj", R"({"version":1,"sourceDirectories":["src"],"sourceFiles":["src/main.y"],"output":"bin/app.exe","intType":"int64","debug":true,"disabledWarnings":["Y00040001"]})");
		const yc::CommandLine commandLine = yc::parseCommandLine({ L"--project=" + project, L"--int-type=int32", L"--check", L"--no-warn=Y00040002" });
		Assert::IsTrue(commandLine.projectMode && commandLine.checkOnly && commandLine.debug);
		Assert::IsTrue(commandLine.analysis.intType == yca::IntType::Int32);
		Assert::IsTrue(commandLine.disabledWarnings == std::set<uint32_t>{ 0x00040001, 0x00040002 });
		Assert::IsTrue(yc::collectSourceFiles(commandLine) == std::vector<std::wstring>{ source });
		Assert::IsTrue(commandLine.output == (directory.path() / L"bin\\app.exe").wstring());
	}

	/// <summary>形式、パス、入力、オプションの誤りを検出する。</summary>
	TEST_METHOD(ProjectErrors)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y");
		for (const char* content : {
			R"({"version":2,"unknown":true})", R"({"version":1,"version":1,"sourceFiles":["main.y"]})",
			R"({"version":1,"sourceFiles":["../outside.y"]})", R"({"version":1,"sourceFiles":["main.y"],})",
			R"({"version":1,"sourceFiles":[]})", R"({"version":1,"sourceFiles":["main.y"],"unknown":1})",
			R"({"version":1,"sourceFiles":["main.y"],"target":"dll","subsystem":"console"})",
			R"({"version":0,"sourceFiles":["main.y"]})", R"({"version":3,"sourceFiles":["main.y"]})",
			R"({"version":2,"sourceFiles":["main.y"],"unknown":1})",
			R"({"version":1,"sourceFiles":["main.y"],"target":"dll","id":"12345678-90ab-cdef-1234-567890abcdef"})",
			R"({"version":2,"sourceFiles":["main.y"],"id":"12345678-90ab-cdef-1234-567890abcdef"})",
			R"({"version":2,"sourceFiles":["main.y"],"target":"dll","id":1})",
			R"({"version":2,"sourceFiles":["main.y"],"target":"dll","id":""})",
			R"({"version":2,"sourceFiles":["main.y"],"target":"dll","id":"00000000-0000-0000-0000-000000000000"})"
		}) {
			const std::wstring project = directory.write(L"bad.yproj", content);
			assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ L"--project=" + project, L"--check" }); });
		}
		const std::wstring project = directory.write(L"good.yproj", R"({"version":1,"sourceFiles":["main.y"],"output":"app.exe"})");
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ L"--project=" + project, L"main.y" }); });
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ L"--project=" + project, L"--project=" + project }); });
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::parseCommandLine({ L"--project=" + project, L"--target=dll" }); });
	}
};

/// <summary>プロジェクトファイルの読み込みのテスト。</summary>
TEST_CLASS(ProjectFileTests)
{
	/// <summary>省略したキーは既定値になり、パスはプロジェクトファイルを基準に解決する。</summary>
	TEST_METHOD(Defaults)
	{
		const TemporaryDirectory directory;
		const std::wstring project = directory.write(L"app.yproj", R"({"version":1,"sourceDirectories":["."],"sourceFiles":["src/main.y"],"references":["lib/math.dll"]})");
		const yc::CommandLine settings = yc::readProject(project);
		Assert::IsTrue(settings.projectMode);
		Assert::IsTrue(settings.target == yc::Target::Exe && settings.subsystem == yc::Subsystem::Console);
		Assert::IsTrue(settings.warningLevel == yc::WarningLevel::Default);
		Assert::IsFalse(settings.optimize || settings.debug || settings.warningsAsErrors);
		Assert::IsTrue(settings.analysis.intType == yca::IntType::Int32 && settings.analysis.charType == yca::CharType::Char16);
		Assert::IsTrue(settings.analysis.stringType == yca::StringType::String16 && settings.analysis.stringNewline == yca::StringNewline::Lf);
		Assert::IsTrue(settings.output.empty() && settings.objectDirectory.empty() && settings.disabledWarnings.empty());
		Assert::IsTrue(settings.sourceFiles == std::vector<std::wstring>{ (directory.path() / L"src\\main.y").wstring() });
		Assert::IsTrue(settings.references == std::vector<std::wstring>{ (directory.path() / L"lib\\math.dll").wstring() });
	}

	/// <summary>指定した値を読み込む。先頭の BOM は無視する。</summary>
	TEST_METHOD(Values)
	{
		const TemporaryDirectory directory;
		const std::wstring project = directory.write(L"lib.yproj", "\xef\xbb\xbf" R"({"version":1,"sourceFiles":["a.y"],"target":"dll","intType":"int64","charType":"char8","stringType":"string32","stringNewline":"crlf","optimization":"O2","debug":true,"warningLevel":"none","warningsAsErrors":true,"disabledWarnings":["Y00040001"],"objDirectory":"obj"})");
		const yc::CommandLine settings = yc::readProject(project);
		Assert::IsTrue(settings.target == yc::Target::Dll && settings.warningLevel == yc::WarningLevel::None);
		Assert::IsTrue(settings.optimize && settings.debug && settings.warningsAsErrors);
		Assert::IsTrue(settings.analysis.intType == yca::IntType::Int64 && settings.analysis.charType == yca::CharType::Char8);
		Assert::IsTrue(settings.analysis.stringType == yca::StringType::String32 && settings.analysis.stringNewline == yca::StringNewline::CrLf);
		Assert::IsTrue(settings.disabledWarnings == std::set<uint32_t>{ 0x00040001 });
		Assert::IsTrue(settings.objectDirectory == (directory.path() / L"obj").wstring());
	}

	/// <summary>ファイルが無い場合と、拡張子や値に誤りがある場合を区別する。</summary>
	TEST_METHOD(Errors)
	{
		const TemporaryDirectory directory;
		assertFatal(yc::ExitCode::InternalError, [&] { yc::readProject((directory.path() / L"missing.yproj").wstring()); });
		const std::wstring json = directory.write(L"app.json", R"({"version":1,"sourceFiles":["a.y"]})");
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::readProject(json); });
		const std::wstring project = directory.write(L"app.yproj", R"({"version":1,"sourceFiles":["a.y"],"intType":"int16"})");
		assertFatal(yc::ExitCode::CommandLineError, [&] { yc::readProject(project); });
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

	/// <summary>警告のオプションに従って、表示と終了コードが変わること。</summary>
	TEST_METHOD(Warnings)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { var a = if (true) 1 else 2i64; 7 }");
		directory.write(L"bad.y", "package p; public func entrypoint(): int32 { var a = if (true) 1 else 2i64; x }");
		const std::string location = "a.y(1,54): ";
		for (const std::wstring option : { L"", L"--warn=default ", L"--warn=all ", L"--no-warn=Y00040002 " }) {
			const ProcessResult result = runCompiler(option + L"a.y", directory);
			Assert::AreEqual(0, result.exitCode, option.c_str());
			Assert::IsTrue(result.error.starts_with(location + "warning Y00040001: "), option.c_str());
		}
		// 出さない警告は、エラーとしても扱わない
		for (const std::wstring option : { L"--warn=none ", L"--warn=none --warn-as-error ", L"--no-warn=Y00040001 ", L"--warn=all --no-warn=00040001 --warn-as-error " }) {
			const ProcessResult result = runCompiler(option + L"a.y", directory);
			Assert::AreEqual(0, result.exitCode, option.c_str());
			Assert::AreEqual(std::string(), result.error, option.c_str());
		}
		Assert::AreEqual(7, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
		std::filesystem::remove(directory.path() / L"a.exe");
		for (const std::wstring option : { L"", L"--check " }) {
			const ProcessResult result = runCompiler(option + L"--warn-as-error a.y", directory);
			Assert::AreEqual(1, result.exitCode, option.c_str());
			Assert::IsTrue(result.error.starts_with(location + "error Y00040001: "), option.c_str());
		}
		Assert::IsFalse(std::filesystem::exists(directory.path() / L"a.exe"));

		// エラーは、どの指定でも表示する
		const ProcessResult error = runCompiler(L"--warn=none bad.y", directory);
		Assert::AreEqual(1, error.exitCode);
		Assert::IsTrue(error.error.starts_with("bad.y(1,77): error Y00030007: "));
	}

	/// <summary>オプションが意味解析に反映されること。</summary>
	TEST_METHOD(TypeOptions)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 0 }");
		Assert::AreEqual(1, runCompiler(L"--check --int-type=int64 a.y", directory).exitCode);
	}

	/// <summary>プロジェクトの入力と設定で解析し、診断に絶対パスを使う。</summary>
	TEST_METHOD(ProjectCheck)
	{
		const TemporaryDirectory directory;
		const std::wstring source = directory.write(L"src\\main.y", "package p; public func entrypoint(): int32 { 0 }");
		directory.write(L"app.yproj", R"({"version":1,"sourceDirectories":["src"],"intType":"int64"})");
		const ProcessResult invalid = runCompiler(L"--check --project=app.yproj", directory);
		Assert::AreEqual(1, invalid.exitCode);
		Assert::IsTrue(invalid.error.starts_with(yc::toUtf8(source) + "(1,"));
		const ProcessResult valid = runCompiler(L"--check --project=app.yproj --int-type=int32", directory);
		Assert::AreEqual(0, valid.exitCode);
		Assert::IsTrue(valid.error.empty());
	}
};

} // namespace yc_tests
