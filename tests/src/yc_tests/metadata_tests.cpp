// metadata_tests.cpp : EXE / DLL に埋め込んだメタデータのテスト
#include "pch.h"

#include <cstring>
#include <sstream>

#include <CppUnitTest.h>

#include "source_files.h"
#include "test_support.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

/// <summary>コンパイルし、成功することを確認する。警告は許す。</summary>
void compile(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	Assert::AreEqual(0, result.exitCode, std::wstring(result.error.begin(), result.error.end()).c_str());
}

/// <summary>EXE または DLL からメタデータを取り出す。初期化コードは実行しない。</summary>
std::string readMetadata(const std::filesystem::path& path)
{
	const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
	Assert::IsNotNull(module, L"ファイルを読み込めない");
	std::string result;
	// 10 は RT_RCDATA。言語は中立
	if (const HRSRC resource = FindResourceExW(module, MAKEINTRESOURCEW(10), L"YLANG_METADATA", MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL))) {
		result.assign(static_cast<const char*>(LockResource(LoadResource(module, resource))), SizeofResource(module, resource));
	}
	FreeLibrary(module);
	Assert::IsFalse(result.empty(), L"メタデータが無い");
	return result;
}

/// <summary>バイト列を先頭から順に読む。範囲を超えた場合はテストを失敗させる。</summary>
class Reader {
public:
	/// <summary>読むバイト列を指定して作る。</summary>
	explicit Reader(std::string_view data) : data_(data)
	{
	}

	/// <summary>指定したバイト数を読む。</summary>
	std::string_view bytes(size_t length)
	{
		Assert::IsTrue(length <= data_.size(), L"データが途中で終わっている");
		const std::string_view result = data_.substr(0, length);
		data_.remove_prefix(length);
		return result;
	}

	/// <summary>整数を読む。</summary>
	template <typename Integer>
	Integer integer()
	{
		Integer value;
		std::memcpy(&value, bytes(sizeof(value)).data(), sizeof(value));
		return value;
	}

	/// <summary>長さの付いた文字列を読む。</summary>
	std::string text()
	{
		return std::string(bytes(integer<uint32_t>()));
	}

	/// <summary>最後まで読んだかどうかを返す。</summary>
	bool atEnd() const
	{
		return data_.empty();
	}

private:
	std::string_view data_;
};

/// <summary>16 バイトを読み、16 進数の文字列にする。</summary>
std::string describeBytes(Reader& payload)
{
	constexpr const char* digits = "0123456789abcdef";
	std::string result;
	for (const char c : payload.bytes(16)) {
		result += digits[static_cast<uint8_t>(c) >> 4];
		result += digits[c & 0x0F];
	}
	return result;
}

/// <summary>引数の列を読み、文字列にする。所有者には「$」を付ける。</summary>
std::string describeParameters(Reader& payload, uint16_t count)
{
	std::string result = "(";
	for (uint16_t i = 0; i < count; ++i) {
		if (i != 0) result += ",";
		const std::string name = payload.text();
		const int flags = payload.integer<uint8_t>();
		Assert::IsTrue(flags <= 3);
		result += (flags & 2 ? "$" : "") + name + (flags & 1 ? ":const " : ":") + payload.text();
	}
	return result + ")";
}

/// <summary>関数の戻り値と引数を読み、文字列にする。所有権付きの戻り値の型には「$」を付ける。</summary>
std::string describeSignature(Reader& payload)
{
	const int returnKind = payload.integer<uint8_t>();
	Assert::IsTrue(returnKind <= 2);
	const uint16_t parameterCount = payload.integer<uint16_t>();
	const std::string returnType = returnKind ? (returnKind == 2 ? ":$" : ":") + payload.text() : "";
	return describeParameters(payload, parameterCount) + returnType;
}

/// <summary>クラスまたはインタフェースのプロパティの列を読み、1 つを 1 行にした文字列にする。</summary>
std::string describeProperties(Reader& payload)
{
	std::string result;
	const uint32_t count = payload.integer<uint32_t>();
	for (uint32_t i = 0; i < count; ++i) {
		result += "  prop " + payload.text();
		result += " " + std::to_string(payload.integer<uint8_t>());
		result += " " + payload.text();
		result += " flags=" + std::to_string(payload.integer<uint8_t>());
		result += " set=" + std::to_string(payload.integer<uint8_t>());
		result += " at=" + std::to_string(payload.integer<uint32_t>()) + "\n";
	}
	return result;
}

