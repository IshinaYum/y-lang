// exception_tests.cpp : 例外処理のテスト
#include "pch.h"

#include <fstream>
#include <iterator>
#include <string>

#include <CppUnitTest.h>

#include "test_support.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

// 捕捉されない例外で異常終了した場合の終了コード
constexpr int uncaughtExitCode = static_cast<int>(0xE0594C58);

/// <summary>破棄の順序を記録するクラスと、例外を送出する関数。expect は、記録が期待と違う場合に、番号を終了コードにする。</summary>
constexpr const char* declarations =
	"package t; using system;\n"
	"import \"kernel32.dll\" { internal func ExitProcess(code: uint32); internal func CreateThread(a: handle, size: uint64, start: handle, parameter: handle, flags: uint32, id: handle): handle;\n"
	"	internal func WaitForSingleObject(h: handle, time: uint32): uint32; internal func EnumSystemCodePagesW(callback: handle, flags: uint32): int32; }\n"
	"internal class Log { public static prop order: uint64 = 0u64; }\n"
	"internal func log(n: uint32) { Log.order = Log.order * 10u64 + cast<uint64>(n); }\n"
	"internal func expect(number: uint32, order: uint64) { if (Log.order != order) { ExitProcess(number); } Log.order = 0u64; }\n"
	"internal class T { public readonly prop id: uint32; public T(id: uint32) { this.id = id; } public ~T() { log(id); } }\n"
	"public class A: Exception { public readonly prop code: uint32; public A(code: uint32): base(\"A\"u16) { this.code = code; } public ~A() { log(8u32); } }\n"
	"public class B: A { public B(code: uint32): base(code) { } }\n"
	"public class C: Exception { public C() { } }\n"
	"internal func raise(n: uint32): uint32 {\n"
	"	const $t: T = new(1u32);\n"
	"	if (n == 1u32) { throw<A> new(5u32); }\n"
	"	if (n == 2u32) { throw<B> new(6u32); }\n"
	"	if (n == 3u32) { throw<C> new(); }\n"
	"	n\n"
	"}\n"
	"internal func $make(id: uint32): T { new(id) }\n"
	"internal func take($a: T, n: uint32) { log(n); }\n";

/// <summary>UTF-8 を UTF-16 に変換する。</summary>
std::wstring widen(const std::string& text)
{
	std::wstring result(text.size(), L'\0');
	result.resize(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), static_cast<int>(result.size())));
	return result;
}

/// <summary>コンパイルする。失敗した場合はテストを失敗させる。</summary>
void compile(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	// 警告は許す
	Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
}

/// <summary>-O0、-O2、-O2 と -g でコンパイルして実行し、どれも期待する終了コードになることを確認する。</summary>
/// <param name="expected">期待する終了コード。</param>
/// <param name="source">declarations に続ける宣言。</param>
/// <param name="body">entrypoint の本体。末尾の 0 は加える。</param>
void assertRun(int expected, const std::string& source, const std::string& body)
{
	for (const wchar_t* options : { L"-O0", L"-O2", L"-O0 -g", L"-O2 -g" }) {
		const TemporaryDirectory directory;
		directory.write(L"main.y", declarations + source + "public func entrypoint(): int32 {\n" + body + "\n\t0\n}\n");
		compile(std::wstring(options) + L" main.y", directory);
		Assert::AreEqual(expected, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, (std::wstring(options) + L" " + widen(body)).c_str());
	}
}

} // namespace

