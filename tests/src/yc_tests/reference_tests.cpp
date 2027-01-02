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

	/// <summary>DLL の関数ポインタ型を使えること。DLL の関数も指せること。</summary>
	TEST_METHOD(FunctionPointers)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"types.y", "package types; public struct Pair { a: int32; b: int32; } public struct Table { op: OP?; }\n"
				"public OP: func(p: Pair, n: int64): int32;\n"
				"public func first(p: Pair, n: int64): int32 { p.a + cast<int32>(n) }\n");
			directory.write(L"lib.y", "package lib; using types;\n"
				"public func apply(op: OP, p: Pair): int32 { op(p, 1i64) }\n"
				"public func find(exists: bool): OP? { if (exists) addressof(second) else null }\n"
				"internal func second(p: Pair, n: int64): int32 { p.b * cast<int32>(n) }\n"
				"public class Holder { public static prop last: OP? = null; public prop op: OP; public Holder(op: OP) { this.op = op; last = op; } public method run(p: Pair): int32 { op(p, 2i64) } }\n");
			directory.write(L"main.y", "package app; using types; using lib;\n"
				"internal func mine(p: Pair, n: int64): int32 { p.a * 100 + p.b * 10 + cast<int32>(n) }\n"
				"public func entrypoint(): int32 {\n"
				"	const p: Pair = { a = 3, b = 4 };\n"
				"	if (apply(addressof(mine), p) != 341) { return 1; }\n"
				"	if (apply(addressof(first), p) != 4) { return 2; }\n"
				"	const s = find(true); if (s is null || s(p, 5i64) != 20 || find(false) is not null) { return 3; }\n"
				"	const $h: Holder = new(s); if (h.run(p) != 8 || h.op != s || Holder.last != s) { return 4; }\n"
				"	const t: Table = { op = addressof(mine) }; const o = t.op; if (o is null || o(p, 9i64) != 349) { return 5; }\n"
				"	0\n}\n");
			compile(option + L"--target=dll types.y", directory);
			compile(option + L"--target=dll -r types.dll lib.y", directory);
			compile(option + L"-r lib.dll -r types.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
			// 型を宣言した DLL を指定していない場合
			directory.write(L"missing.y", "package app; public func entrypoint(): int32 { const s = lib.find(true); 0 }");
			const ProcessResult missing = runCompiler(L"--check -r lib.dll missing.y", directory);
			Assert::AreEqual(1, missing.exitCode);
			Assert::IsTrue(missing.error.find("types.dll") != std::string::npos);
		}
	}

	/// <summary>文字列の所有権を、DLL との間で移せること。</summary>
	TEST_METHOD(Strings)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", "package lib; using system;\n"
				"public class Name { public prop $text: string; public static prop $last: string = null; public Name($t: string) { text = $t; } public method $join(s: string): string { text + s } }\n"
				"public class Failure: ArgumentException { public Failure(s: string): base(s + \"!\") { } }\n"
				"public func $make(s: string): string { new(s) }\n"
				"public func drop($s: string): int64 { s.length }\n"
				"public func $list(): array<$string> { [\"a\" + \"b\", null] }\n"
				"public func fail(s: string) { throw<Failure> new(s + \"?\"); }\n");
			directory.write(L"main.y", "package app; using lib; using system;\n"
				"internal class Mine: Failure { public Mine(): base(\"m\" + \"n\") { } }\n"
				"public func entrypoint(): int32 {\n"
				"	const $n: Name = new($make(\"x\")); n.text += \"y\"; const $j: string = n.$join(\"z\"); if (j != \"xyz\" || drop(j + \"w\") != 4i64 || drop($j) != 3i64) { return 1; }\n"
				"	const $a: array<$string> = $list(); a[1] = a[0] + \"c\"; if (a[0] != \"ab\" || a[1] != \"abc\") { return 2; }\n"
				"	Name.last = \"p\" + \"q\"; Name.last += \"r\"; if (Name.last != \"pqr\") { return 3; } Name.last = null;\n"
				"	try { fail(\"e\" + \"f\"); } catch (e: ArgumentException) { if (e.message != \"ef?!\") { return 4; } }\n"
				"	try { throw<Mine> new(); } catch (e: Failure) { if (e.message != \"mn!\") { return 5; } }\n"
				"	0\n}\n");
			compile(option + L"--target=dll lib.y", directory);
			compile(option + L"-r lib.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
		}
	}

	/// <summary>標準ライブラリの例外が、DLL との間でも同じクラスになることと、標準ライブラリを公開しないこと。</summary>
	TEST_METHOD(StandardLibrary)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", "package lib; using system.io; using system.text;\n"
				"public class Missing: IoException { public Missing(): base(\"m\"u16) { } }\n"
				"public func parse(s: string16): int32 { Utf16.toInt32(s) }\n"
				"public func fail(kind: int32) { if (kind == 0) { throw<IoException> new(\"i\"u16); } throw<Missing> new(); }\n"
				"public func messageOf(e: IoException): string16 { e.message }\n"
				"public func $make(): FormatException { new(\"made\"u16) }\n");
			directory.write(L"main.y", "package app; using lib; using system.io; using system.text;\n"
				"internal class Mine: Missing { public Mine() { } }\n"
				"public func entrypoint(): int32 {\n"
				"	try { parse(\"x\"); return 1; } catch (e: FormatException) { }\n"
				"	try { fail(0); return 2; } catch (e: IoException) { if (messageOf(e) != \"i\") { return 3; } }\n"
				"	try { fail(1); return 4; } catch (e: IoException) { if (e.message != \"m\") { return 5; } }\n"
				"	try { throw<Mine> new(); } catch (e: IoException) { if (messageOf(e) != \"m\") { return 6; } }\n"
				"	const $made: FormatException = $make(); if (made.message != \"made\") { return 7; }\n"
				"	parse(\"0\")\n}\n");
			compile(option + L"--target=dll lib.y", directory);
			compile(option + L"-r lib.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
			Assert::IsTrue(read(L"lib.dll", directory).find("system.text.Utf16") == std::string::npos);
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

	/// <summary>作成したときと ABI ID の違う DLL を、Windows が読み込まないこと。EXE からも、別の DLL からも確かめる。</summary>
	TEST_METHOD(AbiIdAtRuntime)
	{
		const std::wstring first = L"--target=dll --id=11111111-2222-3333-4444-555555555555 ";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			const std::string library = "package lib; public class C { public static prop count: int32 = 5; public prop size: int32 = 7; } public func f(): int32 { 3 }";
			directory.write(L"lib.y", library);
			directory.write(L"more.y", library + " public func g(): int32 { 4 }");
			directory.write(L"middle.y", "package middle; public func twice(): int32 { lib.f() * 2 }");
			compile(option + first + L"lib.y", directory);
			compile(option + L"--target=dll -r lib.dll middle.y", directory);
			// 関数、静的プロパティ、クラスのどれか 1 つだけを使う場合と、DLL を通して使う場合
			const std::pair<std::wstring, std::string> programs[] = {
				{ L"function", "f()" }, { L"property", "C.count" }, { L"class", "const $c: C = new(); c.size" }, { L"chain", "middle.twice()" },
			};
			const int results[] = { 3, 5, 7, 6 };
			for (const auto& [name, body] : programs) {
				directory.write(name + L".y", "package app; using lib; public func entrypoint(): int32 { " + body + " }");
				compile(option + L"-r lib.dll -r middle.dll " + name + L".y", directory);
			}
			directory.write(L"unused.y", "package app; public func entrypoint(): int32 { 9 }");
			compile(option + L"-r lib.dll unused.y", directory);

			const auto check = [&](const wchar_t* description, bool isCompatible) {
				for (size_t i = 0; i < std::size(programs); ++i) {
					const int expected = isCompatible ? results[i] : static_cast<int>(0xC0000139); // STATUS_ENTRYPOINT_NOT_FOUND
					Assert::AreEqual(expected, run(programs[i].first + L".exe", directory), (option + description + L" " + programs[i].first).c_str());
				}
				// 実行中に読み込む場合
				const HMODULE module = LoadLibraryExW((directory.path() / L"middle.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
				const DWORD error = module ? ERROR_SUCCESS : GetLastError();
				if (module) FreeLibrary(module);
				Assert::AreEqual(static_cast<DWORD>(isCompatible ? ERROR_SUCCESS : ERROR_PROC_NOT_FOUND), error, (option + description).c_str());
			};
			check(L"same", true);
			compile(option + first + L"more.y -o lib.dll", directory);
			check(L"added", true);
			compile(option + L"--target=dll --id=11111111-2222-3333-4444-555555555556 lib.y", directory);
			check(L"different", false);
			compile(option + L"--target=dll lib.y", directory);
			check(L"none", false);
			// 使わない DLL は、照合も読み込みもしない
			std::filesystem::remove(directory.path() / L"lib.dll");
			Assert::AreEqual(9, run(L"unused.exe", directory));
		}
	}

	/// <summary>DLL の ABI ID が変わった場合に、それを使うソースだけを作り直すこと。</summary>
	TEST_METHOD(AbiIdIncremental)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package lib; public func f(): int32 { 3 }");
		directory.write(L"main.y", "package app; public func entrypoint(): int32 { lib.f() + other() }");
		directory.write(L"other.y", "package app; internal func other(): int32 { 1 }");
		const std::wstring build = L"-r lib.dll main.y other.y";
		compile(L"--target=dll --id=11111111-2222-3333-4444-555555555555 lib.y", directory);
		compile(build, directory);
		const auto before = objects(directory.path() / L"obj" / L"main.exe");
		compile(L"--target=dll --id=11111111-2222-3333-4444-555555555556 lib.y", directory);
		compile(build, directory);
		Assert::AreEqual(4, run(L"main.exe", directory));
		const auto after = objects(directory.path() / L"obj" / L"main.exe");
		Assert::AreEqual(before.size(), after.size());
		for (const auto& [name, time] : after) {
			const auto found = before.find(name);
			Assert::AreEqual(name.starts_with(L"main.y."), found == before.end() || found->second != time, name.c_str());
		}
	}

	/// <summary>一緒に使えない ABI ID の DLL を指定した場合は、コンパイルに失敗すること。</summary>
	TEST_METHOD(AbiIdMismatch)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package lib; public func f(): int32 { 3 }");
		directory.write(L"a.y", "package a; public func f(): int32 { lib.f() }");
		directory.write(L"b.y", "package b; public func f(): int32 { lib.f() }");
		directory.write(L"main.y", "package app; public func entrypoint(): int32 { 0 }");
		const std::string first = "11111111-2222-3333-4444-555555555555";
		const std::string second = "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee";
		const auto library = [&](const std::string& id) { compile(L"--target=dll " + (id.empty() ? L"" : L"--id=" + std::wstring(id.begin(), id.end()) + L" ") + L"lib.y", directory); };
		library(first);
		compile(L"--target=dll -r lib.dll a.y", directory);
		library(second);
		compile(L"--target=dll -r lib.dll b.y", directory);
		// 指定の順序によらず、同じ内容を表示する
		for (const std::wstring references : { L"-r lib.dll -r a.dll ", L"-r a.dll -r lib.dll ", L"--check -r a.dll -r lib.dll " }) {
			assertFailure(2, "'lib.dll' の ABI ID は " + second + " ですが、'a.dll' は ABI ID が " + first + " の 'lib.dll' を使って作られています", references + L"main.y", directory);
		}
		assertFailure(2, "'a.dll' は ABI ID が " + first + " の 'lib.dll' を使って作られていますが、'b.dll' は ABI ID が " + second + " の", L"-r a.dll -r b.dll main.y", directory);
		compile(L"-r lib.dll -r b.dll main.y", directory);
		compile(L"-r a.dll main.y", directory);
		library("");
		assertFailure(2, "'lib.dll' には ABI ID がありませんが、'a.dll' は", L"-r lib.dll -r a.dll main.y", directory);
		// ABI ID のない DLL を使って作ったものは、照合しない
		compile(L"--target=dll -r lib.dll a.y", directory);
		library(first);
		compile(L"-r lib.dll -r a.dll main.y", directory);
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

	/// <summary>DLL のクラスを、EXE と別の DLL から使えること。オブジェクトは、所有権がどこにあっても 1 回だけ破棄すること。</summary>
	TEST_METHOD(Classes)
	{
		constexpr std::string_view items = "package items;\n"
			"public enum Kind { None, Good = 3 }\n"
			"public struct Point { x: int32; y: int64; }\n"
			"internal struct Secret { a: int8; b: double; }\n"
			"public class Item {\n"
			"	private prop secret: Secret = { a = 7i8, b = 2.5 };\n"
			"	public readonly prop id: int32;\n"
			"	public prop center: Point;\n"
			"	public prop kind: Kind = Kind.Good;\n"
			"	public static prop live: int32 = 0;\n"
			"	public static prop kinds: Kind = Kind.Good;\n"
			"	public static readonly prop big: int64 = 5000000000i64;\n"
			"	public Item(id: int32) { this.id = id; center = { x = id }; ++live; }\n"
			"	public Item(center: Point, kind: Kind) { id = 0; this.center = center; this.kind = kind; ++live; }\n"
			"	private Item(hidden: int8) { id = 0; center = { x = 0 }; }\n"
			"	public ~Item() { --live; }\n"
			"	public prop where: Point { get { center } set { center = value; } }\n"
			"	public prop number: int32 { get { id } internal set { } }\n"
			"	public static prop count: int32 { get { live } set { live = value; } }\n"
			"	public method shift(p: Point): Point { center.x += p.x; center }\n"
			"	public method check(): bool { secret.a == 7i8 && secret.b == 2.5 }\n"
			"	public func twice(n: int32): int32 { helper(n) * 2 }\n"
			"	private func helper(n: int32): int32 { n }\n"
			"	public func $create(id: int32): Item { new(id) }\n"
			"}\n"
			"public class Plain { public prop $item: Item = new(9); }\n"
			"public func consume($item: Item): int32 { item.id }\n"
			"public func $make(id: int32): Item { new(id) }\n"
			"public func peek(item: Item): Item { item }\n";
		constexpr std::string_view middle = "package middle; using items;\n"
			"public class Box {\n"
			"	public prop $item: Item;\n"
			"	public Box($item: Item) { this.item = $item; }\n"
			"	public Box() { item = $make(100); }\n"
			"	public method borrow(): Item { item }\n"
			"}\n"
			"public func own(): int32 { 1 }\n";
		constexpr std::string_view main = "package app; using items; using middle;\n"
			"internal func test(): int32 {\n"
			"	const $a: Item = new(5);\n"
			"	if (a.id != 5 || !a.check() || a.center.x != 5 || a.kind != Kind.Good || a.number != 5) { return 1; }\n"
			"	a.center.y = 6i64; a.kind = Kind.None;\n"
			"	if (a.shift({ x = 2 }).x != 7 || a.where.y != 6i64 || a.kind != Kind.None) { return 2; }\n"
			"	a.where = { x = 30, y = 40i64 };\n"
			"	if (a.center.x != 30 || a.where.y != 40i64) { return 3; }\n"
			"	const $b: Item = new({ x = 1, y = 2i64 }, Kind.None);\n"
			"	if (Item.live != 2 || Item.count != 2 || items.Item.big != 5000000000i64 || Item.twice(21) != 42) { return 4; }\n"
			"	Item.live += 10; Item.count -= 10; Item.kinds = Kind.None;\n"
			"	if (Item.live != 2 || Item.kinds != Kind.None) { return 5; }\n"
			"	const $box: Box = new($a);\n"
			"	if (box.item.id != 5 || box.borrow().center.x != 30 || peek(box.item).id != 5) { return 6; }\n"
			"	box.item = Item.$create(8);\n"
			"	if (Item.live != 2 || box.item.id != 8 || consume(new(3)) != 3 || make(4).id != 4) { return 7; }\n"
			"	if (Item.live != 2) { return 10; }\n"
			"	const $other: Box = new(); const $plain: Plain = new();\n"
			"	if (Item.live != 4 || other.item.id != 100 || plain.item.id != 9) { return 8; }\n"
			"	0\n"
			"}\n"
			"public func entrypoint(): int32 { const result = test(); if (result == 0 && Item.live != 0) 9 else result }\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"items.y", items);
			directory.write(L"middle.y", middle);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll items.y", directory);
			compile(option + L"--target=dll -r items.dll middle.y", directory);
			compile(option + L"-r middle.dll -r items.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());

			// 型を持つ DLL が無い場合は、その型を使う定義だけが使えない
			directory.write(L"missing.y", "package app;\npublic func entrypoint(): int32 { middle.own() }");
			compile(option + L"-r middle.dll missing.y", directory);
			Assert::AreEqual(1, run(L"missing.exe", directory));
			directory.write(L"missing.y", "package app; using middle;\npublic func entrypoint(): int32 { const $b: Box = new(); b.borrow(); 0 }");
			const ProcessResult result = runCompiler(L"-r middle.dll missing.y", directory);
			Assert::AreEqual(1, result.exitCode);
			Assert::IsTrue(result.error.find("Y0003005c") != std::string::npos && result.error.find("items.dll") != std::string::npos);

			// 外から見えないメンバーは使えない
			for (const std::string body : { "const $a: Item = new(5i8);", "Item.helper(1);", "const $a: Item = new(1); a.number = 2;", "const $a: Item = new(1); a.secret;" }) {
				directory.write(L"hidden.y", "package app; using items;\npublic func entrypoint(): int32 { " + body + " 0 }");
				const ProcessResult hidden = runCompiler(L"--check -r items.dll hidden.y", directory);
				Assert::AreEqual(1, hidden.exitCode, std::wstring(body.begin(), body.end()).c_str());
				Assert::IsTrue(hidden.error.find("Y00030009") != std::string::npos, std::wstring(body.begin(), body.end()).c_str());
			}
		}
	}

	/// <summary>EXE、DLL、別の DLL の 3 つにまたがる継承。</summary>
	TEST_METHOD(Inheritance)
	{
		constexpr std::string_view base = "package base;\n"
			"public class Part { public ~Part() { Trace.add(1); } }\n"
			"public class Trace { public static prop order: int32 = 0; public func add(n: int32) { order = order * 10 + n; } }\n"
			"public class Base {\n"
			"	private prop $hidden: Part = new();\n"
			"	protected prop number: int32;\n"
			"	public readonly prop fixed: int8;\n"
			"	protected static prop shared: int32 = 3;\n"
			"	protected Base(n: int32, $part: Part) { number = n; fixed = 4i8; }\n"
			"	public ~Base() { Trace.add(2); }\n"
			"	public method read(): int32 { number }\n"
			"	instance method twice(): int32 { number * 2 }\n"
			"	publicted prop level: int32 { get { number } set { number = value; } }\n"
			"}\n"
			"public class Empty { }\n"
			"public func readBase(b: Base): int32 { b.read() }\n"
			"public func drop($b: Base) { }\n";
		constexpr std::string_view middle = "package middle; using base;\n"
			"public class Middle: Base {\n"
			"	public prop $own: Part = new();\n"
			"	public Middle(n: int32): base(n + 1, new()) { }\n"
			"	public ~Middle() { Trace.add(3); }\n"
			"	public method sum(): int32 { number + this.twice() + shared }\n"
			"}\n"
			"public class Bare: Empty { }\n"
			"public func own(): int32 { 1 }\n";
		constexpr std::string_view main = "package app; using base; using middle;\n"
			"internal class Leaf: Middle {\n"
			"	public prop last: int32 = 9;\n"
			"	public Leaf(): base(10) { level += 1; }\n"
			"	public ~Leaf() { Trace.add(4); }\n"
			"	public method all(): int32 { sum() + level + last + read() }\n"
			"}\n"
			"internal class Direct: Empty { public prop x: int32 = 7; }\n"
			"internal func $make(): Base { const $l: Leaf = new(); $l }\n"
			"public func entrypoint(): int32 {\n"
			"	if (true) { const $l: Leaf = new(); Trace.order = 0; if (l.all() != 12 + 24 + 3 + 12 + 9 + 12 || readBase(l) != 12 || l.fixed != 4i8) { return 1; } }\n"
			"	if (Trace.order != 43121) { return 2; }\n"
			"	if (true) { const $b: Base = $make(); Trace.order = 0; if (b.read() != 12) { return 3; } drop($b); if (Trace.order != 43121) { return 4; } }\n"
			"	if (true) { const $m: Middle = new(1); Trace.order = 0; if (m.sum() != 9) { return 5; } }\n"
			"	if (Trace.order != 3121) { return 6; }\n"
			"	const $bare: Bare = new(); const $direct: Direct = new(); const e: Empty = direct;\n"
			"	if (direct.x != 7) { return 7; }\n"
			"	0\n"
			"}\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"base.y", base);
			directory.write(L"middle.y", middle);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll base.y", directory);
			compile(option + L"--target=dll -r base.dll middle.y", directory);
			compile(option + L"-r middle.dll -r base.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());

			// 継承元のある DLL を参照していない場合は、継承したクラスだけが使えない
			directory.write(L"missing.y", "package app; using middle;\npublic func entrypoint(): int32 { own() }");
			compile(option + L"-r middle.dll missing.y", directory);
			Assert::AreEqual(1, run(L"missing.exe", directory));
			directory.write(L"missing.y", "package app; using middle;\npublic func entrypoint(): int32 { const $b: Bare = new(); 0 }");
			const ProcessResult result = runCompiler(L"-r middle.dll missing.y", directory);
			Assert::AreEqual(1, result.exitCode);
			Assert::IsTrue(result.error.find("Y0003005c") != std::string::npos && result.error.find("base.dll") != std::string::npos);
		}
	}

	/// <summary>EXE と 2 つの DLL にまたがる、インタフェースの実装とオーバーライド。</summary>
	TEST_METHOD(Interfaces)
	{
		constexpr std::string_view base = "package base;\n"
			"public class Trace { public static prop order: int32 = 0; public func add(n: int32) { order = order * 10 + n; } }\n"
			"public struct Big { a: int64; b: int64; c: int64; }\n"
			"public interface Named { prop name: string { get; } }\n"
			"public interface Shape: Named { method area(b: Big): Big; internal method secret(): int32; prop size: int32; prop count: int32 { get; } }\n"
			"public interface Hidden { internal method hidden(): int32; internal prop level: int32; }\n"
			"public class Core { internal method hidden(): int32 { 5 } internal prop level: int32 = 6; public ~Core() { Trace.add(9); } }\n"
			"public class Face: Core, Hidden { }\n"
			"public class Square: Shape {\n"
			"	private prop filler: int8 = 1i8;\n"
			"	public prop size: int32 = 3;\n"
			"	public prop name: string { get { \"square\" } }\n"
			"	public method area(b: Big): Big { { a = b.c, b = cast<int64>(size) } }\n"
			"	internal method secret(): int32 { 40 }\n"
			"	public prop count: int32 { get { 1 } private set { } }\n"
			"	public ~Square() { Trace.add(size); }\n"
			"}\n"
			"public class Plain { public prop size: int32 = 11; public prop big: Big = { b = 2i64 }; public method twice(n: int32): int32 { size * n } public prop half: int32 { get { size / 2 } private set { } } }\n"
			"public func measure(s: Shape): int32 { cast<int32>(s.area({ c = 100i64 }).a) + cast<int32>(s.area({ c = 0i64 }).b) + s.secret() + s.size }\n"
			"public func readHidden(h: Hidden): int32 { h.level += 1; h.hidden() * 10 + h.level }\n"
			"public func $makeShape(): Shape { const $s: Square = new(); $s }\n"
			"public func drop($n: Named) { }\n";
		constexpr std::string_view middle = "package middle; using base;\n"
			"public interface Doubled { method twice(n: int32): int32; prop size: int32; prop big: Big; prop half: int32 { get; } }\n"
			"public class Middle: Square { public override method area(b: Big): Big { { a = 1i64, b = 2i64 } } public ~Middle() { Trace.add(4); } }\n"
			"public class Wrap: Plain, Doubled { public prop tail: int8 = 7i8; }\n"
			"public func use(d: Doubled): int32 { d.size += 1; d.big = { b = d.big.b + 1i64 }; d.twice(2) + d.half + cast<int32>(d.big.b) }\n";
		constexpr std::string_view main = "package app; using base; using middle;\n"
			"internal class Leaf: Middle {\n"
			"	public prop reads: int32 = 0;\n"
			"	public override prop size: int32 { get { ++reads; 7 } set { reads = value; } }\n"
			"	public override prop name: string { get { \"leaf\" } }\n"
			"	public ~Leaf() { Trace.add(5); }\n"
			"}\n"
			"internal class Own: Shape, Hidden {\n"
			"	public method area(b: Big): Big { b } internal method secret(): int32 { 3 } public prop size: int32 = 2; public prop count: int32 = 0; public prop name: string = \"own\";\n"
			"	internal method hidden(): int32 { 1 } internal prop level: int32 = 1;\n"
			"}\n"
			"internal class SubFace: Face { }\n"
			"internal class SubWrap: Wrap, Extra { public method extra(): int32 { 8 } }\n"
			"internal interface Extra: Doubled { method extra(): int32; }\n"
			"internal func $make(): Shape { const $l: Leaf = new(); $l }\n"
			"internal func run(): int32 {\n"
			"	const $q: Square = new(); const $l: Leaf = new(); const s: Shape = l; const m: Middle = l; const b: Square = l;\n"
			"	if (measure(q) != 146 || q.name != \"square\" || q.count != 1) { return 1; }\n"
			"	if (measure(l) != 50 || l.reads != 1 || s.name != \"leaf\" || b.name != \"leaf\" || m.size != 7 || s.count != 1) { return 2; }\n"
			"	b.size = 30; if (l.reads != 30 || m.area({ c = 1i64 }).a != 1i64) { return 3; }\n"
			"	const $o: Own = new(); if (measure(o) != 5 || readHidden(o) != 12) { return 4; }\n"
			"	const $f: SubFace = new(); const $g: Face = new(); if (readHidden(f) != 57 || readHidden(f) != 58 || readHidden(g) != 57) { return 5; }\n"
			"	const $w: Wrap = new(); const $v: SubWrap = new(); const e: Extra = v;\n"
			"	if (use(w) != 33 || use(v) != 33 || use(e) != 36 || e.extra() != 8 || w.tail != 7i8 || v.size != 13) { return 6; }\n"
			"	Trace.order = 0; drop($makeShape()); if (Trace.order != 3) { return 7; }\n"
			"	Trace.order = 0; if (true) { const $n: Named = $make(); } if (Trace.order != 543) { return 8; }\n"
			"	Trace.order = 0; drop($make()); if (Trace.order != 543) { return 9; }\n"
			"	0\n"
			"}\n"
			"public func entrypoint(): int32 { run() }\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"base.y", base);
			directory.write(L"middle.y", middle);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll base.y", directory);
			compile(option + L"--target=dll -r base.dll middle.y", directory);
			compile(option + L"-r middle.dll -r base.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
		}
	}

	/// <summary>配列を、DLL と EXE の間で受け渡し、もう一方で破棄すること。</summary>
	TEST_METHOD(Arrays)
	{
		constexpr std::string_view base = "package base; public struct P { x: int32; y: int8; } public enum E { A, B }\n";
		constexpr std::string_view middle = "package middle; using base;\n"
			"public interface Source { method read(): array<const P>; prop size: int64; }\n"
			"public class Box: Source {\n"
			"	public prop $items: P[]; public prop $names: array<const string> = [\"a\", \"bc\"]; public prop kind: int32;\n"
			"	public Box($p: P[]) { items = $p; kind = 1; }\n"
			"	public Box($p: array<const int32>) { items = new(p.length); items[0].x = p[0]; kind = 2; }\n"
			"	public Box(p: array<const P>, n: int8) { items = [p[0]]; kind = 3; }\n"
			"	public method read(): array<const P> { items } public prop size: int64 { get { items.length } set { items = new(value); } }\n"
			"}\n"
			"public func $make(n: int32): P[] { const $r: P[] = new(n); r[0] = { x = n, y = 1i8 }; $r }\n"
			"public func drop($p: array<const P>): int32 { p[0].x }\n"
			"public func total(v: array<const int32>): int32 { var t = 0; for (var i: int64 = 0; i < v.length; ++i) { t += v[i]; } t }\n"
			"public func count(v: E[]): int64 { v.length }\n";
		constexpr std::string_view main = "package app; using base; using middle;\n"
			"import \"kernel32.dll\" { internal func GetProcessHeap(): handle; internal func HeapValidate(h: handle, f: uint32, p: handle): int32; }\n"
			"internal class Own: Source { private prop $data: P[] = [{ x = 6 }]; public method read(): array<const P> { data } public prop size: int64 { get { data.length } set { } } }\n"
			"internal class Sub: Box { public Sub($p: P[]): base($p) { } }\n"
			"internal func measure(s: Source): int32 { s.read()[0].x + cast<int32>(s.size) }\n"
			"internal func run(): int32 {\n"
			"	const $a: P[] = $make(4); if (a.length != 4i64 || a[0].x != 4 || a[0].y != 1i8 || a[3].x != 0) { return 1; }\n"
			"	if (drop($a) != 4 || drop([{ x = 8 }]) != 8 || drop($make(3)) != 3) { return 2; } const $t: int32[] = [1, 2, 3]; if (total(t) != 6) { return 2; } 0\n"
			"}\n"
			"internal func objects(): int32 {\n"
			"	const $b: Box = new($make(2)); const $n: array<const int32> = [9, 8, 7]; const $c: Box = new($n); const $d: Box = new(b.items, 1i8); const $o: Own = new(); const $s: Sub = new([{ x = 3 }]); const $e: E[] = [E.B, E.A]; if (count(e) != 2i64) { return 7; }\n"
			"	if (b.kind != 1 || c.kind != 2 || d.kind != 3 || s.kind != 1 || measure(b) != 4 || measure(c) != 12 || measure(d) != 3 || measure(o) != 7 || measure(s) != 4) { return 3; }\n"
			"	b.size = 5; b.items[4].x = 2; if (b.read()[4].x != 2 || b.names[1] != \"bc\" || b.names.length != 2i64) { return 4; }\n"
			"	b.items = $make(1); b.names = [\"z\"]; if (measure(b) != 2 || b.names[0] != \"z\") { return 5; } 0\n"
			"}\n"
			"public func entrypoint(): int32 { const first = run(); if (first != 0) { return first; } const second = objects(); if (second != 0) { return second; } if (HeapValidate(GetProcessHeap(), 0u32, cast<handle>(0)) == 0) { return 6; } 0 }\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"base.y", base);
			directory.write(L"middle.y", middle);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll base.y", directory);
			compile(option + L"--target=dll -r base.dll middle.y", directory);
			compile(option + L"-r middle.dll -r base.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
			// 要素の型のある DLL を参照していない場合
			directory.write(L"user.y", "package app; using middle; public func entrypoint(): int32 { drop(make(1)); 0 }");
			const ProcessResult result = runCompiler(option + L"-r middle.dll user.y", directory);
			Assert::IsTrue(result.exitCode == 1 && result.error.find("Y0003005c") != std::string::npos, option.c_str());
			// 使わない場合は、参照しなくてよい
			directory.write(L"user.y", "package app; using middle; public func entrypoint(): int32 { const $v: int32[] = [4, 5]; total(v) }");
			compile(option + L"-r middle.dll user.y", directory);
			Assert::AreEqual(9, run(L"user.exe", directory), option.c_str());
		}
	}

	/// <summary>オブジェクトを要素とする配列を、DLL と EXE の間で受け渡し、もう一方で破棄すること。</summary>
	TEST_METHOD(ObjectArrays)
	{
		constexpr std::string_view library = "package lib;\n"
			"public class Trace { public static prop order: int64 = 0; public func add(n: int64) { order = order * 10 + n; } }\n"
			"public interface Item { method value(): int32; }\n"
			"public class Base: Item { public static prop next: int32 = 0; public prop id: int32; public Base() { next += 1; id = next; } public Base(n: int32) { id = n; } public method value(): int32 { id } public ~Base() { Trace.add(id); } }\n"
			"public class Plain { public prop x: int32 = 6; }\n"
			"public class Holder { public prop $items: array<$Base>; public prop kind: int32; public Holder($i: array<$Base>) { items = $i; kind = 1; } public Holder($i: array<$Item>, n: int32) { items = new(n); kind = i[0].value(); } }\n"
			"public func $make(n: int32): array<$Base> { new(n) }\n"
			"public func drop($a: array<const $Base>) { }\npublic func dropItems($a: array<$Item>): int32 { a[0].value() + a[1].value() }\n"
			"public func replace(a: array<$Base>) { a[0] = new(7); }\n";
		constexpr std::string_view main = "package app; using lib;\n"
			"import \"kernel32.dll\" { internal func GetProcessHeap(): handle; internal func HeapValidate(h: handle, f: uint32, p: handle): int32; }\n"
			"internal class Own: Base { public Own(n: int32): base(n) { } public override method value(): int32 { id * 10 } public ~Own() { Trace.add(9); } }\n"
			"internal func same(n: int64): bool { const o = Trace.order; Trace.order = 0; o == n }\n"
			"internal func a1() { const $a: array<$Base> = $make(3); a[1] = $own(5); replace(a); }\n"
			"internal func $own(n: int32): Base { const $o: Own = new(n); $o }\n"
			"internal func a2() { const $a: array<$Base> = new(2); drop($a); drop([$own(4), new(6)]); }\n"
			"internal func a3(): int32 { const $o: Own = new(1); const $b: Base = new(2); dropItems([$o, $b]) }\n"
			"internal func a4(): int32 { const $h: Holder = new([new(3)]); const $b: Base = new(8); const $g: Holder = new([$b], 2); const $p: array<$Plain> = new(4); h.kind * 100 + g.kind * 10 + p[3].x }\n"
			"internal func a5() { const $a: array<$Base> = $make(2); var $o: Base = $own(7); a[0] $$ o; }\n"
			"internal func a6() { const $h: Holder = new([new(3)]); var $i: array<$Base> = [new(4), new(5)]; h.items $$ i; }\n"
			"public func entrypoint(): int32 {\n"
			"	Base.next = 0; a5(); if (!same(1297i64)) { return 6; } a6(); if (!same(354i64)) { return 7; }\n"
			"	Base.next = 0; a1(); if (!same(213957i64)) { return 1; }\n"
			"	Base.next = 0; a2(); if (!same(21694i64)) { return 2; }\n"
			"	if (a3() != 12 || !same(291i64)) { return 3; }\n"
			"	Base.next = 0; if (a4() != 186 || !same(8213i64)) { return 4; }\n"
			"	if (HeapValidate(GetProcessHeap(), 0u32, cast<handle>(0)) == 0) { return 5; } 0\n"
			"}\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", library);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll lib.y", directory);
			compile(option + L"-r lib.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
		}
	}

	/// <summary>null を許す値を、DLL と EXE の間で受け渡すこと。</summary>
	TEST_METHOD(NullableValues)
	{
		constexpr std::string_view library = "package lib;\n"
			"public class Trace { public static prop order: int64 = 0; public func add(n: int64) { order = order * 10 + n; } }\n"
			"public interface Item { method id(): int32; prop link: Item?; }\n"
			"public class Node: Item { public prop x: int32; public prop $next: Node? = null; public prop $link: Item? = null; public Node(n: int32) { x = n; } public Node(n: int32, $next: Node?) { x = n; this.next = $next; }\n"
			"	public Node($kids: array<$Node?>) { x = 0; for (var i: int64 = 0; i < kids.length; ++i) { const k: Node? = kids[i]; if (k is not null) x += k.x; } } public Node($kids: array<$Node>) { x = cast<int32>(cast<uint32>(cast<uint64>(kids.length))) * 100; }\n"
			"	public method id(): int32 { x } public ~Node() { Trace.add(x); } }\n"
			"public func $find(n: int32): Node? { if (n == 0) null else new(n) }\n"
			"public func sum(first: Node?): int32 { var total = 0; var n: Node? = first; while (n is not null) { total += n.x; n = n.next; } total }\n"
			"public func idOf(i: Item?): int32 { if (i is null) -1 else i.id() }\npublic func drop($i: Item?) { }\npublic func $slots(n: int64): array<$Node?> { new(n) }\npublic func count(a: int32[]?): int64 { if (a is null) -1i64 else a.length }\n";
		constexpr std::string_view main = "package app; using lib;\n"
			"internal func countOwned($a: int32[]): int64 { count(a) }\n"
			"internal class Own: Node { public Own(n: int32): base(n, null) { } public override method id(): int32 { x * 10 } }\n"
			"internal func same(n: int64): bool { const o = Trace.order; Trace.order = 0; o == n }\n"
			"internal func a1(): int32 { const $l: Node = new(1, new(2, new(3, null))); var $rest: Node? = null; l.next $$ rest; const s = sum(l) * 10 + sum(rest); const $k: Node = new(4); l.link = $k; l.link = null; s }\n"
			"internal func a2(): int32 { const $o: Own? = new(5); const n = idOf(o) + idOf(null) + idOf(find(0)) + idOf(find(7)); drop($o); drop(null); drop($find(6)); n }\n"
			"internal func a3(): int32 { const $s: array<$Node?> = $slots(3); s[1] = new(8); var $t: Node? = null; s[1] $$ t; s[2] = $t; const $p: array<$Node?> = [null, new(9), null]; const $q: array<$Node> = [new(1)]; const $n: Node = new($p); const $m: Node = new($q); n.x + m.x }\n"
			"public func entrypoint(): int32 {\n"
			"	if (a1() != 15 || !same(4231i64)) { return 1; }\n"
			"	if (a2() != 55 || !same(756i64)) { return 2; }\n"
			"	if (a3() != 109) { return 3; }\n"
			"	if (count(null) != -1i64 || countOwned([1, 2]) != 2i64 || sum(null) != 0) { return 4; } 0\n"
			"}\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", library);
			directory.write(L"main.y", main);
			compile(option + L"--target=dll lib.y", directory);
			compile(option + L"-r lib.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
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
		// 5 は、例外処理に対応していないコンパイラが作ったもの
		for (const char version : { 1, 5, 7 }) {
			content[position + 8] = version; // majorVersion
			directory.write(L"version.dll", content);
			assertFailure(3, "対応していません", L"-r version.dll main.y", directory);
			assertFailure(3, "対応していません", L"--check -r version.dll main.y", directory);
		}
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

/// <summary>y-std.dll の自動参照とコピーのテスト。yc.exe をコピーしたフォルダに、テスト用の y-std.dll を置く。</summary>
TEST_CLASS(StandardLibraryDllTests)
{
	/// <summary>yc.exe のコピーと、テスト用の y-std.dll の置き場所。</summary>
	class Toolchain {
	public:
		/// <summary>yc.exe をコピーする。y-std.dll は作らない。</summary>
		Toolchain()
		{
			std::filesystem::create_directories(directory.path() / L"tools");
			for (const wchar_t* const name : { L"yc.exe", L"yca.dll" }) std::filesystem::copy_file(compilerPath().replace_filename(name), directory.path() / L"tools" / name);
			writeProgram(L"main", "std.value()");
			writeProgram(L"unused", "5");
		}

		/// <summary>コンパイラを実行する。</summary>
		ProcessResult run(const std::wstring& arguments) const
		{
			return runProcess(directory.path() / L"tools\\yc.exe", arguments, directory);
		}

		/// <summary>コンパイルし、何も表示せずに成功することを確認する。</summary>
		void compile(const std::wstring& arguments) const
		{
			const ProcessResult result = run(arguments);
			Assert::AreEqual(std::string(), result.error, arguments.c_str());
			Assert::AreEqual(0, result.exitCode, arguments.c_str());
		}

		/// <summary>コンパイルが失敗し、指定した文字列を含むメッセージを表示することを確認する。</summary>
		void fail(int exitCode, std::string_view message, const std::wstring& arguments) const
		{
			const ProcessResult result = run(arguments);
			Assert::AreEqual(exitCode, result.exitCode, arguments.c_str());
			Assert::IsTrue(result.error.find(message) != std::string::npos, arguments.c_str());
		}

		/// <summary>std.value が指定した値を返す y-std.dll を作る。</summary>
		void writeLibrary(int value, const std::wstring& path = L"tools\\y-std.dll") const
		{
			directory.write(L"std.y", "package std; public func value(): int32 { " + std::to_string(value) + " } public func fail() { throw<system.Exception> new(\"x\"u16); }");
			// 作る途中のファイルを、次の自動参照の対象にしない
			compile(L"--no-std --target=dll --id=11111111-2222-3333-4444-555555555555 std.y -o build\\y-std.dll");
			std::filesystem::create_directories((directory.path() / path).parent_path());
			std::filesystem::copy_file(directory.path() / L"build\\y-std.dll", directory.path() / path, std::filesystem::copy_options::overwrite_existing);
		}

		/// <summary>式の値を返すプログラムのソースを書く。</summary>
		void writeProgram(const std::wstring& name, const std::string& body) const
		{
			directory.write(name + L".y", "package app; public func entrypoint(): int32 { " + body + " }");
		}

		/// <summary>ファイルがあるかどうかを返す。</summary>
		bool exists(const std::wstring& name) const
		{
			return std::filesystem::exists(directory.path() / name);
		}

		/// <summary>作業フォルダ。</summary>
		TemporaryDirectory directory;
	};

	/// <summary>EXE の内容から、作成時刻を除いたものを返す。</summary>
	static std::string withoutTime(std::string content)
	{
		IMAGE_DOS_HEADER header;
		std::memcpy(&header, content.data(), sizeof(header));
		return content.replace(header.e_lfanew + offsetof(IMAGE_NT_HEADERS64, FileHeader.TimeDateStamp), sizeof(DWORD), sizeof(DWORD), '\0');
	}

public:
	/// <summary>指定しなくても使え、使う場合だけ出力先にコピーすること。使わない場合は、出力が変わらないこと。</summary>
	TEST_METHOD(AutomaticReference)
	{
		const Toolchain tools;
		tools.writeLibrary(3);
		tools.writeProgram(L"catch", "try { std.fail(); } catch (e: system.Exception) { return 4; } 0");
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			tools.compile(option + L"main.y --check -o out\\main.exe");
			Assert::IsFalse(tools.exists(L"out"));
			tools.compile(option + L"unused.y -o out\\unused.exe");
			Assert::IsFalse(tools.exists(L"out\\y-std.dll"));
			Assert::AreEqual(5, run(L"out\\unused.exe", tools.directory));
			tools.compile(option + L"--no-std unused.y -o none\\unused.exe");
			Assert::IsTrue(withoutTime(read(L"out\\unused.exe", tools.directory)) == withoutTime(read(L"none\\unused.exe", tools.directory)) || option == L"-g ", option.c_str());

			tools.compile(option + L"main.y -o out\\main.exe");
			Assert::IsTrue(read(L"out\\y-std.dll", tools.directory) == read(L"tools\\y-std.dll", tools.directory));
			Assert::AreEqual(3, run(L"out\\main.exe", tools.directory), option.c_str());
			// 自動参照だけの場合も、DLL から伝わる例外を捕捉できる
			tools.compile(option + L"catch.y -o out\\catch.exe");
			Assert::AreEqual(4, run(L"out\\catch.exe", tools.directory), option.c_str());
			std::filesystem::remove_all(tools.directory.path() / L"out");
		}
		// y-std.dll 自身は、自動参照するものと同じ名前になる
		tools.fail(2, "と同じです", L"--target=dll std.y -o new\\y-std.dll");
	}

	/// <summary>-r で指定した y-std.dll を優先することと、--no-std では参照もコピーもしないこと。</summary>
	TEST_METHOD(SpecifiedReference)
	{
		const Toolchain tools;
		tools.writeLibrary(3);
		tools.writeLibrary(6, L"other\\y-std.dll");
		tools.compile(L"-r other\\Y-STD.dll main.y -o a\\main.exe");
		Assert::AreEqual(6, run(L"a\\main.exe", tools.directory));
		tools.compile(L"--no-std -r other\\y-std.dll main.y -o b\\main.exe");
		Assert::IsFalse(tools.exists(L"b\\y-std.dll"));
		const ProcessResult result = tools.run(L"--no-std main.y");
		Assert::AreEqual(1, result.exitCode);
		Assert::IsTrue(result.error.find("yc: note:") == std::string::npos);
		tools.fail(3, "を開けません", L"-r missing\\y-std.dll unused.y");

		tools.directory.write(L"app.yproj", R"({"version":2,"sourceFiles":["main.y"],"references":["other/y-std.dll"],"standardLibrary":false,"output":"c/main.exe"})");
		tools.compile(L"--project=app.yproj");
		Assert::IsFalse(tools.exists(L"c\\y-std.dll"));
	}

	/// <summary>y-std.dll が無い場合と壊れている場合の動作。</summary>
	TEST_METHOD(MissingLibrary)
	{
		const Toolchain tools;
		tools.compile(L"unused.y");
		Assert::AreEqual(5, run(L"unused.exe", tools.directory));
		const ProcessResult result = tools.run(L"main.y");
		Assert::AreEqual(1, result.exitCode);
		const size_t note = result.error.find("yc: note: 標準ライブラリ 'y-std.dll' が '");
		Assert::IsTrue(note != std::string::npos && note > result.error.find("error Y0003000"));
		Assert::IsTrue(result.error.find("yc: note:", note + 1) == std::string::npos);
		// 名前に関係のないエラーの場合
		tools.writeProgram(L"type", "true");
		const ProcessResult other = tools.run(L"type.y");
		Assert::AreEqual(1, other.exitCode);
		Assert::IsTrue(other.error.find("yc: note:") == std::string::npos);

		// 別の DLL を通して使う場合
		tools.writeLibrary(3);
		tools.directory.write(L"middle.y", "package middle; public func twice(): int32 { std.value() * 2 }");
		tools.compile(L"--target=dll middle.y -o lib\\middle.dll");
		tools.writeProgram(L"chain", "middle.twice()");
		tools.compile(L"-r lib\\middle.dll chain.y -o out\\chain.exe");
		Assert::IsTrue(tools.exists(L"out\\y-std.dll"));
		std::filesystem::copy_file(tools.directory.path() / L"lib\\middle.dll", tools.directory.path() / L"out\\middle.dll");
		Assert::AreEqual(6, run(L"out\\chain.exe", tools.directory));
		std::filesystem::remove(tools.directory.path() / L"tools\\y-std.dll");
		tools.fail(3, "yc: error: ", L"-r lib\\middle.dll chain.y -o new\\chain.exe");
		Assert::IsFalse(tools.exists(L"new\\chain.exe"));
		tools.compile(L"--check -r lib\\middle.dll chain.y");
		tools.compile(L"-r lib\\middle.dll unused.y");
		tools.compile(L"--no-std -r lib\\middle.dll chain.y -o new\\chain.exe");

		tools.directory.write(L"tools\\y-std.dll", "text");
		tools.fail(3, "x64 の DLL ではありません", L"--check unused.y");
		tools.compile(L"--no-std unused.y");
		tools.fail(2, "x64 の DLL ではありません", L"-r tools\\y-std.dll unused.y");
		std::filesystem::remove(tools.directory.path() / L"tools\\y-std.dll");
		std::filesystem::create_directories(tools.directory.path() / L"tools\\y-std.dll");
		tools.fail(3, "を開けません", L"unused.y");
	}

	/// <summary>内容が違う場合だけ置き換えること。失敗した場合は、すべて前回のものを残すこと。</summary>
	TEST_METHOD(CopyLibrary)
	{
		for (const std::wstring option : { L"", L"-g " }) {
			const Toolchain tools;
			tools.writeLibrary(3);
			const std::wstring build = option + L"main.y -o out\\main.exe";
			const std::filesystem::path copied = tools.directory.path() / L"out\\y-std.dll";
			tools.compile(build);
			const auto time = std::filesystem::last_write_time(copied);
			tools.compile(build);
			Assert::IsTrue(time == std::filesystem::last_write_time(copied));

			tools.writeLibrary(8);
			tools.writeProgram(L"main", "std.value() + 1");
			const std::string previous = read(L"out\\y-std.dll", tools.directory);
			const auto failWhileLocked = [&](const std::wstring& name) {
				const HANDLE handle = CreateFileW((tools.directory.path() / name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				Assert::IsTrue(handle != INVALID_HANDLE_VALUE);
				const ProcessResult result = tools.run(build);
				CloseHandle(handle);
				Assert::AreEqual(3, result.exitCode, name.c_str());
				Assert::IsTrue(previous == read(L"out\\y-std.dll", tools.directory), name.c_str());
				Assert::AreEqual(3, run(L"out\\main.exe", tools.directory), name.c_str());
			};
			failWhileLocked(L"out\\y-std.dll");
			failWhileLocked(L"out\\main.exe");
			tools.compile(build);
			Assert::AreEqual(9, run(L"out\\main.exe", tools.directory));

			// 使わなくなっても削除しない。yc.exe と同じフォルダに出力する場合は、自分自身にコピーしない
			tools.compile(option + L"unused.y -o out\\main.exe");
			Assert::IsTrue(tools.exists(L"out\\y-std.dll"));
			tools.compile(option + L"main.y -o tools\\main.exe");
			Assert::AreEqual(9, run(L"tools\\main.exe", tools.directory));
		}
	}
};

/// <summary>ビルドした y-std.dll のクラスのテスト。</summary>
TEST_CLASS(StandardLibraryClassTests)
{
public:
	/// <summary>StringBuilder16 で組み立てた内容が正しいことと、EXE と DLL の間で受け渡せること。</summary>
	TEST_METHOD(StringBuilder16)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", "package lib; using system.text;\n"
				"public func add(b: StringBuilder16, s: string16) { b.append(s); }\n"
				"public func $make(s: string16): StringBuilder16 { const $b: StringBuilder16 = new(); b.append(s); $b }\n"
				"public func drop($b: StringBuilder16): int64 { b.length }\n");
			directory.write(L"main.y", "package app; using system.text; using lib;\n"
				"internal class Line { public prop $text: StringBuilder16 = new(); }\n"
				"public func entrypoint(): int32 {\n"
				"	const $b: StringBuilder16 = new();\n"
				"	const $empty: string16 = b.$toString(); if (b.length != 0i64 || empty != \"\") { return 1; }\n"
				"	b.append(null); b.append(\"\"); if (b.length != 0i64) { return 2; }\n"
				// 領域を広げる前後の長さ
				"	var $expected: string16 = null;\n"
				"	for (var i = 0; i < 70; ++i) {\n"
				"		if (i % 3 == 0) { b.append(\"あ\\0b\"); expected += \"あ\\0b\"; } else { b.appendChar('c'u16); expected += \"c\"; }\n"
				"		if (b.length != expected.length || b.toString() != expected) { return 3; }\n"
				"	}\n"
				// 作った文字列は、後の変更の影響を受けない
				"	const $before: string16 = b.$toString(); b.append(before); if (b.length != before.length * 2i64 || b.toString() != before + before || before != expected) { return 4; }\n"
				"	b.clear(); if (b.length != 0i64 || b.toString() != \"\") { return 5; }\n"
				"	add(b, \"x\" + \"y\"); b.appendChar('z'u16); if (b.toString() != \"xyz\" || before != expected) { return 6; }\n"
				// 一度に、今の大きさの 2 倍より長いものを加える
				"	var $long: string16 = new(\"0123456789\"); for (var i = 0; i < 12; ++i) { long += long; }\n"
				"	b.append(long); if (b.length != 40963i64 || b.toString() != \"xyz\" + long) { return 7; }\n"
				"	const $made: StringBuilder16 = $make(\"m\"); made.append(\"n\"); if (made.toString() != \"mn\" || drop($made) != 2i64 || drop($make(null)) != 0i64) { return 8; }\n"
				"	const $line: Line = new(); line.text.append(\"t\"); if (line.text.toString() != \"t\") { return 9; }\n"
				"	0\n}\n");
			compile(option + L"--target=dll lib.y", directory);
			compile(option + L"-r lib.dll main.y", directory);
			Assert::AreEqual(0, run(L"main.exe", directory), option.c_str());
		}
	}

	/// <summary>文字列の型の指定によらず使えることと、実装のクラスは使えないこと。</summary>
	TEST_METHOD(Visibility)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y", "package app; using system.text; public func entrypoint(): int32 { const $b: StringBuilder16 = new(); b.append(\"a\"u16); cast<int32>(b.length) }");
		compile(L"--string-type=string8 --char-type=char8 --int-type=int64 main.y", directory);
		Assert::AreEqual(1, run(L"main.exe", directory));
		directory.write(L"hidden.y", "package app; using system.text; public func entrypoint(): int32 { const $b: StringBuilder16Impl = new(); 0 }");
		const ProcessResult result = runCompiler(L"--check hidden.y", directory);
		Assert::AreEqual(1, result.exitCode);
		Assert::IsTrue(result.error.find("Y00030009") != std::string::npos);
		Assert::IsTrue(result.error.find("yc: note:") == std::string::npos);
	}
};

} // namespace yc_tests