/// <summary>クラスまたはインタフェースのメソッドの列を読み、1 つを 1 行にした文字列にする。</summary>
std::string describeMethods(Reader& payload)
{
	constexpr const char* names[] = { "method", "func", "override" };
	std::string result;
	const uint32_t count = payload.integer<uint32_t>();
	for (uint32_t i = 0; i < count; ++i) {
		const std::string method = payload.text();
		const int visibility = payload.integer<uint8_t>();
		const int flags = payload.integer<uint8_t>();
		Assert::IsTrue(flags <= 2);
		result += "  " + std::string(names[flags]) + " " + std::to_string(visibility) + " " + method + describeSignature(payload) + "\n";
	}
	return result;
}

/// <summary>メタデータを meta-data.md の「4」に従って読み、1 レコードを 1 行にした文字列にする。</summary>
/// <param name="metadata">メタデータの内容。</param>
/// <param name="majorVersion">期待するメジャーバージョン。</param>
std::string describe(const std::string& metadata, int majorVersion = 6)
{
	Reader reader(metadata);
	Assert::IsTrue(reader.bytes(8) == "YLANGMD1");
	Assert::AreEqual(majorVersion, static_cast<int>(reader.integer<uint16_t>()));
	const int minorVersion = reader.integer<uint16_t>();
	Assert::AreEqual(metadata.size(), static_cast<size_t>(reader.integer<uint32_t>()));
	const uint32_t recordCount = reader.integer<uint32_t>();
	Assert::AreEqual(0u, reader.integer<uint32_t>());

	std::string result;
	int expectedMinorVersion = 0;
	for (uint32_t i = 0; i < recordCount; ++i) {
		const uint16_t kind = reader.integer<uint16_t>();
		Assert::AreEqual(0, static_cast<int>(reader.integer<uint16_t>()));
		Reader payload(reader.bytes(reader.integer<uint32_t>()));
		if (kind == 1) {
			result += "package " + payload.text() + "\n";
		} else if (kind == 3) {
			result += "struct " + std::to_string(payload.integer<uint32_t>());
			const std::string name = payload.text();
			result += " " + std::to_string(payload.integer<uint8_t>()) + " " + name;
			const int hasBase = payload.integer<uint8_t>();
			Assert::IsTrue(hasBase == 0 || hasBase == 1);
			const uint32_t fieldCount = payload.integer<uint32_t>();
			if (hasBase) result += ":" + payload.text();
			for (uint32_t j = 0; j < fieldCount; ++j) {
				result += " " + payload.text();
				result += ":" + payload.text();
			}
			result += "\n";
		} else if (kind == 4) {
			result += "enum " + std::to_string(payload.integer<uint32_t>());
			const std::string name = payload.text();
			result += " " + std::to_string(payload.integer<uint8_t>()) + " " + name;
			const uint32_t memberCount = payload.integer<uint32_t>();
			for (uint32_t j = 0; j < memberCount; ++j) {
				result += " " + payload.text();
				result += "=" + std::to_string(payload.integer<uint32_t>());
			}
			result += "\n";
		} else if (kind == 5) {
			result += "external " + payload.text();
			result += " " + payload.text();
			result += " " + payload.text() + "\n";
		} else if (kind == 6) {
			result += "class " + std::to_string(payload.integer<uint32_t>());
			const std::string name = payload.text();
			result += " " + std::to_string(payload.integer<uint8_t>()) + " " + name;
			if (payload.integer<uint8_t>()) result += ":" + payload.text();
			result += " size=" + std::to_string(payload.integer<uint32_t>());
			const uint32_t interfaceCount = payload.integer<uint32_t>();
			for (uint32_t j = 0; j < interfaceCount; ++j) {
				result += " " + payload.text();
				result += "@" + std::to_string(payload.integer<uint32_t>());
			}
			result += "\n" + describeProperties(payload);
			const uint32_t constructorCount = payload.integer<uint32_t>();
			for (uint32_t j = 0; j < constructorCount; ++j) {
				result += "  new " + std::to_string(payload.integer<uint8_t>());
				const uint16_t parameterCount = payload.integer<uint16_t>();
				result += " " + describeParameters(payload, parameterCount) + "\n";
			}
			result += describeMethods(payload);
		} else if (kind == 7) {
			result += "interface " + std::to_string(payload.integer<uint32_t>());
			const std::string name = payload.text();
			result += " " + std::to_string(payload.integer<uint8_t>()) + " " + name;
			const uint32_t baseCount = payload.integer<uint32_t>();
			for (uint32_t j = 0; j < baseCount; ++j) result += (j == 0 ? ":" : ",") + payload.text();
			result += "\n" + describeProperties(payload);
			result += describeMethods(payload);
		} else if (kind == 8) {
			expectedMinorVersion = 1;
			result += "com " + std::to_string(payload.integer<uint32_t>());
			const std::string name = payload.text();
			result += " " + std::to_string(payload.integer<uint8_t>()) + " " + name + " ";
			result += describeBytes(payload);
			result += "\n" + describeMethods(payload);
		} else if (kind == 10) {
			expectedMinorVersion = 4;
			result += "abi " + describeBytes(payload) + "\n";
		} else if (kind == 11) {
			expectedMinorVersion = 4;
			result += "uses " + payload.text();
			result += " " + describeBytes(payload) + "\n";
		} else {
			if (kind == 9) {
				expectedMinorVersion = 2;
				result += "pointer ";
			} else {
				Assert::AreEqual(2, static_cast<int>(kind));
			}
			const uint32_t package = payload.integer<uint32_t>();
			const std::string name = payload.text();
			const int visibility = payload.integer<uint8_t>();
			result += std::to_string(package) + " " + std::to_string(visibility) + " " + name + describeSignature(payload) + "\n";
		}
		Assert::IsTrue(payload.atEnd(), L"レコードに余分なデータがある");
	}
	Assert::IsTrue(reader.atEnd(), L"末尾に余分なデータがある");
	Assert::AreEqual(expectedMinorVersion, minorVersion);
	return result;
}