/// <summary>例外処理のテスト。</summary>
TEST_CLASS(ExceptionTests)
{
public:
	/// <summary>catch の選択、基底クラスでの捕捉、所有者の破棄の順序。</summary>
	TEST_METHOD(Catch)
	{
		assertRun(0, "internal func select(n: uint32) {\n"
			"	const $a: T = new(2u32);\n"
			"	try { const $b: T = new(3u32); raise(n); log(7u32); }\n"
			"	catch (e: B) { const $c: T = new(4u32); log(e.code); }\n"
			"	catch (e: A) { log(e.code); if (e.message != \"A\"u16) { log(0u32); } }\n"
			"	catch { log(9u32); }\n"
			"}\n",
			"	select(0u32); expect(1u32, 1732u64);\n"
			"	select(1u32); expect(2u32, 13582u64);\n"
			"	select(2u32); expect(3u32, 136482u64);\n"
			"	select(3u32); expect(4u32, 1392u64);\n"
			// 例外オブジェクトの所有権の移動
			"	var $kept: A? = null;\n"
			"	try { raise(1u32); } catch ($e: A) { kept = $e; }\n"
			"	expect(5u32, 1u64);\n"
			"	kept = null;\n"
			"	expect(6u32, 8u64);\n"
			"	const $own: C = new();\n"
			"	try { throw $own; } catch (e: C) { if (e.message is null) { log(3u32); } }\n"
			"	expect(7u32, 3u64);");
	}

	/// <summary>再送出と、入れ子の try。</summary>
	TEST_METHOD(Rethrow)
	{
		assertRun(0, "",
			"	try { try { raise(2u32); } catch (e: A) { const $t: T = new(2u32); throw; } } catch (e: B) { log(e.code); }\n"
			"	expect(1u32, 1268u64);\n"
			"	try { try { raise(1u32); } catch ($e: A) { throw $e; } finally { log(4u32); } } catch { log(3u32); }\n"
			"	expect(2u32, 1438u64);\n"
			// catch の中で発生した例外は、同じ try では捕捉しない
			"	try { try { raise(1u32); } catch (e: A) { raise(3u32); } catch { log(9u32); } } catch (e: C) { log(2u32); }\n"
			"	expect(3u32, 1182u64);\n"
			"	try { raise(1u32); } catch (e: A) { try { throw; } catch (f: Exception) { log(2u32); } log(3u32); }\n"
			"	expect(4u32, 1283u64);\n"
			"	try { raise(3u32); } catch { try { raise(1u32); } catch { log(2u32); } log(3u32); }\n"
			"	expect(5u32, 11283u64);");
	}

	/// <summary>finally を、どの方法で抜ける場合にも 1 回だけ実行すること。</summary>
	TEST_METHOD(Finally)
	{
		assertRun(0, "internal func leave(n: int32): int32 {\n"
			"	var a: int32 = 1;\n"
			"	const $t: T = new(2u32);\n"
			"	try { const $b: T = new(3u32); if (n == 0) { return a; } if (n == 1) { raise(1u32); } } catch { return a + 1; } finally { a = 9; log(4u32); }\n"
			"	a\n"
			"}\n"
			"internal func loops() {\n"
			"	var i: int32 = 0;\n"
			"	loop {\n"
			"		const $t: T = new(1u32);\n"
			"		try { ++i; if (i == 1) { continue; } if (i == 3) { break; } raise(3u32); } catch { log(2u32); } finally { log(3u32); try { raise(3u32); } catch { log(4u32); } finally { log(5u32); } }\n"
			"	}\n"
			"}\n"
			"internal struct S { a: int64; b: int64; c: int64; }\n"
			"internal func large(): S { var s: S = { a = 1i64, b = 2i64, c = 3i64 }; try { return s; } finally { s.a = 9i64; log(1u32); } }\n",
			"	if (leave(0) != 1) { return 1; } expect(2u32, 342u64);\n"
			"	if (leave(1) != 2) { return 3; } expect(4u32, 13842u64);\n"
			"	if (leave(2) != 9) { return 5; } expect(6u32, 342u64);\n"
			"	loops(); expect(7u32, 31451123145131451u64);\n"
			"	if (large().a != 1i64) { return 8; } expect(9u32, 1u64);");
	}

	/// <summary>finally で発生した例外が、発生中の例外を置き換えること。元の例外も 1 回だけ破棄すること。</summary>
	TEST_METHOD(Replace)
	{
		assertRun(0, "internal func always() { try { raise(1u32); } finally { throw<C> new(); } }\n"
			"internal func inner() { try { always(); } catch (e: C) { log(7u32); } }\n",
			// finally が必ず例外を送出する場合も、-O2 で外側の catch とつながっていること
			"	try { always(); } catch (e: C) { log(2u32); } catch (e: A) { log(9u32); }\n"
			"	expect(1u32, 182u64);\n"
			// 元の例外の行き先だった try より内側で、置き換えた例外を捕捉する場合
			"	try { inner(); log(3u32); } catch (e: A) { log(9u32); }\n"
			"	expect(2u32, 1738u64);\n"
			// 同じ try の中で 2 回置き換える場合。1 つ目の例外は、2 つ目の例外の判定のときに破棄する
			"	try { inner(); inner(); } catch (e: A) { log(9u32); }\n"
			"	expect(3u32, 178178u64);\n"
			"	try { try { raise(1u32); } finally { try { raise(3u32); } catch { log(2u32); } } } catch (e: A) { log(3u32); }\n"
			"	expect(4u32, 11238u64);");
	}

	/// <summary>try の値と、受け渡す前の値の破棄。</summary>
	TEST_METHOD(Value)
	{
		assertRun(0, "internal interface I { method id(): uint32; }\n"
			"internal class D: I { public method id(): uint32 { 7u32 } public ~D() { log(7u32); } }\n"
			"internal func parse(n: uint32): uint32 { try { raise(n) } catch (e: A) { return e.code; } finally { log(2u32); } }\n"
			"internal func $give(n: uint32): T { try { return new(3u32); } finally { raise(n); } }\n"
			"internal func $pass($t: T): T { try { $t } finally { log(6u32); } }\n",
			"	if (parse(4u32) + try { 3u32 } finally { log(9u32); } != 7u32) { return 1; } expect(2u32, 129u64);\n"
			"	if (parse(1u32) != 5u32) { return 3; } expect(4u32, 182u64);\n"
			"	if (true) { const $t: T = $give(0u32); log(4u32); } expect(5u32, 143u64);\n"
			"	try { const $t: T = $give(3u32); } catch { log(4u32); } expect(6u32, 134u64);\n"
			"	try { const $t: T = try { new(3u32) } finally { raise(3u32); }; } catch { log(4u32); } expect(7u32, 134u64);\n"
			"	try { const $i: I = try { const $d: D = new(); $d } finally { raise(3u32); }; } catch { log(4u32); } expect(8u32, 174u64);\n"
			"	if (true) { const $t: T = $pass(new(5u32)); log(t.id); } expect(9u32, 655u64);");
	}

	/// <summary>式の途中で例外が発生した場合の破棄。</summary>
	TEST_METHOD(Temporaries)
	{
		assertRun(0, "internal class P { public prop $t: T = new(2u32); public prop n: int32 = 8; }\n",
			// 評価済みの引数
			"	try { take(new(3u32), raise(3u32)); } catch { log(4u32); } expect(1u32, 134u64);\n"
			"	take(new(3u32), raise(5u32)); expect(2u32, 153u64);\n"
			"	try { log(make(3u32).id + raise(3u32)); } catch { log(4u32); } expect(3u32, 134u64);\n"
			// 代入の右側で発生した場合は、左側が変わらない
			"	const $p: P = new();\n"
			"	try { p.t = new(raise(3u32)); } catch { log(p.t.id); } expect(4u32, 12u64);\n"
			"	try { p.n /= cast<int32>(raise(0u32)); } catch (e: DivideByZeroException) { log(cast<uint32>(p.n)); } expect(5u32, 18u64);\n"
			"	try { p.n %= cast<int32>(raise(0u32)); } catch (e: DivideByZeroException) { log(cast<uint32>(p.n)); } expect(7u32, 18u64);\n"
			// 剰余の左側で作った一時的なオブジェクトも破棄すること
			"	try { log(make(3u32).id % raise(0u32)); } catch (e: DivideByZeroException) { log(4u32); } expect(8u32, 134u64);\n"
			// 評価されなかった一時的なオブジェクトを、次の繰り返しで破棄しないこと
			"	var i: int32 = 0;\n"
			"	while (i < 3) { ++i; try { if (i == 1 && make(3u32).id + raise(3u32) == 0u32 || i == 3) { log(5u32); } } catch { log(4u32); } }\n"
			"	expect(6u32, 1345u64);");
	}

	/// <summary>コンストラクタと、配列の生成の途中で例外が発生した場合。</summary>
	TEST_METHOD(Construction)
	{
		assertRun(0, "internal class Base { protected prop $a: T = new(2u32); public Base(n: uint32) { raise(n); } public ~Base() { log(9u32); } }\n"
			"internal class Derived: Base {\n"
			"	private prop $b: T = new(3u32); private prop $c: T; private prop $d: T;\n"
			"	public Derived(first: uint32, second: uint32, $t: T): base(first) { c = new(4u32); const $l: T = new(5u32); raise(second); d = $t; }\n"
			"	public ~Derived() { log(7u32); }\n"
			"}\n"
			"internal class Count { public static prop n: uint32 = 0u32; }\n"
			"internal class Item { private prop id: uint32; public Item() { Count.n = Count.n + 1u32; if (Count.n == 3u32) { raise(3u32); } id = Count.n; } public ~Item() { log(id); } }\n"
			"internal func $second(): T { raise(3u32); new(6u32) }\n",
			"	if (true) { const $d: Derived = new(0u32, 0u32, new(6u32)); } expect(1u32, 115764392u64);\n"
			"	try { const $d: Derived = new(3u32, 0u32, new(6u32)); } catch { log(0u32); } expect(2u32, 1260u64);\n"
			"	try { const $d: Derived = new(0u32, 3u32, new(6u32)); } catch { log(0u32); } expect(3u32, 115643920u64);\n"
			"	try { const $a: array<$Item> = new(5); } catch { log(0u32); } expect(4u32, 1210u64);\n"
			"	try { const $a: array<$T> = [new(4u32), new(5u32), $second()]; } catch { log(0u32); } expect(5u32, 1540u64);");
	}

	/// <summary>実行時の検査で送出する例外を、種類ごとに捕捉できること。</summary>
	TEST_METHOD(Checks)
	{
		assertRun(0, "internal class V { public static prop zero: int32 = 0; public static prop minus: int32 = -1; public static prop minimum: int32 = -2147483648; public static prop big: double = 1e20;\n"
			"	public static prop huge: int64 = 4611686018427387904i64; public static prop large: int64 = 35184372088832i64; }\n"
			"internal func run(n: int32): uint32 {\n"
			"	const $a: array<int32> = new(3);\n"
			"	try {\n"
			"		if (n == 0) { a[V.minus]; }\n"
			"		if (n == 1) { a[3] = 1; }\n"
			"		if (n == 2) { const $b: array<int32> = new(V.minus); }\n"
			"		if (n == 3) { 1 / V.zero; }\n"
			"		if (n == 4) { V.minimum / V.minus; }\n"
			"		if (n == 5) { cast<int32>(V.big); }\n"
			"		if (n == 6) { const $b: array<int32> = new(V.huge); }\n"
			"		if (n == 7) { const $b: array<int8> = new(V.large); }\n"
			"	} catch (e: IndexOutOfRangeException) { return 1u32; } catch (e: ArgumentException) { return 2u32; } catch (e: DivideByZeroException) { return 3u32; }\n"
			"	catch (e: OverflowException) { return 4u32; } catch (e: OutOfMemoryException) { return 5u32; }\n"
			"	0u32\n"
			"}\n",
			"	for (var i = 0; i < 9; ++i) { log(run(i)); } expect(1u32, 112344550u64);");
	}

	/// <summary>捕捉されない例外と、例外を外に出さない境界では、finally と破棄を実行せずに異常終了すること。</summary>
	TEST_METHOD(Uncaught)
	{
		const std::string source = "internal class Quit { public ~Quit() { ExitProcess(77u32); } }\n"
			"internal class Bad { public ~Bad() { raise(3u32); } }\n"
			"internal class Sub: Bad { private prop $b: Quit = new(); public Sub() { } }\n"
			"internal class Safe { public ~Safe() { try { raise(3u32); } catch { log(2u32); } } }\n"
			"internal func callback(name: handle): int32 { raise(3u32); 0 }\n"
			"internal func worker(parameter: handle): uint32 { try { raise(3u32); } finally { ExitProcess(78u32); } 0u32 }\n"
			"import \"kernel32.dll\" { internal func RtlZeroMemory(address: handle, size: uint64); internal func RaiseException(code: uint32, flags: uint32, count: uint32, arguments: handle); }\n";
		for (const char* body : {
			"	const $q: Quit = new(); throw<Exception> new();",
			"	const $q: Quit = new(); try { raise(1u32); } catch (e: C) { return 1; } finally { ExitProcess(78u32); }",
			"	const $q: Quit = new(); const $a: array<int32> = new(1); a[1];",
			"	const $q: Quit = new(); try { const $b: Bad = new(); } catch { return 1; }",
			"	const $q: Quit = new(); try { const $b: Bad = new(); raise(1u32); } catch { return 1; }",
			"	const $q: Quit = new(); try { EnumSystemCodePagesW(cast<handle>(addressof(callback)), 1u32); } catch { return 1; }",
			"	const $q: Quit = new(); const $n: array<uint64> = new(1); WaitForSingleObject(CreateThread(cast<handle>(0u64), 0u64, cast<handle>(addressof(worker)), cast<handle>(0u64), 0u32, n.handle), 10000u32); return 2;",
			}) {
			assertRun(uncaughtExitCode, source, body);
		}
		// ウィンドウプロシージャ。-3 はメッセージ専用のウィンドウ、-4 は GWLP_WNDPROC
		const std::string window = source + "import \"user32.dll\" { internal func CreateWindowExW(e: uint32, c: string16, n: string16, s: uint32, x: int32, y: int32, w: int32, h: int32, parent: handle, menu: handle, module: handle, p: handle): handle;\n"
			"	internal func SetWindowLongPtrW(window: handle, index: int32, value: handle): handle; internal func SendMessageW(window: handle, message: uint32, w: uint64, l: uint64): uint64; }\n"
			"internal func procedure(window: handle, message: uint32, w: uint64, l: uint64): uint64 { if (message == 1024u32) { try { raise(cast<uint32>(w)); } catch (e: A) { return 7u64; } } 0u64 }\n"
			"internal func send(w: uint64): uint64 { const none = cast<handle>(0u64); const window = CreateWindowExW(0u32, \"STATIC\"u16, null, 0u32, 0, 0, 0, 0, cast<handle>(-3i64), none, none, none);\n"
			"	SetWindowLongPtrW(window, -4, cast<handle>(addressof(procedure))); SendMessageW(window, 1024u32, w, 0u64) }\n";
		assertRun(0, window, "	if (send(1u64) != 7u64) { return 1; }");
		assertRun(uncaughtExitCode, window, "	const $q: Quit = new(); try { send(3u64); } catch { return 1; }");
		// y-lang のものではない例外は捕捉しない。同じ名前の関数を、プログラムがインポートしていてもよい
		assertRun(static_cast<int>(0xC0000005), source, "	try { RtlZeroMemory(cast<handle>(8u64), 8u64); } catch { return 1; }");
		assertRun(static_cast<int>(0xE06D7363), source, "	try { RaiseException(3765269347u32, 1u32, 0u32, cast<handle>(0u64)); } catch { return 1; }");
		// デストラクタの中で捕捉する場合は、外に出ない。元の例外の処理中でも同じ
		assertRun(0, source, "	try { const $s: Safe = new(); raise(1u32); } catch (e: A) { log(3u32); }\n	expect(1u32, 11238u64);");
	}

	/// <summary>関数ポインタを通した呼び出しから、例外が伝わらずに異常終了すること。呼び出された関数の中では捕捉できること。</summary>
	TEST_METHOD(FunctionPointers)
	{
		const std::string source = "internal RAISE: func(n: uint32): uint32;\n"
			"internal class Quit { public ~Quit() { ExitProcess(77u32); } }\n"
			"internal func safe(n: uint32): uint32 { try { raise(n) } catch (e: A) { return e.code + 40u32; } catch { return 1u32; } }\n"
			"internal func nested(n: uint32): uint32 { const $t: T = new(n); const r: RAISE = addressof(safe); r(n) }\n";
		assertRun(0, source, "	const s: RAISE = addressof(safe); if (s(1u32) != 45u32) { return 1; } Log.order = 0u64;\n"
			"	const n: RAISE = addressof(nested); if (n(1u32) != 45u32) { return 2; }\n"
			// 引数で送出した例外は、呼び出す側に伝わる
			"	try { s(raise(1u32)); return 3; } catch (e: A) { }");
		assertRun(uncaughtExitCode, source, "	const $q: Quit = new(); const r: RAISE = addressof(raise); try { r(1u32); } catch { return 1; } finally { ExitProcess(78u32); }");

		// 別の DLL の関数を指す場合
		for (const wchar_t* options : { L"-O0", L"-O2" }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", "package lib; using system; public F: func(n: int32): int32; public func fail(n: int32): int32 { if (n == 1) { throw<Exception> new(); } n } public func get(): F { addressof(fail) }");
			compile(std::wstring(options) + L" --target=dll lib.y", directory);
			for (const std::string pointer : { "addressof(fail)", "get()" }) {
				directory.write(L"main.y", "package app; using lib; public func entrypoint(): int32 { const f: F = " + pointer + "; if (f(7) != 7) { return 1; } try { f(1); return 2; } catch { return 3; } }");
				compile(std::wstring(options) + L" -r lib.dll main.y", directory);
				Assert::AreEqual(uncaughtExitCode, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, options);
			}
		}
	}

	/// <summary>DLL をまたいで、例外が伝わり、同じクラスとして捕捉できること。</summary>
	TEST_METHOD(Libraries)
	{
		for (const wchar_t* options : { L"-O0", L"-O2" }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", "package lib; using system;\n"
				"public class LibException: Exception { public readonly prop code: int32; public prop $owned: Item; public LibException(code: int32): base(\"lib\"u16) { this.code = code; owned = new(); } }\n"
				"public class Item { public static prop count: int32 = 0; public Item() { ++Item.count; } public ~Item() { --Item.count; } }\n"
				"internal class Hidden: LibException { public Hidden(): base(9) { } }\n"
				"public func fail(n: int32): int32 {\n"
				"	const $i: Item = new();\n"
				"	if (n == 1) { throw<LibException> new(5); }\n"
				"	if (n == 2) { throw<Hidden> new(); }\n"
				"	if (n == 3) { throw<ArgumentException> new(\"x\"u16); }\n"
				"	10 / n\n"
				"}\n"
				"public interface Action { method run(); }\n"
				"public func invoke(action: Action): int32 { try { action.run(); } catch (e: LibException) { return e.code; } catch (e: ArgumentException) { return 8; } 0 }\n"
				"public func $create(): Exception { new(\"made\"u16) }\n"
				"public func rethrow($e: Exception) { throw $e; }\n");
			directory.write(L"main.y", "package app; using system; using lib;\n"
				"public class Mine: LibException { public Mine(): base(6) { } }\n"
				"internal class Thrower: Action { private prop n: int32; public Thrower(n: int32) { this.n = n; } public method run() { if (n == 0) { throw<Mine> new(); } if (n == 1) { throw<ArgumentException> new(); } throw<OverflowException> new(); } }\n"
				"internal func run(n: int32): int32 {\n"
				"	try { return fail(n); } catch (e: LibException) { if (e.message != \"lib\"u16) { return 99; } return e.code; } catch (e: ArgumentException) { return 7; } catch (e: DivideByZeroException) { return 3; }\n"
				"}\n"
				"public func entrypoint(): int32 {\n"
				"	if (run(5) != 2) { return 1; } if (run(1) != 5) { return 2; } if (run(2) != 9) { return 3; } if (run(3) != 7) { return 4; } if (run(0) != 3) { return 5; }\n"
				"	const $a: Thrower = new(0); if (invoke(a) != 6) { return 6; }\n"
				"	const $b: Thrower = new(1); if (invoke(b) != 8) { return 7; }\n"
				"	const $c: Thrower = new(2); try { invoke(c); return 8; } catch (e: OverflowException) { }\n"
				"	try { rethrow($create()); return 9; } catch (e: Exception) { if (e.message != \"made\"u16) { return 10; } }\n"
				"	if (Item.count != 0) { return 11; }\n"
				"	0\n"
				"}\n");
			compile(std::wstring(options) + L" --target=dll lib.y", directory);
			compile(std::wstring(options) + L" -r lib.dll main.y", directory);
			Assert::AreEqual(0, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, options);

			// 参照する DLL の例外だけを使う場合も、境界があること
			directory.write(L"small.y", "package app; using lib; public func entrypoint(): int32 { fail(1) }");
			compile(std::wstring(options) + L" -r lib.dll small.y", directory);
			Assert::AreEqual(uncaughtExitCode, runProcess(directory.path() / L"small.exe", L"", directory).exitCode, options);
		}
	}

	/// <summary>複数のソースに分かれている場合。addressof は、どのソースでも同じアドレスを返すこと。</summary>
	TEST_METHOD(Sources)
	{
		for (const wchar_t* options : { L"-O0", L"-O2" }) {
			const TemporaryDirectory directory;
			directory.write(L"a.y", "package a; using system; public class E: Exception { public E() { } } public func f(n: int32): int32 { if (n == 1) { throw<E> new(); } 1 / n }\n"
				"public func address(): handle { cast<handle>(addressof(g)) } public func g(n: int32): int32 { f(n) }\n");
			directory.write(L"main.y", "package m; using a; using system;\n"
				"internal class F: E { public F() { } }\n"
				"public func entrypoint(): int32 {\n"
				"	try { f(1); return 1; } catch (e: F) { return 2; } catch (e: E) { }\n"
				"	try { throw<F> new(); } catch (e: E) { }\n"
				"	try { f(0); return 3; } catch (e: DivideByZeroException) { }\n"
				"	if (address() != cast<handle>(addressof(g))) { return 4; }\n"
				"	0\n"
				"}\n");
			compile(std::wstring(options) + L" main.y a.y", directory);
			Assert::AreEqual(0, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, options);
		}
	}

	/// <summary>例外を使わないプログラムは、例外処理の関数をインポートしないこと。</summary>
	TEST_METHOD(Imports)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package a; public func entrypoint(): int32 { 1 + 2 }");
		directory.write(L"b.y", "package b; internal func f(n: int32): int32 { 7 / n } public func entrypoint(): int32 { f(1) - 7 }");
		compile(L"a.y", directory);
		compile(L"b.y", directory);
		const auto imports = [&](const wchar_t* name) {
			std::ifstream file(directory.path() / name, std::ios::binary);
			const std::string content{ std::istreambuf_iterator<char>(file), {} };
			return content.find("RaiseException") != std::string::npos;
		};
		Assert::IsFalse(imports(L"a.exe"));
		Assert::IsTrue(imports(L"b.exe"));
		Assert::AreEqual(3, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
		Assert::AreEqual(0, runProcess(directory.path() / L"b.exe", L"", directory).exitCode);
	}
};

} // namespace yc_tests
