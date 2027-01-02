// output_tests.cpp : 出力ファイルと中間ファイルのテスト
#include "pch.h"

#include <map>
#include <optional>
#include <set>
#include <thread>

#include <CppUnitTest.h>

#include "source_files.h"
#include "test_support.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

// 戻り値が 7 のプログラム
constexpr std::string_view simpleProgram = "package p; public func entrypoint(): int32 { 7 }";

/// <summary>コンパイルし、成功することを確認する。</summary>
void compile(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	Assert::AreEqual(std::string(), result.error);
	Assert::AreEqual(std::string(), result.output);
	Assert::AreEqual(0, result.exitCode);
}

/// <summary>コンパイルが、指定した終了コードで失敗し、1 つのメッセージを表示することを確認する。</summary>
void assertFailure(int exitCode, const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	Assert::IsTrue(result.error.starts_with("yc: error: "), arguments.c_str());
	Assert::AreEqual(exitCode, result.exitCode, arguments.c_str());
}

/// <summary>フォルダにあるオブジェクトファイルの、名前と更新日時を返す。</summary>
std::map<std::wstring, std::filesystem::file_time_type> objects(const std::filesystem::path& directory)
{
	std::map<std::wstring, std::filesystem::file_time_type> result;
	for (const auto& item : std::filesystem::directory_iterator(directory)) {
		if (item.path().extension() == L".obj") result.emplace(item.path().filename().wstring(), item.last_write_time());
	}
	return result;
}

/// <summary>ファイルを開き、他のプログラムが書き込めないようにする。</summary>
class LockedFile {
public:
	/// <summary>ファイルを指定して開く。</summary>
	explicit LockedFile(const std::filesystem::path& path)
		: handle_(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr))
	{
		Assert::IsTrue(handle_ != INVALID_HANDLE_VALUE);
	}

	/// <summary>閉じる。</summary>
	~LockedFile()
	{
		CloseHandle(handle_);
	}

	LockedFile(const LockedFile&) = delete;
	LockedFile& operator=(const LockedFile&) = delete;

private:
	HANDLE handle_;
};

/// <summary>読み込んだ DLL。</summary>
class LoadedLibrary {
public:
	/// <summary>DLL を読み込む。</summary>
	explicit LoadedLibrary(const std::filesystem::path& path) : module_(LoadLibraryW(path.c_str()))
	{
		Assert::IsNotNull(module_, L"DLL を読み込めない");
	}

	/// <summary>解放する。</summary>
	~LoadedLibrary()
	{
		FreeLibrary(module_);
	}

	LoadedLibrary(const LoadedLibrary&) = delete;
	LoadedLibrary& operator=(const LoadedLibrary&) = delete;

	/// <summary>エクスポートされた関数を返す。無い場合は nullptr。</summary>
	template <typename Function>
	Function* find(const char* name) const
	{
		return reinterpret_cast<Function*>(GetProcAddress(module_, name));
	}

private:
	HMODULE module_;
};

/// <summary>EXE のサブシステムの値を返す。</summary>
WORD subsystemOf(const std::filesystem::path& path)
{
	const std::string content = yc::readSourceFile(path.wstring());
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(content.data());
	return reinterpret_cast<const IMAGE_NT_HEADERS64*>(content.data() + dos->e_lfanew)->OptionalHeader.Subsystem;
}

} // namespace

