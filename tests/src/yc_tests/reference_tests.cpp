// reference_tests.cpp : 参照する DLL（-r）のテスト
#include "pch.h"

#include <map>

#include <CppUnitTest.h>

#include "source_files.h"
#include "test_support.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

// 2 つの値を加える関数を持つ DLL
constexpr std::string_view mathSource = "package example.math; public func add(a: int32, b: int32): int32 { a + b } internal func hidden(): int32 { 0 }";

// 上の DLL を使い、戻り値が 7 のプログラム
constexpr std::string_view mainSource = "package app; using example.math; public func entrypoint(): int32 { add(3, 4) }";

/// <summary>コンパイルし、何も表示せずに成功することを確認する。</summary>
void compile(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	Assert::AreEqual(std::string(), result.error);
	Assert::AreEqual(0, result.exitCode);
}

/// <summary>コンパイルが失敗し、指定した文字列を含む 1 つのメッセージを表示することを確認する。</summary>
void assertFailure(int exitCode, std::string_view message, const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	const std::wstring description = arguments + L"\n" + std::filesystem::path(reinterpret_cast<const char8_t*>(result.error.c_str())).wstring();
	Assert::IsTrue(result.error.starts_with("yc: error: ") && result.error.find(message) != std::string::npos, description.c_str());
	Assert::AreEqual(exitCode, result.exitCode, description.c_str());
}

/// <summary>EXE を実行し、終了コードを返す。</summary>
int run(const std::wstring& name, const TemporaryDirectory& directory)
{
	return runProcess(directory.path() / name, L"", directory).exitCode;
}

/// <summary>ファイルの内容を返す。</summary>
std::string read(const std::wstring& name, const TemporaryDirectory& directory)
{
	return yc::readSourceFile((directory.path() / name).wstring());
}

/// <summary>中間フォルダにある、オブジェクトファイルの名前と更新日時を返す。</summary>
std::map<std::wstring, std::filesystem::file_time_type> objects(const std::filesystem::path& directory)
{
	std::map<std::wstring, std::filesystem::file_time_type> result;
	for (const auto& item : std::filesystem::directory_iterator(directory)) {
		if (item.path().extension() == L".obj") result.emplace(item.path().filename().wstring(), item.last_write_time());
	}
	return result;
}

} // namespace