/// <summary>describe の結果から、DLL の外から使えない定義を除く。</summary>
std::string publicDefinitions(const std::string& description)
{
	std::istringstream lines(description);
	std::string result;
	bool isPublic = true;
	for (std::string line; std::getline(lines, line);) {
		if (!line.starts_with("  ")) {
			// 定義の行は「種類 パッケージの番号 可視性 名前」。関数には種類が無い
			std::istringstream words(line);
			std::string word;
			words >> word;
			const bool isOther = word == "package" || word == "external" || word == "abi" || word == "uses";
			if (!isOther && word.find_first_not_of("0123456789") != std::string::npos) words >> word;
			int visibility = 1;
			if (!isOther) words >> visibility;
			isPublic = visibility == 1;
		}
		if (isPublic) result += line + "\n";
	}
	return result;
}

} // namespace

/// <summary>メタデータの埋め込みのテスト。</summary>
TEST_CLASS(MetadataTests)
{
public:
	/// <summary>y-std.dll の公開定義が、リポジトリに置いた一覧と同じであること。</summary>
	/// <remarks>違う場合は docs/specs/library.md の「6.2」に従い、ABI ID を変えるかどうかを決めてから、一覧を更新する。</remarks>
	TEST_METHOD(StandardLibraryDefinitions)
	{
		std::string expected = yc::readSourceFile((repositoryPath() / L"src\\y-std\\definitions.txt").wstring());
		std::erase(expected, '\r');
		const std::string actual = publicDefinitions(describe(readMetadata(compilerPath().replace_filename(L"y-std.dll"))));
		Assert::AreEqual(expected, actual);
	}

	/// <summary>形式がバイト単位で仕様のとおりであること。</summary>
	TEST_METHOD(Format)
	{
		using namespace std::string_literals;
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p.q; internal func f(ab: const int8): bool { true }");
		compile(L"--target=dll a.y", directory);
		const std::string expected = "YLANGMD1\x06\0\0\0\x53\0\0\0\x02\0\0\0\0\0\0\0"s
			"\x01\0\0\0\x07\0\0\0\x03\0\0\0p.q"s
			"\x02\0\0\0\x24\0\0\0"s
			"\0\0\0\0\x01\0\0\0f\x03\x01\x01\0\x04\0\0\0bool"s
			"\x02\0\0\0ab\x01\x04\0\0\0int8"s;
		Assert::IsTrue(expected == readMetadata(directory.path() / L"a.dll"));
	}

	/// <summary>自分の ABI ID と、関数か型を使った DLL の ABI ID を記録すること。</summary>
	TEST_METHOD(AbiIds)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"b.y", "package b; public func f(): int32 { 1 }");
			directory.write(L"types.y", "package types; public struct S { x: int32; }");
			directory.write(L"plain.y", "package plain; public func f(): int32 { 1 }");
			directory.write(L"unused.y", "package unused; public func f(): int32 { 1 }");
			compile(option + L"--target=dll --id=01234567-89ab-cdef-0123-456789abcdef b.y -o B.dll", directory);
			compile(option + L"--target=dll --id=11111111-1111-1111-1111-111111111111 types.y -o a.dll", directory);
			compile(option + L"--target=dll --id=22222222-2222-2222-2222-222222222222 unused.y", directory);
			compile(option + L"--target=dll plain.y", directory);
			directory.write(L"main.y", "package app; using types; public func g(s: S): int32 { s.x + b.f() + plain.f() } public func entrypoint(): int32 { 0 }");
			const std::wstring references = L"-r unused.dll -r B.dll -r plain.dll -r a.dll main.y";
			const std::string uses = "uses a.dll 11111111111111111111111111111111\nuses B.dll 67452301ab89efcd0123456789abcdef\n";
			compile(option + references, directory);
			const std::string executable = describe(readMetadata(directory.path() / L"main.exe"));
			Assert::IsTrue(executable.ends_with("entrypoint():int32\n0 1 g(s:types.S):int32\n" + uses), std::wstring(executable.begin(), executable.end()).c_str());
			compile(option + L"--target=dll --id=33333333-3333-3333-3333-333333333333 " + references, directory);
			const std::string library = describe(readMetadata(directory.path() / L"main.dll"));
			Assert::IsTrue(library.ends_with("int32\nabi 33333333333333333333333333333333\n" + uses), std::wstring(library.begin(), library.end()).c_str());
		}
	}

	/// <summary>宣言をすべて記録し、EXE と DLL で、ファイルの順序や最適化によらず同じ内容になること。</summary>
	TEST_METHOD(Declarations)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package b; using a.c;\n"
			"import \"kernel32.dll\" { public func GetLastError(): uint32; }\n"
			"public func entrypoint(): int32 { 0 }\n"
			"internal func none() { }\n"
			"public func B(x: handle, y: const float, z: double): bool { true }\n");
		directory.write(L"b.y", "package a.c; public func f(a: int16, b: uint8, c: uint16, d: uint32, e: uint64, f: int64, g: char8, h: char32) { }");
		directory.write(L"c.y", "package b; public func a(value: string32): char16 { cast<char16>(65) }");
		directory.write(L"d.y", "package empty;");
		// 名前は UTF-8 のバイト順なので、大文字が先
		const std::string expected = "package a.c\npackage b\npackage empty\n"
			"0 1 f(a:int16,b:uint8,c:uint16,d:uint32,e:uint64,f:int64,g:char8,h:char32)\n"
			"1 1 B(x:handle,y:const float,z:double):bool\n"
			"1 1 a(value:string32):char16\n"
			"1 1 entrypoint():int32\n"
			"1 3 none()\n";

		compile(L"a.y b.y c.y d.y -o 1.exe", directory);
		compile(L"d.y c.y b.y a.y -O2 -o 2.exe", directory);
		compile(L"b.y a.y d.y c.y --target=dll -o 3.dll", directory);
		const std::string metadata = readMetadata(directory.path() / L"1.exe");
		Assert::AreEqual(expected, describe(metadata));
		Assert::IsTrue(metadata == readMetadata(directory.path() / L"2.exe"));
		Assert::IsTrue(metadata == readMetadata(directory.path() / L"3.dll"));
		Assert::AreEqual(0, runProcess(directory.path() / L"1.exe", L"", directory).exitCode);
	}

	/// <summary>構造体と列挙を記録し、ファイルの順序や最適化によらず同じ内容になること。</summary>
	TEST_METHOD(Types)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package x.y; public struct S { a: int8; } public enum E { A } public struct Unused { a: int8; }");
		directory.write(L"a.y", "package b; using x.y; using a;\n"
			"public struct Z: Base { s: S; name: string; }\n"
			"internal struct B { z: Z; b: bool; }\n"
			"public func f(z: const Z, e: E): Color { Color.Red }\n");
		directory.write(L"b.y", "package a; public enum Color { Red = 7, Blue, Max = 4294967295u32 } public struct Base { c: Color; h: handle; }");
		compile(L"--target=dll lib.y", directory);
		compile(L"--target=dll -r lib.dll a.y b.y -o 1.dll", directory);
		compile(L"--target=dll -r lib.dll b.y a.y -O2 -o 2.dll", directory);
		const std::string metadata = readMetadata(directory.path() / L"1.dll");
		Assert::AreEqual(std::string("package a\npackage b\n"
			"external lib.dll x.y E\nexternal lib.dll x.y S\n"
			"struct 0 1 Base c:a.Color h:handle\n"
			"struct 1 3 B z:b.Z b:bool\n"
			"struct 1 1 Z:a.Base s:x.y.S name:string16\n"
			"enum 0 1 Color Red=7 Blue=8 Max=4294967295\n"
			"1 1 f(z:const b.Z,e:x.y.E):a.Color\n"), describe(metadata));
		Assert::IsTrue(metadata == readMetadata(directory.path() / L"2.dll"));

		// 自分では型を宣言せず、別の DLL の型を使うだけの場合
		directory.write(L"c.y", "package c; using x.y; public func g(s: S) { }");
		compile(L"--target=dll -r lib.dll c.y", directory);
		Assert::AreEqual(std::string("package c\nexternal lib.dll x.y S\n0 1 g(s:x.y.S)\n"), describe(readMetadata(directory.path() / L"c.dll")));
	}

	/// <summary>クラスのすべてのメンバーと、オブジェクトの配置を記録すること。</summary>
	TEST_METHOD(Classes)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\n"
			"public class C {\n"
			"	public prop a: int8 = 1i8;\n"
			"	publicted readonly prop b: int64;\n"
			"	internal prop $item: Item = new();\n"
			"	protected static prop s: int16 = 2i16;\n"
			"	intected static readonly prop t: int32 = 2;\n"
			"	public prop acc: string { get { \"\" } private set { } }\n"
			"	instance static prop only: S { get { { x = 1 } } }\n"
			"	inside prop st: S = { x = 1 };\n"
			"	owner prop last: bool = true;\n"
			"	public C(value: const int64, $item: Item) { b = value; this.item = $item; }\n"
			"	private C() { b = 0; }\n"
			"	public ~C() { }\n"
			"	public method $m(): Item { new() }\n"
			"	private func f($a: const Item, b: Item): Item { b }\n"
			"}\n"
			"public class Item { }\n"
			"public class Sub: C { public prop z: int8 = 1i8; public Sub(): base(1i64, new()) { } }\n"
			"public struct S { x: int32; y: int8; }\n"
			"public func g(c: C) { }\n");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\n"
			"struct 0 1 S x:int32 y:int8\n"
			"class 0 1 C size=48\n"
			"  prop a 1 int8 flags=0 set=1 at=8\n"
			"  prop b 2 int64 flags=4 set=2 at=16\n"
			"  prop item 3 p.Item flags=1 set=3 at=24\n"
			"  prop s 4 int16 flags=2 set=4 at=0\n"
			"  prop t 5 int32 flags=6 set=5 at=0\n"
			"  prop acc 1 string16 flags=24 set=8 at=0\n"
			"  prop only 6 p.S flags=10 set=6 at=0\n"
			"  prop st 7 p.S flags=0 set=7 at=32\n"
			"  prop last 9 bool flags=0 set=9 at=40\n"
			"  new 1 (value:const int64,$item:p.Item)\n"
			"  new 8 ()\n"
			"  method 1 m():$p.Item\n"
			"  func 8 f($a:const p.Item,b:p.Item):p.Item\n"
			"class 0 1 Item size=8\n"
			"  new 1 ()\n"
			"class 0 1 Sub:p.C size=56\n"
			"  prop z 1 int8 flags=0 set=1 at=48\n"
			"  new 1 ()\n"
			"0 1 g(c:p.C)\n"), describe(readMetadata(directory.path() / L"a.dll")));

		// 自分ではクラスを宣言せず、別の DLL のクラスを使うだけの場合
		directory.write(L"c.y", "package c; using p; public func $h($i: Item): Item { $i }");
		compile(L"--target=dll -r a.dll c.y", directory);
		Assert::AreEqual(std::string("package c\nexternal a.dll p Item\n0 1 h($i:p.Item):$p.Item\n"), describe(readMetadata(directory.path() / L"c.dll")));

		// 別の DLL のクラスの継承
		directory.write(L"d.y", "package d; using p; public class E: Sub { public prop w: int8 = 1i8; }");
		compile(L"--target=dll -r a.dll d.y", directory);
		Assert::AreEqual(std::string("package d\nexternal a.dll p Sub\nclass 0 1 E:p.Sub size=64\n  prop w 1 int8 flags=0 set=1 at=56\n  new 1 ()\n"), describe(readMetadata(directory.path() / L"d.dll")));
	}

	/// <summary>COM インタフェースを記録し、別の DLL から参照できること。</summary>
	TEST_METHOD(ComInterfaces)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\n"
			"public struct S { a: int8; }\n"
			"public com interface J iid \"00112233-4455-6677-8899-AABBCCDDEEFF\" { public method second(s: S, n: const int32): S; internal method first(); }\n"
			"internal com interface I iid \"00112233-4455-6677-8899-aabbccddeef0\" { }\n"
			"public class C { public prop $j: J? = null; }\n");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\nstruct 0 1 S a:int8\n"
			"com 0 3 I 33221100554477668899aabbccddeef0\n"
			"com 0 1 J 33221100554477668899aabbccddeeff\n  method 1 second(s:p.S,n:const int32):p.S\n  method 3 first()\n"
			"class 0 1 C size=16\n  prop j 1 p.J? flags=1 set=1 at=8\n  new 1 ()\n"), describe(readMetadata(directory.path() / L"a.dll")));

		// 別の DLL の型を使うだけの場合は、以前と同じ形式
		directory.write(L"b.y", "package b; using p; public func f($j: J, k: J?) { }");
		compile(L"--target=dll -r a.dll b.y", directory);
		Assert::AreEqual(std::string("package b\nexternal a.dll p J\n0 1 f($j:p.J,k:p.J?)\n"), describe(readMetadata(directory.path() / L"b.dll")));
	}

	/// <summary>関数ポインタ型を記録すること。</summary>
	TEST_METHOD(FunctionPointers)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\n"
			"public struct S { q: Q?; }\n"
			"public com interface I iid \"00112233-4455-6677-8899-aabbccddeeff\" { }\n"
			"public Q: func(a: const int, s: S, b: Q): Q?;\n"
			"internal H: func();\n"
			"public class C { public prop q: Q? = null; }\n"
			"public func f(q: Q, a: array<Q?>): Q { q }\n");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\nstruct 0 1 S q:p.Q?\n"
			"com 0 1 I 33221100554477668899aabbccddeeff\n"
			"pointer 0 3 H()\n"
			"pointer 0 1 Q(a:const int32,s:p.S,b:p.Q):p.Q?\n"
			"class 0 1 C size=16\n  prop q 1 p.Q? flags=0 set=1 at=8\n  new 1 ()\n"
			"0 1 f(q:p.Q,a:array<p.Q?>):p.Q\n"), describe(readMetadata(directory.path() / L"a.dll")));

		// 別の DLL の型を使うだけの場合は、以前と同じ形式
		directory.write(L"b.y", "package b; using p; public func f(q: Q?) { }");
		compile(L"--target=dll -r a.dll b.y", directory);
		Assert::AreEqual(std::string("package b\nexternal a.dll p Q\n0 1 f(q:p.Q?)\n"), describe(readMetadata(directory.path() / L"b.dll")));
	}

	/// <summary>文字列型の所有者を記録すること。所有者がある場合だけ、以前のコンパイラでは読めない番号にする。</summary>
	TEST_METHOD(OwnedStrings)
	{
		const auto minorVersionOf = [](const std::string& source) {
			const TemporaryDirectory directory;
			directory.write(L"a.y", "package p; " + source);
			compile(L"--target=dll a.y", directory);
			return static_cast<int>(static_cast<uint8_t>(readMetadata(directory.path() / L"a.dll")[10]));
		};
		Assert::AreEqual(0, minorVersionOf("public func f(s: string): string { s } public class C { public prop s: string = null; } public func g(a: string[]) { }"));
		for (const char* source : { "public func f($s: string) { }", "internal func f($s: string) { }", "public func $f(): string { null }", "public func f(a: array<$string8>) { }",
			"public class C { public prop $s: string = null; }", "public class C { public static prop $s: string = null; }", "public class C { public method $m(): string { null } }", "public class C { public C($s: string) { } }" }) {
			Assert::AreEqual(3, minorVersionOf(source));
		}
	}

	/// <summary>インタフェースと、その実装、オーバーライドを記録すること。</summary>
	TEST_METHOD(Interfaces)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\n"
			"public interface J { }\n"
			"public interface I: J, K { method m($t: C, n: const int32): J; publicted prop x: int8; internal prop y: C { get; } protected prop z: int64 { get; set; } }\n"
			"internal interface Only { }\n"
			"public interface K { method k(); }\n"
			"public class C: I {\n"
			"	public prop head: int8 = 1i8;\n"
			"	public method m($t: C, n: const int32): J { this }\n"
			"	public method k() { }\n"
			"	publicted prop x: int8 = 2i8;\n"
			"	internal prop y: C { get { this } }\n"
			"	protected prop z: int64 = 3i64;\n"
			"}\n"
			"public class D: C, K, L { public override method k() { } publicted override prop x: int8 = 4i8; public prop last: int8 = 5i8; }\n"
			"public interface L { }\n");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\n"
			"interface 0 1 I:p.J,p.K\n"
			"  prop x 2 int8 flags=24 set=2 at=0\n"
			"  prop y 3 p.C flags=8 set=3 at=0\n"
			"  prop z 4 int64 flags=24 set=4 at=0\n"
			"  method 1 m($t:p.C,n:const int32):p.J\n"
			"interface 0 1 J\n"
			"interface 0 1 K\n"
			"  method 1 k()\n"
			"interface 0 1 L\n"
			"interface 0 3 Only\n"
			"class 0 1 C size=48 p.I@8 p.J@16 p.K@24\n"
			"  prop head 1 int8 flags=0 set=1 at=32\n"
			"  prop x 2 int8 flags=0 set=2 at=33\n"
			"  prop y 3 p.C flags=8 set=3 at=0\n"
			"  prop z 4 int64 flags=0 set=4 at=40\n"
			"  new 1 ()\n"
			"  method 1 m($t:p.C,n:const int32):p.J\n"
			"  method 1 k()\n"
			"class 0 1 D:p.C size=64 p.L@48\n"
			"  prop x 2 int8 flags=32 set=2 at=56\n"
			"  prop last 1 int8 flags=0 set=1 at=57\n"
			"  new 1 ()\n"
			"  override 1 k()\n"), describe(readMetadata(directory.path() / L"a.dll")));

		// 名前を書いていない、継承元のインタフェースも記録する
		directory.write(L"b.y", "package b; using p; public class E: I2 { public method k() { } } public interface I2: K { }");
		compile(L"--target=dll -r a.dll b.y", directory);
		Assert::AreEqual(std::string("package b\nexternal a.dll p K\ninterface 0 1 I2:p.K\nclass 0 1 E size=24 b.I2@8 p.K@16\n  new 1 ()\n  method 1 k()\n"),
			describe(readMetadata(directory.path() / L"b.dll")));
	}

	/// <summary>配列の型を記録し、宣言で使う場合だけバージョンを 4 にすること。</summary>
	TEST_METHOD(Arrays)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\npublic struct S { x: int8; }\n"
			"public class C { public prop $a: int[] = new(1); public prop $b: array<const S> = new(1); public C($n: string[]) { } public method $m(v: const bool[]): S[] { new(1) } }\n"
			"public interface I { method m(v: array<const char>); }\n");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\n"
			"struct 0 1 S x:int8\n"
			"interface 0 1 I\n"
			"  method 1 m(v:array<const char16>)\n"
			"class 0 1 C size=24\n"
			"  prop a 1 array<int32> flags=1 set=1 at=8\n"
			"  prop b 1 array<const p.S> flags=1 set=1 at=16\n"
			"  new 1 ($n:array<string16>)\n"
			"  method 1 m(v:const array<bool>):$array<p.S>\n"), describe(readMetadata(directory.path() / L"a.dll")));

		// 別の DLL の型の要素
		directory.write(L"b.y", "package b; using p; public func f(v: array<const S>): S[] { f(v) }");
		compile(L"--target=dll -r a.dll b.y", directory);
		Assert::AreEqual(std::string("package b\nexternal a.dll p S\n0 1 f(v:array<const p.S>):array<p.S>\n"), describe(readMetadata(directory.path() / L"b.dll")));

		// オブジェクトの配列
		directory.write(L"d.y", "package d; using p; public interface J { } public func f(v: array<$C>, w: array<const $I>, j: array<$J>): array<$J> { j }");
		compile(L"--target=dll -r a.dll d.y", directory);
		Assert::AreEqual(std::string("package d\nexternal a.dll p C\nexternal a.dll p I\ninterface 0 1 J\n0 1 f(v:array<$p.C>,w:array<const $p.I>,j:array<$d.J>):array<$d.J>\n"),
			describe(readMetadata(directory.path() / L"d.dll")));

		// 関数の本体だけで使う場合は、今までと同じ
		directory.write(L"c.y", "package c; public func f(): int32 { const $a: int32[] = [1]; a[0] }");
		compile(L"--target=dll c.y", directory);
		Assert::AreEqual(std::string("package c\n0 1 f():int32\n"), describe(readMetadata(directory.path() / L"c.dll")));
	}

	/// <summary>null を許す型を記録し、宣言で使う場合だけバージョンを 5 にすること。</summary>
	TEST_METHOD(NullableTypes)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\n"
			"public class C { public prop $next: C? = null; public prop $a: array<$C?> = new(1); public C(c: C?, v: int[]?) { } public C($v: array<const $C?>) { } public method $m(v: const array<$C?>?): C? { null } }\n"
			"public interface I { prop x: I?; }\npublic func f(s: string): bool[]? { null }\n");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\n"
			"interface 0 1 I\n"
			"  prop x 1 p.I? flags=24 set=1 at=0\n"
			"class 0 1 C size=24\n"
			"  prop next 1 p.C? flags=1 set=1 at=8\n"
			"  prop a 1 array<$p.C?> flags=1 set=1 at=16\n"
			"  new 1 (c:p.C?,v:array<int32>?)\n"
			"  new 1 ($v:array<const $p.C?>)\n"
			"  method 1 m(v:const array<$p.C?>?):$p.C?\n"
			"0 1 f(s:string16):array<bool>?\n"), describe(readMetadata(directory.path() / L"a.dll")));

		// 別の DLL の型の名前には「?」を付けない
		directory.write(L"b.y", "package b; using p; public func f(v: C?): array<$I?>? { null }");
		compile(L"--target=dll -r a.dll b.y", directory);
		Assert::AreEqual(std::string("package b\nexternal a.dll p C\nexternal a.dll p I\n0 1 f(v:p.C?):array<$p.I?>?\n"), describe(readMetadata(directory.path() / L"b.dll")));

		// 関数の本体だけで使う場合は、今までと同じ
		directory.write(L"c.y", "package c; internal class C { } public func f(s: string): bool { const $c: C? = null; const $a: array<$C?>? = null; c is null && s is null }");
		compile(L"--target=dll c.y", directory);
		Assert::IsTrue(describe(readMetadata(directory.path() / L"c.dll")).ends_with("0 1 f(s:string16):bool\n"));
	}

	/// <summary>エイリアスは、オプションを適用した後の実際の型で記録すること。</summary>
	TEST_METHOD(Aliases)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func f(a: int, b: uint, c: char, d: string): int { a }");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\n0 1 f(a:int32,b:uint32,c:char16,d:string16):int32\n"), describe(readMetadata(directory.path() / L"a.dll")));
		compile(L"--target=dll --int-type=int64 --char-type=char32 --string-type=string8 a.y", directory);
		Assert::AreEqual(std::string("package p\n0 1 f(a:int64,b:uint64,c:char32,d:string8):int64\n"), describe(readMetadata(directory.path() / L"a.dll")));
	}

	/// <summary>オブジェクトファイルを再利用する場合も、変更した宣言を記録すること。</summary>
	TEST_METHOD(Incremental)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func f(a: int32) { }");
		compile(L"--target=dll a.y", directory);
		// 引数の名前と const は機械語に影響しない
		directory.write(L"a.y", "package p; public func f(renamed: const int32) { }");
		compile(L"--target=dll a.y", directory);
		Assert::AreEqual(std::string("package p\n0 1 f(renamed:const int32)\n"), describe(readMetadata(directory.path() / L"a.dll")));
	}

	/// <summary>引数の数は 65535 個まで記録でき、超える場合は出力しないこと。</summary>
	TEST_METHOD(TooManyParameters)
	{
		std::string parameters = "a0: int8";
		for (int i = 1; i < 65536; ++i) parameters += ",a" + std::to_string(i) + ":int8";
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; internal func f(" + parameters + ") { }");
		const ProcessResult result = runCompiler(L"--target=dll a.y", directory);
		Assert::AreEqual(3, result.exitCode);
		Assert::IsTrue(result.error.starts_with("yc: error: "));
		Assert::IsFalse(std::filesystem::exists(directory.path() / L"a.dll"));
	}
};

} // namespace yc_tests