/// <summary>出力ファイルのテスト。</summary>
TEST_CLASS(OutputTests)
{
public:
	/// <summary>-o を省略した場合は、最初のソースの名前でカレントディレクトリに出力すること。</summary>
	TEST_METHOD(DefaultOutput)
	{
		const TemporaryDirectory directory;
		directory.write(L"sub\\first.y", "package p;");
		directory.write(L"second.y", simpleProgram);
		compile(L"sub\\first.y second.y", directory);
		Assert::AreEqual(7, runProcess(directory.path() / L"first.exe", L"", directory).exitCode);
		Assert::IsTrue(std::filesystem::is_directory(directory.path() / L"obj" / L"first.exe"));
		compile(L"--target=dll sub\\first.y", directory);
		Assert::IsTrue(std::filesystem::exists(directory.path() / L"first.dll"));
	}

	/// <summary>--check とコンパイルエラーの場合は、何も出力しないこと。</summary>
	TEST_METHOD(NoOutput)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		directory.write(L"bad.y", "package p; public func entrypoint(): int32 { x }");
		compile(L"--check -o a.exe a.y", directory);
		Assert::AreEqual(1, runCompiler(L"bad.y", directory).exitCode);
		Assert::IsFalse(std::filesystem::exists(directory.path() / L"a.exe") || std::filesystem::exists(directory.path() / L"bad.exe")
			|| std::filesystem::exists(directory.path() / L"obj"));
	}

	/// <summary>ABI ID を指定した DLL だけが、それを表す変数をエクスポートすること。</summary>
	TEST_METHOD(AbiIdExport)
	{
		for (const std::wstring option : { L"-O0", L"-O2", L"-g" }) {
			const TemporaryDirectory directory;
			directory.write(L"a.y", "package lib; public func f(): int32 { 1 }");
			compile(option + L" --target=dll --id=12345678-90AB-CDEF-1234-567890ABCDEF a.y -o with.dll", directory);
			compile(option + L" --target=dll a.y -o without.dll", directory);
			const char* const name = "$abi.12345678-90ab-cdef-1234-567890abcdef";
			Assert::IsTrue(LoadedLibrary(directory.path() / L"with.dll").find<char()>(name) != nullptr);
			Assert::IsTrue(LoadedLibrary(directory.path() / L"without.dll").find<char()>(name) == nullptr);
			Assert::IsTrue(yc::readSourceFile((directory.path() / L"without.dll").wstring()).find("$abi.") == std::string::npos);
		}
	}

	/// <summary>DLL は、public の関数だけをエクスポートすること。</summary>
	TEST_METHOD(DllExports)
	{
		for (const std::wstring option : { L"-O0", L"-O2" }) {
			const TemporaryDirectory directory;
			directory.write(L"a.y", "package my.lib;\n"
				"public func scale(a: int32, b: double, c: bool): double { if (c) hidden(a) * b else 0.0 }\n"
				"internal func hidden(a: int32): int32 { a + 1 }\n"
				"public func isBig(a: uint8): bool { a > 100u8 }\n");
			compile(option + L" --target=dll a.y -o out\\my.dll", directory);
			// インポートライブラリは出力しない
			Assert::AreEqual(ptrdiff_t{ 2 }, std::distance(std::filesystem::directory_iterator(directory.path() / L"out"), std::filesystem::directory_iterator()));

			const LoadedLibrary library(directory.path() / L"out" / L"my.dll");
			const auto scale = library.find<double(int32_t, double, bool)>("my.lib.scale");
			const auto isBig = library.find<bool(uint8_t)>("my.lib.isBig");
			Assert::IsTrue(scale && isBig);
			Assert::AreEqual(7.5, scale(2, 2.5, true));
			Assert::AreEqual(0.0, scale(2, 2.5, false));
			Assert::IsTrue(isBig(101) && !isBig(100));
			Assert::IsTrue(library.find<int()>("my.lib.hidden") == nullptr);
		}
	}

	/// <summary>--subsystem の値が EXE に記録されること。</summary>
	TEST_METHOD(SubsystemOption)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		compile(L"a.y", directory);
		Assert::AreEqual(WORD{ IMAGE_SUBSYSTEM_WINDOWS_CUI }, subsystemOf(directory.path() / L"a.exe"));
		compile(L"--subsystem=windows a.y", directory);
		Assert::AreEqual(WORD{ IMAGE_SUBSYSTEM_WINDOWS_GUI }, subsystemOf(directory.path() / L"a.exe"));
		Assert::AreEqual(7, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
	}

	/// <summary>出力先に書けない場合は終了コード 3 で終了し、前回の出力を残すこと。</summary>
	TEST_METHOD(OutputInUse)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		compile(L"a.y", directory);
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 8 }");
		{
			const LockedFile lock(directory.path() / L"a.exe");
			assertFailure(3, L"a.y", directory);
		}
		Assert::AreEqual(7, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
		compile(L"a.y", directory);
		Assert::AreEqual(8, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
	}

	/// <summary>出力先に短い時間だけ書けない場合は、再試行して成功すること。</summary>
	TEST_METHOD(OutputBrieflyInUse)
	{
		for (const std::wstring locked : { L"a.exe", L"a.pdb" }) {
			const TemporaryDirectory directory;
			directory.write(L"a.y", simpleProgram);
			compile(L"-g a.y", directory);
			directory.write(L"a.y", "package p; public func entrypoint(): int32 { 8 }");

			// リンクの結果ができた後は、出力先への移動を試みている
			const std::filesystem::path linked = directory.path() / L"obj" / L"a.exe" / L"link" / L"a.exe";
			Assert::IsFalse(std::filesystem::exists(linked));
			std::optional<LockedFile> lock(directory.path() / locked);
			ProcessResult result;
			std::thread compiler([&] { result = runCompiler(L"-g a.y", directory); });
			const ULONGLONG start = GetTickCount64();
			while (!std::filesystem::exists(linked) && GetTickCount64() - start < 10000) Sleep(1);
			Sleep(200);
			const bool isWaiting = std::filesystem::exists(linked);
			lock.reset();
			compiler.join();
			Assert::IsTrue(isWaiting, locked.c_str());
			Assert::AreEqual(std::string(), result.error, locked.c_str());
			Assert::AreEqual(0, result.exitCode, locked.c_str());
			Assert::AreEqual(8, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
		}
	}

	/// <summary>リンクに失敗した場合は、リンカーのメッセージを表示し、前回の出力を残すこと。</summary>
	TEST_METHOD(LinkFailure)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		compile(L"a.y", directory);
		const LockedFile lock(directory.path() / L"obj" / L"a.exe" / L"link" / L"a.exe");
		const ProcessResult result = runCompiler(L"a.y", directory);
		Assert::AreEqual(3, result.exitCode);
		Assert::IsTrue(result.error.starts_with("yc: error: ") && result.error.find("lld-link: error: ") != std::string::npos);
		Assert::AreEqual(7, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
	}

	/// <summary>出力先の指定の誤り。</summary>
	TEST_METHOD(OutputErrors)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		directory.write(L"file");
		assertFailure(2, L"a.y -o .\\A.Y", directory);
		Assert::AreEqual(std::string(simpleProgram), yc::readSourceFile((directory.path() / L"a.y").wstring()));
		assertFailure(3, L"a.y -o file\\a.exe", directory);
		assertFailure(3, L"a.y --obj-dir=file", directory);
		std::filesystem::create_directories(directory.path() / L"directory.exe");
		assertFailure(3, L"a.y -o directory.exe", directory);
	}

	/// <summary>環境変数 LINK の影響を受けないこと。</summary>
	TEST_METHOD(LinkEnvironmentVariable)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		SetEnvironmentVariableW(L"LINK", L"/unknown-file.obj none.obj");
		const ProcessResult result = runCompiler(L"a.y", directory);
		SetEnvironmentVariableW(L"LINK", nullptr);
		Assert::AreEqual(std::string(), result.error);
		Assert::AreEqual(0, result.exitCode);
	}

	/// <summary>扱えない DLL の指定。</summary>
	TEST_METHOD(ImportErrors)
	{
		for (const std::string declaration : { "import \"\" { internal func f(); }", "import \"sub\\\\a.dll\" { internal func f(); }",
			"import \"a.dll\" { internal func f() as \"g\\n\"; }", "import \"a\\0.dll\" { internal func f(); }" }) {
			const TemporaryDirectory directory;
			directory.write(L"a.y", std::string("package p; ") + declaration + " public func entrypoint(): int32 { f(); 0 }");
			assertFailure(3, L"a.y", directory);
		}
	}

	/// <summary>仕様書の例をコンパイルできること。メッセージボックスを表示するので、実行はしない。</summary>
	TEST_METHOD(DocumentExample)
	{
		const std::filesystem::path example = repositoryPath() / L"docs\\example\\001.y";
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			compile(option + L"\"" + example.wstring() + L"\"", directory);
			Assert::IsTrue(std::filesystem::exists(directory.path() / L"001.exe"));
		}
	}
};