/// <summary>DLL の参照のテスト。</summary>
TEST_CLASS(ReferenceTests)
{
public:
	/// <summary>すべてのプリミティブ型の引数と戻り値を、DLL との間で受け渡せること。</summary>
	TEST_METHOD(AllTypes)
	{
		const std::pair<std::string, std::string> values[] = {
			{ "int8", "-5i8" }, { "int16", "-300i16" }, { "int32", "-70000" }, { "int64", "-5000000000i64" },
			{ "uint8", "250u8" }, { "uint16", "65000u16" }, { "uint32", "4000000000u32" }, { "uint64", "18000000000000000000u64" },
			{ "float", "1.5f32" }, { "double", "-2.25" }, { "bool", "true" },
			{ "char8", "cast<char8>(65)" }, { "char16", "cast<char16>(12354)" }, { "char32", "cast<char32>(128512)" },
			{ "string8", "\"あ\\0い\"u8" }, { "string16", "\"あ\\0い\"u16" }, { "string32", "\"あ\\0い\"u32" },
			{ "handle", "cast<handle>(5000000000i64)" },
		};
		std::string library = "package lib;\npublic func nothing() { }\n";
		std::string all;
		std::string arguments;
		std::string main = "package app;\npublic func entrypoint(): int32 {\n	lib.nothing();\n";
		int index = 0;
		for (const auto& [type, value] : values) {
			++index;
			library += "public func echo_" + type + "(value: " + type + "): " + type + " { value }\n";
			main += "	if (lib.echo_" + type + "(" + value + ") != " + value + ") { return " + std::to_string(index) + "; }\n";
			all += (all.empty() ? "" : ", ") + ("a" + std::to_string(index)) + ": " + type;
			arguments += (arguments.empty() ? "" : ", ") + value;
		}
		// 引数の数が多く、スタックで渡すものを含む場合
		library += "public func all(" + all + "): bool { a1 == -5i8 && a10 == -2.25 && a11 && a17 == \"あ\\0い\"u32 && a18 == cast<handle>(5000000000i64) }\n";
		main += "	if (!lib.all(" + arguments + ")) { return 100; }\n	0\n}\n";

		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", library);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll lib.y", directory);
			compile(option + L"-r lib.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory));
		}
	}

	/// <summary>DLL を参照する DLL を使えること。間接的に参照する DLL の指定は不要なこと。</summary>
	TEST_METHOD(ReferenceChain)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"math.y", mathSource);
			directory.write(L"middle.y", "package example.math; public func twice(a: int32): int32 { add(a, a) }");
			directory.write(L"main.y", "package app; using example.math; public func entrypoint(): int32 { twice(21) }");
			compile(option + L"--target=dll math.y", directory);
			compile(option + L"--target=dll -r math.dll middle.y", directory);
			compile(option + L"-r middle.dll main.y", directory);
			Assert::AreEqual(42, run(L"main.exe", directory));

			directory.write(L"direct.y", mainSource);
			Assert::AreEqual(1, runCompiler(L"--check -r middle.dll direct.y", directory).exitCode);
			compile(option + L"-r middle.dll -r math.dll direct.y", directory);
			Assert::AreEqual(7, run(L"direct.exe", directory));
		}
	}

	/// <summary>エイリアスのオプションが DLL と違っていても、DLL の実際の型を使うこと。</summary>
	TEST_METHOD(DifferentAliases)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package lib; public func f(a: int, b: char, c: string): int { if (c == \"xyz\" && b == cast<char8>(65)) a else 0i64 }");
		directory.write(L"main.y", "package app; public func entrypoint(): int32 { cast<int32>(lib.f(9, cast<char8>(65), \"xyz\"u8)) }");
		compile(L"--target=dll --int-type=int64 --char-type=char8 --string-type=string8 lib.y", directory);
		compile(L"-r lib.dll main.y", directory);
		Assert::AreEqual(9, run(L"main.exe", directory));
	}

	/// <summary>名前の誤りをコンパイルエラーとして表示し、--check でも調べること。</summary>
	TEST_METHOD(CompileErrors)
	{
		const TemporaryDirectory directory;
		directory.write(L"math.y", mathSource);
		directory.write(L"hidden.y", "package app; public func entrypoint(): int32 { example.math.hidden() }");
		directory.write(L"same.y", "package example.math; public func add() { }");
		compile(L"--target=dll math.y", directory);
		for (const std::wstring option : { L"", L"--check " }) {
			ProcessResult result = runCompiler(option + L"-r math.dll hidden.y", directory);
			Assert::AreEqual(1, result.exitCode);
			Assert::IsTrue(result.error.starts_with("hidden.y(1,48): error Y00030009: "));
			result = runCompiler(option + L"--target=dll -r math.dll same.y", directory);
			Assert::AreEqual(1, result.exitCode);
			Assert::IsTrue(result.error.starts_with("same.y(1,35): error Y00030005: ") && result.error.find("math.dll") != std::string::npos);
		}
		directory.write(L"main.y", mainSource);
		compile(L"--check -r math.dll main.y", directory);
		Assert::IsFalse(std::filesystem::exists(directory.path() / L"main.exe"));
	}

	/// <summary>同じ DLL は、パスの書き方が違っていても、import と両方で指定しても使えること。</summary>
	TEST_METHOD(SameLibrary)
	{
		const TemporaryDirectory directory;
		directory.write(L"math.y", mathSource);
		directory.write(L"main.y", "package app; import \"MATH.DLL\" { internal func plus(a: int32, b: int32): int32 as \"example.math.add\"; }"
			" public func entrypoint(): int32 { plus(1, 2) * example.math.add(3, 4) }");
		compile(L"--target=dll -o \"my lib.v1.ylib\" math.y", directory);
		compile(L"--target=dll math.y", directory);
		compile(L"-r math.dll -r .\\Math.dll -r \"" + (directory.path() / L"MATH.dll").wstring() + L"\" main.y", directory);
		Assert::AreEqual(21, run(L"main.exe", directory));

		// 空白があり、拡張子が .dll でない名前
		directory.write(L"other.y", mainSource);
		compile(L"-r \"my lib.v1.ylib\" other.y", directory);
		Assert::AreEqual(7, run(L"other.exe", directory));
	}

	/// <summary>関数を使わなかった DLL は、実行時に不要なこと。</summary>
	TEST_METHOD(UnusedLibrary)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"math.y", mathSource);
			directory.write(L"main.y", "package app; public func entrypoint(): int32 { 5 }");
			compile(L"--target=dll math.y", directory);
			compile(option + L"-r math.dll main.y", directory);
			std::filesystem::remove(directory.path() / L"math.dll");
			Assert::AreEqual(5, run(L"main.exe", directory));
			Assert::IsTrue(read(L"main.exe", directory).find("math.dll") == std::string::npos);
		}
	}

	/// <summary>DLL の entrypoint は、EXE の entrypoint にならないこと。</summary>
	TEST_METHOD(LibraryEntrypoint)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package p; public func entrypoint(): int32 { 1 } public func f(): int32 { 6 }");
		directory.write(L"none.y", "package p;");
		directory.write(L"main.y", "package p; public func entrypoint(): int32 { f() }");
		compile(L"--target=dll lib.y", directory);
		const ProcessResult result = runCompiler(L"-r lib.dll none.y", directory);
		Assert::AreEqual(1, result.exitCode);
		Assert::IsTrue(result.error.find("Y00030002") != std::string::npos);
		compile(L"-r lib.dll main.y", directory);
		Assert::AreEqual(6, run(L"main.exe", directory));
	}

	/// <summary>DLL の関数の型が変わった場合に、それを呼び出すソースだけを作り直すこと。</summary>
	TEST_METHOD(Incremental)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package lib; public func f(a: int32): int32 { a } public func g(): int32 { 1 }");
		directory.write(L"main.y", "package app; public func entrypoint(): int32 { cast<int32>(lib.f(3)) + other() }");
		directory.write(L"other.y", "package app; internal func other(): int32 { lib.g() }");
		const std::wstring build = L"-r lib.dll main.y other.y";
		compile(L"--target=dll lib.y", directory);
		compile(build, directory);
		Assert::AreEqual(4, run(L"main.exe", directory));
		const auto before = objects(directory.path() / L"obj" / L"main.exe");

		// 本体だけの変更では、EXE を作り直さなくても新しい DLL を使える
		directory.write(L"lib.y", "package lib; public func f(a: int32): int32 { a * 2 } public func g(): int32 { 1 }");
		compile(L"--target=dll lib.y", directory);
		Assert::AreEqual(7, run(L"main.exe", directory));
		compile(build, directory);
		Assert::IsTrue(before == objects(directory.path() / L"obj" / L"main.exe"));

		directory.write(L"lib.y", "package lib; public func f(a: int64): int64 { a * 3i64 } public func g(): int32 { 1 }");
		compile(L"--target=dll lib.y", directory);
		compile(build, directory);
		Assert::AreEqual(10, run(L"main.exe", directory));
		const auto after = objects(directory.path() / L"obj" / L"main.exe");
		Assert::AreEqual(before.size(), after.size());
		for (const auto& [name, time] : after) {
			const auto found = before.find(name);
			Assert::AreEqual(name.starts_with(L"main.y."), found == before.end() || found->second != time, name.c_str());
		}
	}

	/// <summary>DLL の指定の誤り。失敗した場合は、前回の出力を残すこと。</summary>
	TEST_METHOD(InvalidReferences)
	{
		const TemporaryDirectory directory;
		directory.write(L"math.y", mathSource);
		directory.write(L"main.y", mainSource);
		compile(L"--target=dll math.y", directory);
		compile(L"-r math.dll main.y", directory);
		const std::string library = read(L"math.dll", directory);

		directory.write(L"text.dll", "text");
		directory.write(L"empty.dll", "");
		directory.write(L"計算.dll", library);
		directory.write(L"noextension", library);
		directory.write(L"sub\\MATH.dll", library);
		std::filesystem::create_directories(directory.path() / L"directory.dll");
		wchar_t system[MAX_PATH];
		wchar_t system32Bit[MAX_PATH];
		Assert::AreNotEqual(0u, GetSystemDirectoryW(system, MAX_PATH));
		Assert::AreNotEqual(0u, GetSystemWow64DirectoryW(system32Bit, MAX_PATH));

		assertFailure(2, "x64 の DLL ではありません", L"-r text.dll main.y", directory);
		assertFailure(2, "x64 の DLL ではありません", L"-r empty.dll main.y", directory);
		assertFailure(2, "x64 の DLL ではありません", L"-r main.exe main.y -o other.exe", directory);
		assertFailure(2, "x64 の DLL ではありません", L"-r \"" + std::wstring(system32Bit) + L"\\version.dll\" main.y", directory);
		assertFailure(2, "メタデータがありません", L"-r \"" + std::wstring(system) + L"\\version.dll\" main.y", directory);
		assertFailure(2, "ASCII", L"-r 計算.dll main.y", directory);
		assertFailure(2, "拡張子", L"-r noextension main.y", directory);
		assertFailure(2, "既に指定", L"-r math.dll -r sub\\MATH.dll main.y", directory);
		assertFailure(3, "を開けません", L"-r missing.dll main.y", directory);
		assertFailure(3, "を開けません", L"-r directory.dll main.y", directory);
		Assert::AreEqual(7, run(L"main.exe", directory));

		// 出力ファイルとの衝突
		assertFailure(2, "参照する DLL 'math.dll' と同じ", L"--target=dll -r math.dll main.y -o MATH.dll", directory);
		assertFailure(2, "参照する DLL 'math.dll' と同じ", L"--target=dll -r math.dll main.y -o out\\math.dll", directory);
		Assert::IsTrue(library == read(L"math.dll", directory));
		directory.write(L"lib.pdb", library);
		assertFailure(2, "参照する DLL 'lib.pdb' と同じ", L"-g -r lib.pdb main.y -o lib.exe", directory);
		Assert::IsTrue(library == read(L"lib.pdb", directory));
		// 出力しない場合は調べない
		compile(L"--check --target=dll -r math.dll main.y -o math.dll", directory);
	}

	/// <summary>DLL の構造体と列挙を、EXE と別の DLL から使えること。</summary>
	TEST_METHOD(Types)
	{
		constexpr std::string_view shapes = "package shapes;\n"
			"public enum Kind { None, Circle = 3, Square }\n"
			"public struct Point { x: int32; y: int32; tag: int8; }\n"
			"public struct Shape: Point { kind: Kind; center: Point; name: string16; }\n"
			"internal struct Hidden { a: int8; }\n"
			"internal func hide(h: Hidden): Hidden { h }\n"
			"public func make(kind: Kind, p: Point): Shape { { x = 1, kind = kind, center = p, name = \"shape\" } }\n"
			"public func sum(p: Point): int32 { p.x + p.y }\n";
		constexpr std::string_view middle = "package middle; using shapes;\n"
			"public struct Pair { left: Shape; right: Shape; small: int8; }\n"
			"public func pair(): Pair { { left = make(Kind.Circle, { x = 10, y = 20 }), right = make(Kind.Square, { y = 5 }), small = 9i8 } }\n"
			"public func size(): int64 { sizeof(Pair) }\n";
		constexpr std::string_view main = "package app; using shapes; using middle;\n"
			"public struct Big: Pair { extra: Kind; }\n"
			"public func entrypoint(): int32 {\n"
			"	var p: Pair = pair();\n"
			"	if (p.left.center.x != 10 || sum(p.left.center) != 30 || p.right.center.y != 5 || p.small != 9i8) { return 1; }\n"
			"	if (p.left.kind != Kind.Circle || p.right.kind != shapes.Kind.Square || cast<int32>(p.right.kind) != 4) { return 2; }\n"
			"	if (p.left.name != \"shape\" || p.left.x != 1 || p.left.y != 0) { return 3; }\n"
			"	if (sizeof(Shape) != 40i64 || sizeof(Pair) != 88i64 || size() != sizeof(Pair) || sizeof(Big) != 96i64) { return 4; }\n"
			"	p.right.center = { x = 7, y = p.right.center.y };\n"
			"	const b: Big = { left = p.right, extra = Kind.Circle };\n"
			"	sum(b.left.center)\n"
			"}\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"shapes.y", shapes);
			directory.write(L"middle.y", middle);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll shapes.y", directory);
			compile(option + L"--target=dll -r shapes.dll middle.y", directory);
			// 指定の順序によらない
			compile(option + L"-r middle.dll -r shapes.dll main.y", directory);
			Assert::AreEqual(12, run(L"main.exe", directory));
			compile(option + L"-r shapes.dll -r middle.dll main.y", directory);
			Assert::AreEqual(12, run(L"main.exe", directory));

			// 型を持つ DLL が無い場合は、その型を使う定義だけが使えない
			directory.write(L"missing.y", "package app;\npublic func entrypoint(): int32 { cast<int32>(middle.size()) }");
			compile(option + L"-r middle.dll missing.y", directory);
			Assert::AreEqual(88, run(L"missing.exe", directory));
			directory.write(L"missing.y", "package app;\npublic func entrypoint(): int32 { middle.pair(); 0 }");
			const ProcessResult result = runCompiler(L"-r middle.dll missing.y", directory);
			Assert::AreEqual(1, result.exitCode);
			Assert::IsTrue(result.error.find("Y0003005c") != std::string::npos && result.error.find("shapes.dll") != std::string::npos);
		}
	}

	/// <summary>メタデータが壊れている、または対応していないバージョンの DLL。</summary>
	TEST_METHOD(BrokenMetadata)
	{
		const TemporaryDirectory directory;
		directory.write(L"math.y", mathSource);
		directory.write(L"main.y", mainSource);
		compile(L"--target=dll math.y", directory);
		const std::string library = read(L"math.dll", directory);
		const size_t position = library.find("YLANGMD1");
		Assert::IsTrue(position != std::string::npos);

		std::string content = library;
		content[position + 8] = 3; // majorVersion
		directory.write(L"version.dll", content);
		assertFailure(3, "対応していません", L"-r version.dll main.y", directory);
		content = library;
		content[position + 12] ^= 1; // totalLength
		directory.write(L"broken.dll", content);
		assertFailure(3, "壊れています", L"-r broken.dll main.y", directory);

		// どこで切れていても、異常終了せずに失敗すること
		for (size_t length = 0; length < library.size(); length += 256) {
			directory.write(L"cut.dll", std::string_view(library).substr(0, length));
			const ProcessResult result = runCompiler(L"--check -r cut.dll main.y", directory);
			Assert::IsTrue(result.exitCode == 0 || (result.error.starts_with("yc: error: ") && (result.exitCode == 2 || result.exitCode == 3)),
				std::to_wstring(length).c_str());
		}
	}
};

} // namespace yc_tests