/// <summary>変更のあったファイルだけのコンパイルのテスト。</summary>
TEST_CLASS(IncrementalTests)
{
public:
	/// <summary>変更したソースに応じて、必要なオブジェクトファイルだけを作り直すこと（code-generation.md の「8.4」）。</summary>
	TEST_METHOD(RebuildChangedSources)
	{
		const TemporaryDirectory directory;
		const std::string main = "package p; public func entrypoint(): int32 { cast<int32>(f(1)) }";
		directory.write(L"main.y", main);
		directory.write(L"f.y", "package p; internal func f(a: int32): int32 { a + 1 }");
		directory.write(L"other.y", "package p; internal func other(): int32 { 5 }");
		Assert::AreEqual(2, build(directory, L""));
		Assert::IsTrue(std::set<std::wstring>{ L"main.y", L"f.y", L"other.y", L"$runtime" } == changed_);

		// 変更なし
		Assert::AreEqual(2, build(directory, L""));
		Assert::IsTrue(changed_.empty());

		// コメントと空白だけの変更
		directory.write(L"f.y", "package p;\n// comment\ninternal func f(a: int32): int32 {\n\ta + 1\n}");
		Assert::AreEqual(2, build(directory, L""));
		Assert::IsTrue(changed_.empty());

		// 関数の本体の変更
		directory.write(L"f.y", "package p; internal func f(a: int32): int32 { a + 2 }");
		Assert::AreEqual(3, build(directory, L""));
		Assert::IsTrue(std::set<std::wstring>{ L"f.y" } == changed_);

		// 型の変更。呼び出しているソースも作り直す
		directory.write(L"f.y", "package p; internal func f(a: int64): int64 { a + 3 }");
		Assert::AreEqual(4, build(directory, L""));
		Assert::IsTrue(std::set<std::wstring>{ L"main.y", L"f.y" } == changed_);

		// オプションの変更。結果が変わるソースだけを作り直す
		directory.write(L"other.y", "package p; internal func other() { var a = 5; }");
		build(directory, L"");
		Assert::AreEqual(4, build(directory, L"--int-type=int64"));
		Assert::IsTrue(std::set<std::wstring>{ L"other.y" } == changed_ || std::set<std::wstring>{ L"other.y", L"main.y" } == changed_);

		// 中間フォルダを削除した場合は、すべて作り直す
		std::filesystem::remove_all(directory.path() / L"obj");
		previous_.clear();
		Assert::AreEqual(4, build(directory, L""));
		Assert::AreEqual(size_t{ 4 }, changed_.size());
	}

	/// <summary>-O2 では全体を 1 つにまとめ、変更がない場合だけ再利用すること。</summary>
	TEST_METHOD(RebuildOptimized)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y", "package p; public func entrypoint(): int32 { f() }");
		directory.write(L"f.y", "package p; internal func f(): int32 { 1 }");
		directory.write(L"other.y", "package p;");
		Assert::AreEqual(1, build(directory, L"-O2"));
		Assert::IsTrue(std::set<std::wstring>{ L"$program" } == changed_);
		Assert::AreEqual(1, build(directory, L"-O2"));
		Assert::IsTrue(changed_.empty());
		directory.write(L"f.y", "package p; internal func f(): int32 { 2 }");
		Assert::AreEqual(2, build(directory, L"-O2"));
		Assert::IsTrue(std::set<std::wstring>{ L"$program" } == changed_);
	}

	/// <summary>--obj-dir の場所を使い、使わなくなったオブジェクトファイルだけを削除すること。</summary>
	TEST_METHOD(ObjectDirectory)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		const std::wstring old = directory.write(L"tmp\\old.y.0123456789abcdef0123456789abcdef.obj", "x");
		const std::wstring unfinished = directory.write(L"tmp\\old.y.0123456789abcdef0123456789abcdef.obj.tmp", "x");
		const std::vector<std::wstring> others = { directory.write(L"tmp\\mine.obj", "x"), directory.write(L"tmp\\a.y", "x"),
			directory.write(L"tmp\\old.y.ABCDEF0123456789abcdef0123456789.obj", "x"), directory.write(L"tmp\\sub\\old.y.0123456789abcdef0123456789abcdef.obj", "x") };
		compile(L"a.y --obj-dir=tmp", directory);
		Assert::IsFalse(std::filesystem::exists(directory.path() / L"obj"));
		Assert::IsFalse(std::filesystem::exists(old) || std::filesystem::exists(unfinished));
		for (const std::wstring& path : others) Assert::IsTrue(std::filesystem::exists(path), path.c_str());

		// 出力先と同じ場所でもよい
		compile(L"a.y --obj-dir=.", directory);
		Assert::AreEqual(7, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
	}

	/// <summary>別の yc が使っている中間フォルダは使わないこと。</summary>
	TEST_METHOD(ObjectDirectoryInUse)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", simpleProgram);
		std::filesystem::create_directories(directory.path() / L"tmp");
		const LockedFile lock(directory.path() / L"tmp" / L"yc.lock");
		assertFailure(3, L"a.y --obj-dir=tmp", directory);
		compile(L"a.y", directory);
	}

private:
	/// <summary>main.y・f.y・other.y から app.exe を作って実行し、作り直したオブジェクトファイルを changed_ に記録する。</summary>
	/// <returns>app.exe の終了コード。</returns>
	int build(const TemporaryDirectory& directory, const std::wstring& options)
	{
		compile(options + L" -o app.exe main.y f.y other.y", directory);
		const auto current = objects(directory.path() / L"obj" / L"app.exe");
		changed_.clear();
		std::set<std::wstring> names;
		for (const auto& [name, time] : current) {
			const std::wstring source = name.substr(0, name.size() - 37); // 「.」とハッシュ値と「.obj」を除く
			Assert::IsTrue(names.insert(source).second, L"古いオブジェクトファイルが残っている");
			const auto previous = previous_.find(name);
			if (previous == previous_.end() || previous->second != time) changed_.insert(source);
		}
		previous_ = current;
		return runProcess(directory.path() / L"app.exe", L"", directory).exitCode;
	}

	std::map<std::wstring, std::filesystem::file_time_type> previous_;
	std::set<std::wstring> changed_;
};

} // namespace yc_tests
