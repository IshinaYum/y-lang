// code_tests.cpp : コンパイルしたプログラムの動作のテスト
#include "pch.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <type_traits>

#include <unknwn.h>

#include <CppUnitTest.h>

#include "source_files.h"
#include "test_support.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

// 捕捉されない例外で異常終了した場合の終了コード
constexpr int uncaughtExitCode = static_cast<int>(0xE0594C58);

/// <summary>UTF-8 を UTF-16 に変換する。</summary>
std::wstring widen(const std::string& text)
{
	std::wstring result(text.size(), L'\0');
	result.resize(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), static_cast<int>(result.size())));
	return result;
}

/// <summary>コンパイルする。失敗した場合はテストを失敗させる。</summary>
std::filesystem::path compile(const TemporaryDirectory& directory, const std::string& source, bool optimize)
{
	directory.write(L"main.y", source);
	const ProcessResult result = runCompiler(optimize ? L"-O2 main.y" : L"-O0 main.y", directory);
	// 警告は許す
	Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
	return directory.path() / L"main.exe";
}

/// <summary>-O0 と -O2 の両方でコンパイルして実行し、どちらも期待する終了コードになることを確認する。</summary>
void assertExitCode(int expected, const std::string& source)
{
	for (const bool optimize : { false, true }) {
		const TemporaryDirectory directory;
		const int exitCode = runProcess(compile(directory, source, optimize), L"", directory).exitCode;
		Assert::AreEqual(expected, exitCode, optimize ? L"-O2" : L"-O0");
	}
}

/// <summary>検査の番号を付けながら、検査を並べたプログラムを作る。</summary>
/// <remarks>
/// プログラムは、成り立たない最初の検査の番号を終了コードにする。すべて成り立つ場合は 0。
/// </remarks>
class CheckProgram {
public:
	/// <summary>検査の前に置く、関数などの宣言を指定して作る。</summary>
	/// <param name="usings">使うパッケージの宣言。</param>
	explicit CheckProgram(std::string declarations = "", std::string usings = "") : declarations_(std::move(declarations)), usings_(std::move(usings))
	{
	}

	/// <summary>検査の前に置く宣言を追加する。</summary>
	void declare(const std::string& text)
	{
		declarations_ += text;
	}

	/// <summary>検査ではない文を追加する。</summary>
	void statement(const std::string& text)
	{
		body_ += "\t" + text + "\n";
	}

	/// <summary>式が true になることの検査を追加する。</summary>
	void check(const std::string& condition)
	{
		conditions_.push_back(condition);
		body_ += "\tcheck(" + std::to_string(conditions_.size()) + "u32, " + condition + ");\n";
		// 1 つの関数が大きくなりすぎると、-O2 の時間が増える
		if (++count_ == 200 && isSplittable_) nextFunction();
	}

	/// <summary>検査を複数の関数に分けてよいことを指定する。文が変数を宣言しない場合だけ使える。</summary>
	void allowSplit()
	{
		isSplittable_ = true;
	}

	/// <summary>ここまでの文を 1 つの関数にする。</summary>
	void nextFunction()
	{
		functions_ += "internal func part" + std::to_string(functionCount_++) + "() {\n" + body_ + "}\n";
		body_.clear();
		count_ = 0;
	}

	/// <summary>コンパイルして実行し、すべての検査が成り立つことを確認する。</summary>
	void run()
	{
		nextFunction();
		std::string source = "package t;\n" + usings_ +
			"import \"kernel32.dll\" {\n"
			"	internal func ExitProcess(code: uint32);\n"
			"	internal func MulDiv(a: int32, b: int32, c: int32): int32;\n"
			"}\n"
			"internal func one(): int32 { MulDiv(1, 1, 1) }\n"
			"internal func check(number: uint32, ok: bool) { if (!ok) { ExitProcess(number); } }\n";
		source += declarations_ + "\n" + functions_ + "public func entrypoint(): int32 {\n";
		for (int i = 0; i < functionCount_; ++i) source += "\tpart" + std::to_string(i) + "();\n";
		source += "\t0\n}\n";

		for (const bool optimize : { false, true }) {
			const TemporaryDirectory directory;
			const int exitCode = runProcess(compile(directory, source, optimize), L"", directory).exitCode;
			if (exitCode == 0) continue;
			const std::string failed = exitCode > 0 && static_cast<size_t>(exitCode) <= conditions_.size() ? conditions_[exitCode - 1] : "異常終了";
			Assert::Fail((std::wstring(optimize ? L"-O2 " : L"-O0 ") + std::to_wstring(exitCode) + L": " + widen(failed)).c_str());
		}
	}

private:
	std::string declarations_;
	std::string usings_;
	std::string functions_;
	std::string body_;
	std::vector<std::string> conditions_;
	int functionCount_ = 0;
	int count_ = 0;
	bool isSplittable_ = false;
};

/// <summary>破棄の順序を記録するクラスと、所有権を受け渡しする関数。</summary>
constexpr const char* traceDeclarations =
	"internal class Log { public static prop order: uint64 = 0u64; public static prop live: int32 = 0; }\n"
	"internal func log(n: uint32) { Log.order = Log.order * 10u64 + cast<uint64>(n); }\n"
	"internal class T {\n"
	"	public readonly prop id: uint32;\n"
	"	public T(id: uint32) { this.id = id; ++Log.live; }\n"
	"	public ~T() { log(id); --Log.live; }\n"
	"}\n"
	"internal class Pair {\n"
	"	public prop $first: T = new(1u32);\n"
	"	public prop $second: T = new(2u32);\n"
	"	public ~Pair() { log(3u32); }\n"
	"}\n"
	"internal class Holder {\n"
	"	public prop $pair: Pair;\n"
	"	public prop $t: T;\n"
	"	public Holder($p: Pair, id: uint32) { pair = $p; t = new(id); }\n"
	"}\n"
	"internal class Giver {\n"
	"	private prop $a: T;\n"
	"	private prop $b: T;\n"
	"	public Giver(a: uint32, b: uint32) { this.a = new(a); this.b = new(b); }\n"
	"	public ~Giver() { take($a); if (b.id == 0u32) { return; } log(9u32); }\n"
	"}\n"
	"internal func take($t: T) { }\n"
	"internal func take2($a: T, $b: T, n: uint32) { const $c: T = new(n); }\n"
	"internal func borrow(t: T): uint32 { t.id }\n"
	"internal func $make(id: uint32): T { new(id) }\n"
	"internal func $pick(c: bool, $a: T, $b: T): T { if (c) $a else $b }\n";

/// <summary>整数型の、y-lang での名前とリテラルの接尾辞。</summary>
template <typename Type>
std::string suffixOf()
{
	return (std::is_signed_v<Type> ? "i" : "u") + std::to_string(sizeof(Type) * 8);
}

/// <summary>整数型の名前を返す。</summary>
template <typename Type>
std::string integerName()
{
	return (std::is_signed_v<Type> ? "int" : "uint") + std::to_string(sizeof(Type) * 8);
}

/// <summary>整数のリテラルを返す。</summary>
template <typename Type>
std::string literal(Type value)
{
	if constexpr (std::is_signed_v<Type>) {
		if (value < 0) return "(-" + std::to_string(0 - static_cast<uint64_t>(static_cast<int64_t>(value))) + suffixOf<Type>() + ")";
	}
	return std::to_string(value) + suffixOf<Type>();
}

/// <summary>最適化でもコンパイル時に計算できない整数を返す。</summary>
template <typename Type>
std::string opaque(Type value)
{
	return "(" + literal(value) + " * cast<" + integerName<Type>() + ">(one()))";
}

/// <summary>すべての整数型について、型の値を渡して処理を呼ぶ。</summary>
template <typename Function>
void forEachInteger(Function&& function)
{
	function(int8_t{});
	function(int16_t{});
	function(int32_t{});
	function(int64_t{});
	function(uint8_t{});
	function(uint16_t{});
	function(uint32_t{});
	function(uint64_t{});
}

/// <summary>型の境界の値などを返す。</summary>
template <typename Type>
std::vector<Type> samples()
{
	using Limits = std::numeric_limits<Type>;
	return { (Limits::min)(), static_cast<Type>((Limits::min)() + 1), static_cast<Type>(-1), Type{ 0 }, Type{ 1 }, Type{ 0x5A },
		static_cast<Type>((Limits::max)() - 1), (Limits::max)() };
}

} // namespace

/// <summary>演算子の動作のテスト。</summary>
TEST_CLASS(OperatorTests)
{
public:
	/// <summary>整数の加減乗除、剰余、単項演算。桁あふれは上位ビットを切り捨て、除算はゼロ方向に切り捨てること。</summary>
	TEST_METHOD(IntegerArithmetic)
	{
		CheckProgram program;
		program.allowSplit();
		forEachInteger([&]<typename Type>(Type) {
			for (const Type left : samples<Type>()) {
				for (const Type right : samples<Type>()) {
					const uint64_t a = static_cast<uint64_t>(left);
					const uint64_t b = static_cast<uint64_t>(right);
					const auto add = [&](const char* op, Type expected) {
						program.check(opaque(left) + " " + op + " " + opaque(right) + " == " + literal(expected));
					};
					add("+", static_cast<Type>(a + b));
					add("-", static_cast<Type>(a - b));
					add("*", static_cast<Type>(a * b));
					const bool overflows = std::is_signed_v<Type> && left == (std::numeric_limits<Type>::min)() && right == static_cast<Type>(-1);
					if (right != 0 && !overflows) add("/", static_cast<Type>(left / right));
					// 最小値 % -1 は 0 で、例外にならない
					if (right != 0) add("%", overflows ? Type{ 0 } : static_cast<Type>(left % right));
				}
				program.check("-" + opaque(left) + " == " + literal(static_cast<Type>(0 - static_cast<uint64_t>(left))));
				program.check("+" + opaque(left) + " == " + literal(left));
				program.check("~" + opaque(left) + " == " + literal(static_cast<Type>(~static_cast<uint64_t>(left))));
			}
		});
		program.check("127i8 + 1i8 == -128i8 && 255u8 + 1u8 == 0u8 && 0u32 - 1u32 == 4294967295u32");
		program.check("-7 / 2 == -3 && 7 / -2 == -3 && -7 / -2 == 3");
		program.check("-7 % 2 == -1 && 7 % -2 == 1 && -7 % -2 == -1 && 7 % 2 == 1");
		program.check("(-2147483647 - 1) % -1 == 0 && 7 % 4i64 == 3i64");
		program.run();
	}

	/// <summary>比較とビット演算。符号の有無を区別すること。</summary>
	TEST_METHOD(ComparisonAndBits)
	{
		CheckProgram program;
		program.allowSplit();
		const auto text = [](bool value) { return value ? std::string("true") : std::string("false"); };
		forEachInteger([&]<typename Type>(Type) {
			for (const Type left : samples<Type>()) {
				for (const Type right : samples<Type>()) {
					const std::string a = opaque(left);
					const std::string b = opaque(right);
					program.check("(" + a + " < " + b + ") == " + text(left < right));
					program.check("(" + a + " <= " + b + ") == " + text(left <= right));
					program.check("(" + a + " > " + b + ") == " + text(left > right));
					program.check("(" + a + " >= " + b + ") == " + text(left >= right));
					program.check("(" + a + " == " + b + ") == " + text(left == right));
					program.check("(" + a + " != " + b + ") == " + text(left != right));
					program.check("(" + a + " & " + b + ") == " + literal(static_cast<Type>(left & right)));
					program.check("(" + a + " | " + b + ") == " + literal(static_cast<Type>(left | right)));
					program.check("(" + a + " ^ " + b + ") == " + literal(static_cast<Type>(left ^ right)));
				}
			}
		});
		program.run();
	}

	/// <summary>シフト。左側と右側の型のすべての組み合わせで、シフト量の下位のビットだけを使うこと。</summary>
	TEST_METHOD(Shift)
	{
		CheckProgram program("internal func shiftBy(amount: uint32): int32 { 1 << amount }\n");
		program.allowSplit();
		forEachInteger([&]<typename Type>(Type) {
			constexpr uint32_t bits = sizeof(Type) * 8;
			const auto addAmounts = [&]<typename Amount>(Amount) {
				for (const uint64_t wide : { uint64_t{ 0 }, uint64_t{ 1 }, uint64_t{ bits - 1 }, uint64_t{ bits }, uint64_t{ bits + 1 },
					uint64_t{ 0xF8 }, UINT64_MAX, uint64_t{ 0x100 }, uint64_t{ 0x100000001 } }) {
					const Amount amount = static_cast<Amount>(wide);
					const uint32_t used = static_cast<uint32_t>(amount & (bits - 1));
					for (const Type left : { (std::numeric_limits<Type>::min)(), static_cast<Type>(-3), static_cast<Type>(0x65) }) {
						const std::string prefix = "(" + opaque(left);
						program.check(prefix + " << " + opaque(amount) + ") == " + literal(static_cast<Type>(static_cast<uint64_t>(left) << used)));
						program.check(prefix + " >> " + opaque(amount) + ") == " + literal(static_cast<Type>(left >> used)));
					}
				}
			};
			addAmounts(uint8_t{});
			addAmounts(uint16_t{});
			addAmounts(uint32_t{});
			addAmounts(uint64_t{});
		});
		// 最適化で計算できる値の場合も同じ結果になること
		program.check("shiftBy(33u32) == 2 && 1 << 31u8 == -2147483648 && -8 >> 1u64 == -4 && 128u8 >> 7u8 == 1u8");
		program.run();
	}

	/// <summary>浮動小数の演算と比較。NaN との比較は != だけが true になること。</summary>
	TEST_METHOD(FloatingPoint)
	{
		for (const std::string type : { "double", "float" }) {
			const std::string suffix = type == "float" ? "f32" : "";
			CheckProgram program;
			program.statement("const one: " + type + " = cast<" + type + ">(one());");
			program.statement("const zero = one - one;");
			program.statement("const nan = zero / zero;");
			program.statement("const infinity = one / zero;");
			program.check("one / 4.0" + suffix + " == 0.25" + suffix + " && 1.5" + suffix + " * one + 2.5" + suffix + " - one == 3.0" + suffix);
			program.check("infinity > 1.0e30" + suffix + " && -infinity < -1.0e30" + suffix + " && infinity == infinity");
			program.check("one / -zero == -infinity && one / -0.0" + suffix + " < zero");
			for (const std::string right : { "nan", "one" }) {
				program.check("!(nan == " + right + ") && nan != " + right);
				program.check("!(nan < " + right + ") && !(nan <= " + right + ") && !(nan > " + right + ") && !(nan >= " + right + ")");
			}
			program.check("one < 2.0" + suffix + " && !(one < one) && one <= one && one >= one && !(one > one) && one == one && !(one != one)");
			program.run();
		}
	}

	/// <summary>論理演算と短絡評価。</summary>
	TEST_METHOD(Logical)
	{
		// f と g は、呼ばれるたびに GetLastError の値を増やす
		CheckProgram program("import \"kernel32.dll\" { internal func SetLastError(value: uint32); internal func GetLastError(): uint32; }\n"
			"internal func f(value: bool): bool { SetLastError(GetLastError() + 1u32); value }\n"
			"internal func called(count: uint32): bool { const result = GetLastError() == count; SetLastError(0u32); result }\n");
		program.statement("SetLastError(0u32);");
		program.statement("var a = false;");
		program.check("!(f(false) && f(true)) && called(1u32)");
		program.check("f(true) && f(true) && called(2u32)");
		program.check("(f(true) || f(false)) && called(1u32)");
		program.check("(f(false) || f(true)) && called(2u32)");
		program.check("!(f(true) ^^ f(true)) && called(2u32)");
		program.check("(f(false) ^^ f(true)) && !false && called(2u32)");
		program.statement("a = false; a &&= f(true);");
		program.check("!a && called(0u32)");
		program.statement("a = true; a &&= f(false);");
		program.check("!a && called(1u32)");
		program.statement("a = true; a ||= f(false);");
		program.check("a && called(0u32)");
		program.statement("a = false; a ||= f(true);");
		program.check("a && called(1u32)");
		program.statement("a ^^= f(true);");
		program.check("!a && called(1u32)");
		program.check("(true && true && false || true && true) && !(false || false)");
		program.check("(true == true) && (true != false)");
		program.run();
	}

	/// <summary>代入・複合代入・インクリメントの値と、評価の順序。</summary>
	TEST_METHOD(Assignment)
	{
		CheckProgram program;
		program.statement("var a = 1; var b = 2; var w: int64 = 10i64; var s = 5u8; var d = 1.5;");
		program.statement("a = b = 7;");
		program.check("a == 7 && b == 7");
		program.statement("a += 3; b -= 10; w *= a; w /= -3;");
		program.check("a == 10 && b == -3 && w == -33i64");
		program.statement("s &= 4u8; s |= 3u8; s ^= 1u8; d += 1; d /= 2;");
		program.check("s == 6u8 && d == 1.25");
		program.statement("var i = -17; var j = 17i64; var k = 200u8; var m = -128i8;");
		program.statement("i %= 5; j %= i; k %= 7u8; m %= -1i8;");
		program.check("i == -2 && j == 1i64 && k == 4u8 && m == 0i8");
		// シフト量は、左側と違う型でもよい。下位のビットだけを使う
		program.statement("i = -3; j = 1i64; k = 129u8; m = -128i8; var n = 33u32;");
		program.statement("i <<= n; j <<= 63u8; k >>= 7u64; m >>= 7u16;");
		program.check("i == -6 && j == -9223372036854775807i64 - 1i64 && k == 1u8 && m == -1i8");
		program.check("(i >>= 1u8) == -3 && i == -3 && (i %= 2) == -1");
		program.check("(a += 1) == 11 && a == 11");
		program.check("a++ == 11 && a == 12 && ++a == 13 && a-- == 13 && --a == 11 && (a) == 11");
		program.statement("s = 255u8; s++;");
		program.check("s == 0u8 && --s == 255u8");
		// 左から右に評価し、複合代入は左側の値を先に読む
		program.statement("a = 1; b = a + (a = 10) * a;");
		program.check("b == 101 && a == 10");
		program.statement("a += (a = 1);");
		program.check("a == 11");
		program.statement("(a) = 5; ((a))++;");
		program.check("a == 6");
		program.run();
	}
};

/// <summary>型の変換のテスト。</summary>
TEST_CLASS(ConversionTests)
{
public:
	/// <summary>整数・文字・handle の間の cast と、整数の暗黙変換。</summary>
	TEST_METHOD(IntegerCasts)
	{
		CheckProgram program;
		program.allowSplit();
		forEachInteger([&]<typename From>(From) {
			for (const From value : samples<From>()) {
				const std::string source = opaque(value);
				forEachInteger([&]<typename To>(To) {
					program.check("cast<" + integerName<To>() + ">(" + source + ") == " + literal(static_cast<To>(value)));
				});
				program.check("cast<uint8>(cast<char8>(" + source + ")) == " + literal(static_cast<uint8_t>(value)));
				program.check("cast<int16>(cast<char16>(" + source + ")) == " + literal(static_cast<int16_t>(value)));
				// 文字型はゼロ拡張する
				program.check("cast<int64>(cast<char32>(" + source + ")) == " + literal(static_cast<int64_t>(static_cast<uint32_t>(value))));
				program.check("cast<uint32>(cast<char32>(cast<char8>(" + source + "))) == " + literal(uint32_t{ static_cast<uint8_t>(value) }));
				program.check("cast<uint64>(cast<handle>(" + source + ")) == " + literal(static_cast<uint64_t>(value)));
				program.check("cast<int16>(cast<handle>(" + source + ")) == " + literal(static_cast<int16_t>(value)));
				program.check("cast<handle>(" + source + ") == cast<handle>(" + literal(static_cast<uint64_t>(value)) + ")");
			}
		});
		program.run();
	}

	/// <summary>暗黙変換。符号付きは符号拡張、符号なしはゼロ拡張すること。</summary>
	TEST_METHOD(ImplicitConversions)
	{
		CheckProgram program("internal func wide(value: int64): int64 { value }\n"
			"internal func toDouble(value: double): double { value }\n"
			"internal func result(value: uint8): int32 { return value; }\n"
			"internal func last(value: int8): int64 { value }\n");
		program.check("wide(-1i8 * cast<int8>(one())) == -1i64 && wide(255u8) == 255i64 && wide(4294967295u32) == 4294967295i64");
		program.check("toDouble(-3i16) == -3.0 && toDouble(4294967295u32) == 4294967295.0 && toDouble(0.5f32) == 0.5");
		program.check("result(200u8) == 200 && last(-5i8) == -5i64");
		program.check("-1 + 1i64 == 0i64 && 200u8 + 1000 == 1200 && 1 < 1.5 && -1i8 < 0");
		program.statement("var a: int64 = -1; a = 5u8; var f: float = -7i16;");
		program.check("a == 5i64 && f == -7.0f32");
		program.run();
	}

	/// <summary>整数と浮動小数、浮動小数どうしの変換。</summary>
	TEST_METHOD(FloatingCasts)
	{
		CheckProgram program;
		program.allowSplit();
		forEachInteger([&]<typename Type>(Type) {
			using Limits = std::numeric_limits<Type>;
			const std::string name = integerName<Type>();
			for (const std::string from : { "double", "float" }) {
				const std::string suffix = from == "float" ? "f32" : "";
				const auto add = [&](const std::string& value, Type expected) {
					program.check("cast<" + name + ">(" + value + suffix + " * cast<" + from + ">(one())) == " + literal(expected));
				};
				add("100.99", Type{ 100 });
				add("0.0", Type{ 0 });
				add("-0.99", Type{ 0 });
				if (std::is_signed_v<Type>) add("-100.99", static_cast<Type>(-100));
				// 2 のべき乗は float でも正確に表せる
				if (std::is_signed_v<Type>) add(std::to_string(static_cast<double>((Limits::min)())), (Limits::min)());
				const double half = std::ldexp(1.0, sizeof(Type) * 8 - 2);
				add(std::to_string(half), static_cast<Type>(half));
				// 切り捨てた値が範囲に収まる、範囲の端の値
				if (sizeof(Type) <= 2 || (sizeof(Type) == 4 && from == "double")) {
					add(std::to_string(static_cast<double>((Limits::max)())) + "5", (Limits::max)());
					if (std::is_signed_v<Type>) add(std::to_string(static_cast<double>((Limits::min)()) - 0.5), (Limits::min)());
				}
			}
			for (const Type value : samples<Type>()) {
				if (static_cast<uint64_t>(static_cast<double>(value) < 0 ? -static_cast<double>(value) : static_cast<double>(value)) > (uint64_t{ 1 } << 53)) continue;
				program.check("cast<double>(" + opaque(value) + ") == " + std::to_string(static_cast<double>(value)));
			}
		});
		// 正確に表せない値は、最も近い値に丸める
		program.check("cast<double>(9223372036854775807i64 * cast<int64>(one())) == 9223372036854775808.0");
		program.check("cast<double>(18446744073709551615u64 * cast<uint64>(one())) == 18446744073709551616.0");
		program.check("cast<float>(16777217 * one()) == 16777216.0f32");
		program.check("cast<float>(0.1 * cast<double>(one())) == 0.1f32 && cast<double>(0.5f32) == 0.5");
		program.check("cast<float>(1.0e300 * cast<double>(one())) > 3.4e38f32 && cast<float>(-1.0e300) < -3.4e38f32");
		program.run();
	}

	/// <summary>浮動小数から整数への範囲外の cast と、除算の誤りで、異常終了すること。</summary>
	TEST_METHOD(Traps)
	{
		std::vector<std::string> cases = { "cast<int32>(d(1.0) / d(0.0));", "cast<int64>(d(0.0) / d(0.0));", "cast<uint8>(d(0.0) / d(0.0));",
			"cast<int8>(cast<float>(d(0.0) / d(0.0)));" };
		forEachInteger([&]<typename Type>(Type) {
			using Limits = std::numeric_limits<Type>;
			const std::string name = integerName<Type>();
			// 上限は、最大値 + 1（2 のべき乗なので正確に表せる）
			const std::string above = std::to_string(std::ldexp(1.0, sizeof(Type) * 8 - (std::is_signed_v<Type> ? 1 : 0)));
			cases.push_back("cast<" + name + ">(d(" + above + "));");
			cases.push_back("cast<" + name + ">(cast<float>(d(" + above + ")));");
			// 下限は、切り捨てても範囲に収まらない最大の値
			const double minimum = static_cast<double>((Limits::min)());
			const std::string below = sizeof(Type) == 8 && std::is_signed_v<Type> ? std::to_string(minimum - 2048) : std::to_string(minimum - 1);
			cases.push_back("cast<" + name + ">(d(" + below + "));");
			const std::string belowFloat = sizeof(Type) >= 4 && std::is_signed_v<Type>
				? std::to_string(static_cast<double>(std::nextafter(static_cast<float>(minimum), -INFINITY))) : below;
			cases.push_back("cast<" + name + ">(cast<float>(d(" + belowFloat + ")));");
			cases.push_back(opaque(Type{ 5 }) + " / " + opaque(Type{ 0 }) + ";");
			cases.push_back(opaque(Type{ 5 }) + " % " + opaque(Type{ 0 }) + ";");
			if (std::is_signed_v<Type>) cases.push_back(opaque((Limits::min)()) + " / " + opaque(static_cast<Type>(-1)) + ";");
		});
		cases.push_back("var a = 1; a /= one() - 1;");
		// 計算した結果を使わない場合と、値がコンパイル時に決まる場合も同じ
		cases.push_back("1 / 0;");
		cases.push_back("1 % 0;");
		cases.push_back("var a = 1; a %= one() - 1;");
		cases.push_back("cast<uint8>(258.0);");
		cases.push_back("cast<int32>(1.0e10);");

		// 環境変数の長さで、実行する検査を選ぶ
		std::string source = "package t;\n"
			"import \"kernel32.dll\" {\n"
			"	internal func MulDiv(a: int32, b: int32, c: int32): int32;\n"
			"	internal func GetEnvironmentVariableW(name: string16, buffer: handle, size: uint32): uint32;\n"
			"}\n"
			"internal func one(): int32 { MulDiv(1, 1, 1) }\n"
			"internal func d(value: double): double { value * one() }\n"
			"public func entrypoint(): int32 {\n"
			"	const number = GetEnvironmentVariableW(\"YC_TEST_CASE\"u16, cast<handle>(0), 0u32);\n";
		for (size_t i = 0; i < cases.size(); ++i) {
			// 値を指定した場合に返る長さは、末尾の NUL を含む
			source += "\tif (number == " + std::to_string(i + 2) + "u32) { " + cases[i] + " }\n";
		}
		source += "\t0\n}\n";

		for (const bool optimize : { false, true }) {
			const TemporaryDirectory directory;
			const std::filesystem::path executable = compile(directory, source, optimize);
			Assert::AreEqual(0, runProcess(executable, L"", directory).exitCode);
			for (size_t i = 0; i < cases.size(); ++i) {
				SetEnvironmentVariableW(L"YC_TEST_CASE", std::wstring(i + 1, L'x').c_str());
				const int exitCode = runProcess(executable, L"", directory).exitCode;
				SetEnvironmentVariableW(L"YC_TEST_CASE", nullptr);
				Assert::AreEqual(uncaughtExitCode, exitCode, (std::wstring(optimize ? L"-O2 " : L"-O0 ") + std::wstring(cases[i].begin(), cases[i].end())).c_str());
			}
		}
	}
};

/// <summary>制御文・関数・文字列のテスト。</summary>
TEST_CLASS(StatementTests)
{
public:
	/// <summary>繰り返しと break・continue。</summary>
	TEST_METHOD(Loops)
	{
		CheckProgram program(
			"internal func whileSum(n: int32): int32 { var i = 0; var s = 0; while (i < n) { ++i; if (i == 3) { continue; } if (i == 8) break; s += i; } s }\n"
			"internal func loopSum(n: int32): int32 { var i = 0; var s = 0; loop { ++i; if (i == 2) continue; if (i > n) break; s += i; } s }\n"
			"internal func postSum(n: int32): int32 { var i = 0; var s = 0; loop { ++i; if (i == 2) continue; s += i; } while (i < n); s }\n"
			"internal func forSum(n: int32): int32 { var s = 0; for (var i = 0; i < n; ++i) { if (i == 4) continue; for (var j = 0; ; j++) { if (j >= i) break; s += 1; } } s }\n"
			"internal func forever(n: int32): int32 { var i = n; for (;;) { if (i > 100) { return i; } i *= 2; } return 0; }\n"
			"internal func endless(n: int32): int32 { var i = n; loop { i += 7; if (i > 50) return i; } }\n"
			"internal func inner(): int32 { var s = 0; for (var i = 0; i < 3; i++) { var x = 0; x += i; s += x; } s }\n");
		program.check("whileSum(5) == 12 && whileSum(100) == 25 && whileSum(0) == 0");
		program.check("loopSum(4) == 8 && loopSum(0) == 0");
		program.check("postSum(0) == 1 && postSum(4) == 8");
		program.check("forSum(6) == 11 && forSum(0) == 0");
		program.check("forever(3) == 192 && endless(1) == 57 && inner() == 3");
		program.run();
	}

	/// <summary>if の値と、break・continue・return の組み合わせ。</summary>
	TEST_METHOD(IfValues)
	{
		CheckProgram program(
			"internal func sign(a: int32): int32 { if (a > 0) { 1 } else if (a == 0) { 0 } else { -1 } }\n"
			"internal func early(a: int32): int32 { if (a < 0) { return 100; } else { a } }\n"
			"internal func earlyExpression(a: int32): int32 { var b = 1 + (if (a < 0) { return 50; } else { a }); b * 2 }\n"
			"internal func skip(n: int32): int32 { var s = 0; for (var i = 0; i < n; ++i) { s += if (i == 3) { continue; } else { i }; } s }\n"
			"internal func stop(n: int32): int32 { var s = 0; loop { s += if (s > n) { break; } else 3; } s }\n"
			"internal func widen(a: bool): int64 { if (a) 1i8 else -5i64 }\n"
			"internal func blockValue(a: int32): int32 { if (a == 1) { var b = a + 1; b *= 3; b } else { var b = 9; b } }\n"
			"internal func mixed(a: int32): int32 { var n = 0; while (true) { n++; if (a == n) break; else continue; } n }\n"
			"internal func nothing() { }\n"
			"internal func call(a: bool) { if (a) nothing() else nothing() }\n");
		program.check("sign(5) == 1 && sign(0) == 0 && sign(-9) == -1");
		program.check("early(-1) == 100 && early(7) == 7 && earlyExpression(-1) == 50 && earlyExpression(4) == 10");
		program.check("skip(5) == 7 && stop(10) == 12 && widen(true) == 1i64 && widen(false) == -5i64");
		program.check("blockValue(1) == 6 && blockValue(0) == 9 && mixed(4) == 4");
		program.check("(if (one() == 1) \"a\" else \"b\") == \"a\" && (if (one() == 2) 1.5 else 2) == 2.0");
		program.statement("var x = 1; if (x == 1) x = 2; else x = 3; call(true); call(false); nothing()");
		program.run();
	}

	/// <summary>引数の数と型の組み合わせ、再帰、bool の受け渡し。</summary>
	TEST_METHOD(Functions)
	{
		CheckProgram program(
			"internal func many(a: int8, b: double, c: uint16, d: float, e: bool, f: int64, g: double, h: uint8, i: string, j: float): double {\n"
			"	if (!e || i != \"x\") { return -1.0; }\n"
			"	a + b * 10 + c * 100.0 + d * 1000i16 + cast<double>(f) * 10000 + g * 100000 + h * 1000000.0 + cast<double>(j) * 10000000\n"
			"}\n"
			"internal func fibonacci(n: int32): int32 { if (n < 2) n else fibonacci(n - 1) + fibonacci(n - 2) }\n"
			"internal func even(n: int32): bool { if (n == 0) true else odd(n - 1) }\n"
			"internal func odd(n: int32): bool { if (n == 0) false else even(n - 1) }\n"
			"internal func constant(a: const int32): int32 { return a; }\n"
			"internal func change(a: int32): int32 { a += 1; a }\n"
			"import \"ucrtbase.dll\" {\n"
			"	internal func ldexp(value: double, exponent: int32): double;\n"
			"	internal func power(value: double, exponent: double): double as \"pow\";\n"
			"	internal func powf(value: float, exponent: float): float;\n"
			"	internal func fma(a: double, b: double, c: double): double;\n"
			"	internal func toupper(c: int32): int32;\n"
			"	internal func toUpperAgain(c: uint32): uint32 as \"toupper\";\n"
			"}\n"
			"import \"KERNEL32.dll\" {\n"
			"	internal func WideCharToMultiByte(page: uint32, flags: uint32, text: string16, length: int32, buffer: handle, size: int32, a: handle, b: handle): int32;\n"
			"}\n");
		program.check("many(1i8, 2.0, 3u16, 4.0f32, true, 5i64, 6.0, 7u8, \"x\", 8.0f32) == 87654321.0");
		program.check("many(1i8, 2.0, 3u16, 4.0f32, false, 5i64, 6.0, 7u8, \"x\", 8.0f32) == -1.0");
		program.check("fibonacci(15) == 610 && even(10) && !even(7) && constant(3) == 3 && change(3) == 4");
		program.check("ldexp(1.5, 4) == 24.0 && power(2.0, 10) == 1024.0 && powf(3.0f32, 2.0f32) == 9.0f32 && fma(2.0, 3.0, 4.0) == 10.0");
		program.check("toupper(97) == 65 && toUpperAgain(98u32) == 66u32");
		program.check("WideCharToMultiByte(65001u32, 0u32, \"あ\"u16, -1, cast<handle>(0), 0, cast<handle>(0), cast<handle>(0)) == 4");
		program.run();
	}

	/// <summary>文字列の内容と比較。長さは NUL の有無に影響されないこと。</summary>
	TEST_METHOD(Strings)
	{
		CheckProgram program(
			"import \"kernel32.dll\" { internal func lstrlenW(text: string16): int32; internal func lstrlenA(text: string8): int32;\n"
			"	internal func CompareStringOrdinal(a: string16, n: int32, b: string16, m: int32, ignoreCase: int32): int32; }\n"
			"internal func same8(a: string8, b: string8): bool { a == b }\n"
			"internal func same16(a: string16, b: string16): bool { a == b }\n"
			"internal func same32(a: string32, b: string32): bool { a == b }\n");
		program.check("same16(\"abc\", \"ab\" \"c\") && !same16(\"abc\", \"abd\") && !same16(\"abc\", \"ab\") && same16(\"\", \"\")");
		program.check("!same16(\"a\\0b\", \"a\\0c\") && !same16(\"a\\0b\", \"a\") && same16(\"a\\0b\", \"a\\0b\")");
		program.check("same8(\"あ😀\"u8, \"\\u3042\\u{1F600}\"u8) && !same8(\"あ\"u8, \"い\"u8)");
		program.check("same32(\"あ😀\"u32, \"\\u3042\\u{1F600}\"u32) && !same32(\"😀\"u32, \"😁\"u32)");
		program.check("\"é😀\"u16 != \"é😁\"u16 && \"\\r\\n\" == \"\\u000D\\u000A\"");
		program.check("lstrlenW(\"aあ😀\"u16) == 4 && lstrlenA(\"aあ😀\"u8) == 8 && lstrlenW(\"\"u16) == 0");
		program.check("CompareStringOrdinal(\"ABC\"u16, -1, \"abc\"u16, 3, 1) == 2");
		program.statement("var s = \"a\"; s = \"b\";");
		program.check("s == \"b\"");
		program.run();
	}

	/// <summary>スタックを大きく使う関数、長い式、深い入れ子、たくさんの文を処理できること。</summary>
	TEST_METHOD(LargeFunctions)
	{
		std::string declarations = "internal func bigStack(n: int64): int64 {\n";
		std::string sum = "0i64";
		for (int i = 0; i < 3000; ++i) {
			declarations += "\tvar v" + std::to_string(i) + ": int64 = n * " + std::to_string(i) + ";\n";
			sum += " + v" + std::to_string(i);
		}
		declarations += "\tif (n > 1) { bigStack(n - 1) } else { " + sum + " }\n}\n";
		std::string additions = "a";
		std::string conditions = "a == 1";
		for (int i = 0; i < 20000; ++i) additions += " + a";
		for (int i = 0; i < 3000; ++i) conditions += " && a == 1";
		std::string nested = "a";
		for (int i = 0; i < 100; ++i) nested = "(" + nested + " + 1)";
		CheckProgram program(declarations);
		program.statement("const a = one();");
		program.check("bigStack(20) == 4498500i64");
		program.check(additions + " == 20001");
		program.check(conditions);
		program.check(nested + " == 101");
		program.run();
	}

	/// <summary>複数のソースとパッケージに分かれた関数を呼び出せること。同じ名前の関数を区別すること。</summary>
	TEST_METHOD(MultipleSources)
	{
		for (const std::wstring option : { L"-O0", L"-O2" }) {
			const TemporaryDirectory directory;
			directory.write(L"src\\a.y", "package app.main; using lib; public func entrypoint(): int32 { f() + lib.f2() * 10 + llvm.trap() * 100 }\n"
				"internal func f(): int32 { 1 }");
			directory.write(L"src\\b.y", "package lib; internal func f2(): int32 { if (app.main.f() == 1) 2 else 0 }");
			directory.write(L"src\\sub\\a.y", "package llvm; internal func trap(): int32 { 3 }");
			directory.write(L"src\\empty.y", "package empty;");
			directory.write(L"src\\sub\\empty.y", "package empty;");
			const ProcessResult result = runCompiler(option + L" --src-dir=src -o \"出 力\\app.exe\"", directory);
			Assert::AreEqual(std::string(), result.error);
			Assert::AreEqual(321, runProcess(directory.path() / L"出 力" / L"app.exe", L"", directory).exitCode);
		}
	}

	/// <summary>entrypoint の戻り値が終了コードになること。</summary>
	TEST_METHOD(ExitCode)
	{
		assertExitCode(-5, "package p; public func entrypoint(): int32 { return -5; }");
	}
};

namespace {

/// <summary>C 言語側の構造体。余白、整数以外の型を含む。</summary>
struct Mixed {
	int8_t a;
	double b;
	int16_t c;
	bool d;
	int64_t e;
	float f;
	char16_t g;
};

/// <summary>整数と同じ方法で渡す、浮動小数だけの構造体。</summary>
struct Floats {
	float a;
	float b;
};

/// <summary>サイズが 2 の累乗ではない小さな構造体。</summary>
struct Three {
	int8_t a;
	int8_t b;
	int8_t c;
};

/// <summary>1 バイトの構造体。</summary>
struct One {
	uint8_t a;
};

/// <summary>末尾に余白がある構造体。</summary>
struct Base {
	int64_t a;
	int8_t b;
};

/// <summary>Base を先頭に埋め込んだ構造体。y-lang では継承で書く。</summary>
struct Derived {
	Base base;
	int8_t c;
};

/// <summary>C++ の継承で書いた、Derived と同じ構造体。</summary>
struct InheritedDerived : Base {
	int8_t c;
};
static_assert(sizeof(InheritedDerived) == sizeof(Derived) && offsetof(Derived, c) == 16);

/// <summary>y-lang の関数に渡す値と、期待する値。</summary>
const Mixed mixedValue{ -5, 2.5, -300, true, -5000000000, 1.25f, u'あ' };

/// <summary>Mixed の、すべてのフィールドが同じかどうかを返す。</summary>
bool isSame(const Mixed& left, const Mixed& right)
{
	return left.a == right.a && left.b == right.b && left.c == right.c && left.d == right.d && left.e == right.e && left.f == right.f && left.g == right.g;
}

} // namespace

/// <summary>y-lang から呼び出す。構造体を、レジスターとスタックの両方で受け取る。</summary>
extern "C" __declspec(dllexport) Derived testTakeAll(int32_t a, Mixed b, Floats c, Three d, One e, Derived f, int64_t g)
{
	const bool isValid = a == 7 && isSame(b, mixedValue) && c.a == 1.5f && c.b == -2.5f && d.a == 1 && d.b == 2 && d.c == 3 && e.a == 200
		&& f.base.a == 5000000000 && f.base.b == 4 && f.c == 5 && g == 6;
	return { { isValid ? 100 : 0, 8 }, 9 };
}

/// <summary>y-lang から呼び出す。小さな構造体を返す。</summary>
extern "C" __declspec(dllexport) Floats testMakeFloats(Floats value)
{
	return { value.b, value.a };
}

/// <summary>y-lang から呼び出す。3 バイトの構造体を返す。</summary>
extern "C" __declspec(dllexport) Three testMakeThree(Three value)
{
	return { value.c, value.b, value.a };
}

/// <summary>y-lang から呼び出す。変数のアドレスを受け取り、値を読み書きする。</summary>
extern "C" __declspec(dllexport) bool testModify(Mixed* value)
{
	const bool isValid = isSame(*value, mixedValue);
	value->e = 77;
	// C 言語では、bool の領域に 0 と 1 以外が書かれることがある
	std::memset(&value->d, 2, sizeof(value->d));
	return isValid;
}

/// <summary>y-lang から呼び出す。渡された関数を呼び出す。</summary>
extern "C" __declspec(dllexport) int32_t testCallBack(int32_t (*function)(Three, int32_t), int32_t value)
{
	return function({ 1, 2, 3 }, value);
}

/// <summary>y-lang で addressof の対象にする。</summary>
extern "C" __declspec(dllexport) int32_t testSum(Three value, int32_t other)
{
	return value.a + value.b + value.c + other;
}

/// <summary>testCallBack と testSum の関数の型。</summary>
using Calculate = int32_t (*)(Three, int32_t);

/// <summary>関数ポインタを持つ構造体。</summary>
struct Table {
	/// <summary>渡す値。</summary>
	int32_t value;
	/// <summary>呼び出す関数。</summary>
	Calculate function;
};

/// <summary>y-lang から呼び出す。関数ポインタか NULL を返す。</summary>
extern "C" __declspec(dllexport) Calculate testChoose(bool exists)
{
	return exists ? &testSum : nullptr;
}

/// <summary>y-lang から呼び出す。構造体の関数を呼び出し、関数を testSum に替える。</summary>
extern "C" __declspec(dllexport) int32_t testCallTable(Table* table)
{
	const int32_t result = table->function ? table->function({ 1, 2, 3 }, table->value) : -1;
	table->function = &testSum;
	return result;
}

/// <summary>構造体のテスト。</summary>
TEST_CLASS(StructTests)
{
public:
	/// <summary>いろいろなサイズの構造体を、引数・戻り値・代入で複製できること。</summary>
	TEST_METHOD(Sizes)
	{
		CheckProgram program([] {
			std::string text;
			const auto add = [&](const std::string& name, int count, const std::string& type) {
				text += "internal struct " + name + " {";
				for (int i = 0; i < count; ++i) text += " f" + std::to_string(i) + ": " + type + ";";
				text += " }\n";
			};
			for (const int size : { 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 129 }) add("S" + std::to_string(size), size, "int8");
			add("S4096", 512, "int64");
			add("Part", 125, "int64");
			add("S100000", 100, "Part");
			return text;
		}());
		const auto test = [&](const std::string& size, const std::string& first, const std::string& last) {
			const std::string type = "S" + size;
			const bool isWide = size == "4096" || size == "100000";
			const auto value = [&](int number) { return std::to_string(number) + (isWide ? "i64" : "i8"); };
			program.declare("internal func make" + size + "(): " + type + " { var s: " + type + " = { " + first.substr(0, first.find('.')) + " = " + (first == "f0" ? "0i" + std::string(size == "4096" ? "64" : "8") : "{ f1 = 0i64 }") + " }; s." + last + " = " + value(7) + "; s." + first + " = " + value(5) + "; s }\n");
			program.declare("internal func pass" + size + "(a: int32, s: " + type + ", b: int32): " + type
				+ " { if (a != 11 || b != 12) { return s; } s." + first + " += " + value(1) + "; s }\n");
			const std::string x = "x" + size;
			const std::string y = "y" + size;
			program.statement("var " + x + ": " + type + " = make" + size + "();");
			program.statement("var " + y + ": " + type + " = pass" + size + "(11, " + x + ", 12);");
			program.check("sizeof(" + type + ") == " + size + "i64");
			// フィールドが 1 つの場合は、後から書いた値だけが残る
			program.check(x + "." + first + " == " + value(5) + " && " + x + "." + last + " == " + value(size == "1" ? 5 : 7));
			program.check(y + "." + first + " == " + value(6));
			program.statement(x + " = " + y + ";");
			program.statement(y + "." + first + " = " + value(1) + ";");
			program.check(x + "." + first + " == " + value(6) + " && pass" + size + "(11, " + x + ", 12)." + first + " == " + value(7));
			program.nextFunction(); // 一時的な領域が 1 つの関数に集まると、スタックが足りなくなる
		};
		for (const int size : { 1, 2, 3, 4, 5, 6, 7, 8, 9, 16, 129 }) test(std::to_string(size), "f0", "f" + std::to_string(size - 1));
		test("4096", "f0", "f511");
		test("100000", "f0.f0", "f99.f124");
		program.run();
	}

	/// <summary>代入・初期化・引数で、評価した時点の値を複製すること。</summary>
	TEST_METHOD(ValueSemantics)
	{
		CheckProgram program(
			"internal struct P { x: int32; y: int32; }\n"
			"internal struct Q: P { p: P; ok: bool; big: int64; }\n"
			"internal func change(p: P): int32 { p.x = 100; p.x }\n"
			"internal func digits(a: P, b: P, c: int32): int32 { a.x * 1000 + b.x * 100 + a.y * 10 + c }\n"
			"internal func fact(n: int32, q: Q): Q { if (n == 0) { return q; } fact(n - 1, { x = q.x * n, p = q.p, ok = !q.ok }) }\n"
			"internal func pick(c: bool, p: P): P { if (c) { { x = 8, y = 9 } } else { p } }\n"
			"internal func block(): P { { y = 3 } }\n");
		program.statement("var s: P = { x = 1, y = 2, };");
		program.statement("s = { x = s.y, y = s.x };");
		program.check("s.x == 2 && s.y == 1");
		program.statement("var t: P = s;");
		program.statement("t.x = 9;");
		program.check("s.x == 2 && t.x == 9 && change(s) == 100 && s.x == 2");
		// 引数は左から順に評価し、後の引数による変更は影響しない
		program.check("digits(s, s = { x = 5, y = 6 }, s.y) == 2516 && s.x == 5");
		program.check("digits({ x = 1, y = 2 }, { x = 3 }, 4) == 1324");
		program.statement("var a: P = { x = 0 };");
		program.statement("a = t = { x = 7 };");
		program.check("a.x == 7 && a.y == 0 && t.x == 7");
		program.statement("a = a;");
		program.check("a.x == 7 && (a = s).y == 6 && a.x == 5 && cast<P>(a).x == 5");
		// 継承元と、入れ子のフィールド
		program.statement("var q: Q = { big = 5000000000i64, x = 1, p = { x = 2, y = 3 }, ok = true };");
		program.check("q.x == 1 && q.y == 0 && q.p.x == 2 && q.p.y == 3 && q.ok && q.big == 5000000000i64");
		program.statement("q.p = { x = q.p.y, y = q.p.x };");
		program.check("q.p.x == 3 && q.p.y == 2 && q.ok");
		program.statement("(q.p).x += 4;");
		program.check("q.p.x++ == 7 && --q.p.x == 7 && ++(q).p.x == 8 && q.p.y == 2 && q.x == 1");
		program.statement("q.ok = q.p.x == 0;");
		program.check("!q.ok && q.big == 5000000000i64");
		program.check("fact(5, q).x == 120 && fact(5, q).ok && fact(5, q).p.x == 8 && fact(5, q).big == 0i64");
		program.check("pick(true, s).x == 8 && pick(false, s).x == 5 && block().y == 3 && block().x == 0");
		program.statement("const chosen: P = if (one() == 1) s else { { x = 0 } };");
		program.check("chosen.x == 5 && (if (one() == 2) s else chosen).y == 6");
		program.statement("for (var i = 0; i < 3; ++i) { var fresh: P = { y = i }; check(999u32, fresh.x == 0 && fresh.y == i); fresh.x = 1; }");
		program.statement("s;");
		program.statement("block();");
		program.run();
	}

	/// <summary>指定しなかったフィールドと余白が 0 で、文字列は NULL になること。</summary>
	TEST_METHOD(ZeroFill)
	{
		CheckProgram program(
			"import \"kernel32.dll\" {\n"
			"	internal func RtlFillMemory(target: handle, size: uint64, value: uint8);\n"
			"	internal func RtlCompareMemory(left: handle, right: handle, size: uint64): uint64;\n"
			"	internal func length(text: string16): int32 as \"lstrlenW\";\n"
			"}\n"
			"internal struct Padded { a: int8; b: int64; c: string16; d: double; e: bool; }\n"
			"internal struct Raw { a: int64; b: int64; c: int64; d: int64; e: int64; }\n");
		program.statement("const raw: Raw = { a = 1i64 };");
		program.statement("for (var i = 0; i < 3; ++i) {");
		program.statement("var s: Padded = { a = 1i8 };");
		program.check("RtlCompareMemory(addressof(s), addressof(raw), cast<uint64>(sizeof(Raw))) == 40u64");
		program.statement("RtlFillMemory(addressof(s), 40u64, 255u8);");
		program.check("s.a == -1i8 && s.b == -1i64 && s.e");
		program.statement("}");
		program.statement("var x: Padded = { d = 1.5 };");
		program.statement("var y: Padded = { c = \"\" };");
		program.check("x.c == x.c && !(x.c != x.c) && x.c != y.c && y.c != x.c && y.c == \"\" && !(x.c == \"\") && x.c != \"a\" && \"a\" != x.c");
		program.check("length(x.c) == 0 && x.d == 1.5 && y.d == 0.0 && !y.e");
		program.statement("y.c = x.c;");
		program.check("y.c == x.c");
		program.statement("y.c = \"abc\";");
		program.check("y.c == \"abc\" && length(y.c) == 3");
		program.run();
	}

	/// <summary>構造体の配置・引数・戻り値と addressof が、C 言語の関数との間で正しいこと。</summary>
	TEST_METHOD(CompatibleWithC)
	{
		const std::string source = "package t;\n"
			"public struct Mixed { a: int8; b: double; c: int16; d: bool; e: int64; f: float; g: char16; }\n"
			"public struct Floats { a: float; b: float; }\n"
			"public struct Three { a: int8; b: int8; c: int8; }\n"
			"public struct One { a: uint8; }\n"
			"public struct Base { a: int64; b: int8; }\n"
			"public struct Derived: Base { c: int8; }\n"
			"import \"yc_tests.dll\" {\n"
			"	internal func testTakeAll(a: int32, b: Mixed, c: Floats, d: Three, e: One, f: Derived, g: int64): Derived;\n"
			"	internal func testMakeFloats(value: Floats): Floats;\n"
			"	internal func testMakeThree(value: Three): Three;\n"
			"	internal func testModify(value: handle): bool;\n"
			"	internal func testCallBack(function: handle, value: int32): int32;\n"
			"	internal func testSum(value: Three, other: int32): int32;\n"
			"}\n"
			"public func forward(a: int32, b: Mixed, c: Floats, d: Three, e: One, f: Derived, g: int64): Derived { testTakeAll(a, b, c, d, e, f, g) }\n"
			"public func swap(value: Floats): Floats { testMakeFloats(value) }\n"
			"public func reverse(value: Three): Three { testMakeThree(value) }\n"
			"public func one(value: One): One { value.a++; value }\n"
			"public func modify(value: Mixed): int64 { var copy: Mixed = value; if (testModify(addressof(copy)) && copy.d) copy.e else 0i64 }\n"
			"internal func product(value: Three, other: int32): int32 { (value.a + value.b + value.c) * other }\n"
			"public func callBack(): int32 { testCallBack(addressof(product), 10) * 100 + testCallBack(addressof(testSum), 10) }\n"
			"public func sizes(): int64 { sizeof(Mixed) * 1000000i64 + sizeof(Derived) * 10000i64 + sizeof(Base) * 100i64 + sizeof(Three) }\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"t.y", source);
			const ProcessResult result = runCompiler(option + L"--target=dll t.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			const HMODULE module = LoadLibraryW((directory.path() / L"t.dll").c_str());
			Assert::IsNotNull(module, option.c_str());
			{
				// 失敗しても DLL を解放してからディレクトリを消す
				const std::unique_ptr<HINSTANCE__, decltype(&FreeLibrary)> releaser(module, &FreeLibrary);
				const auto call = [&]<typename Result, typename... Parameters>(Result (*)(Parameters...), const char* name, Parameters... arguments) {
					const FARPROC function = GetProcAddress(module, name);
					Assert::IsNotNull(reinterpret_cast<void*>(function), widen(name).c_str());
					return reinterpret_cast<Result (*)(Parameters...)>(reinterpret_cast<void*>(function))(arguments...);
				};
				const Derived derived = call(static_cast<decltype(&testTakeAll)>(nullptr), "t.forward", 7, mixedValue, Floats{ 1.5f, -2.5f },
					Three{ 1, 2, 3 }, One{ 200 }, Derived{ { 5000000000, 4 }, 5 }, int64_t{ 6 });
				Assert::IsTrue(derived.base.a == 100 && derived.base.b == 8 && derived.c == 9, option.c_str());
				const Floats floats = call(static_cast<Floats (*)(Floats)>(nullptr), "t.swap", Floats{ 3.0f, 4.0f });
				Assert::IsTrue(floats.a == 4.0f && floats.b == 3.0f, option.c_str());
				const Three three = call(static_cast<Three (*)(Three)>(nullptr), "t.reverse", Three{ 1, 2, 3 });
				Assert::IsTrue(three.a == 3 && three.b == 2 && three.c == 1, option.c_str());
				Assert::IsTrue(call(static_cast<One (*)(One)>(nullptr), "t.one", One{ 9 }).a == 10, option.c_str());
				Assert::AreEqual(int64_t{ 77 }, call(static_cast<int64_t (*)(Mixed)>(nullptr), "t.modify", mixedValue));
				Assert::AreEqual(6016, call(static_cast<int32_t (*)()>(nullptr), "t.callBack"));
				Assert::AreEqual(static_cast<int64_t>(sizeof(Mixed) * 1000000 + sizeof(Derived) * 10000 + sizeof(Base) * 100 + sizeof(Three)),
					call(static_cast<int64_t (*)()>(nullptr), "t.sizes"));
			}
		}
	}

	/// <summary>Windows の API に、関数のアドレスを含む構造体を渡せること。</summary>
	TEST_METHOD(WindowClass)
	{
		assertExitCode(42, "package t;\n"
			"import \"user32.dll\" {\n"
			"	internal func RegisterClassExW(value: handle): uint16;\n"
			"	internal func CreateWindowExW(exStyle: uint32, className: string16, title: string16, style: uint32, x: int32, y: int32, width: int32,\n"
			"		height: int32, parent: handle, menu: handle, module: handle, parameter: handle): handle;\n"
			"	internal func SendMessageW(window: handle, message: uint32, w: uint64, l: int64): int64;\n"
			"	internal func DefWindowProcW(window: handle, message: uint32, w: uint64, l: int64): int64;\n"
			"}\n"
			"import \"kernel32.dll\" { internal func GetModuleHandleW(name: handle): handle; }\n"
			"internal struct WNDCLASSEXW { cbSize: uint32; style: uint32; lpfnWndProc: handle; cbClsExtra: int32; cbWndExtra: int32; hInstance: handle;\n"
			"	hIcon: handle; hCursor: handle; hbrBackground: handle; lpszMenuName: string16; lpszClassName: string16; hIconSm: handle; }\n"
			"internal func WndProc(window: handle, message: uint32, w: uint64, l: int64): int64 {\n"
			"	if (message == 1024u32) { return cast<int64>(w) + l; }\n"
			"	DefWindowProcW(window, message, w, l)\n"
			"}\n"
			"public func entrypoint(): int32 {\n"
			"	const module = GetModuleHandleW(cast<handle>(0));\n"
			"	const wce: WNDCLASSEXW = { cbSize = cast<uint32>(sizeof(WNDCLASSEXW)), lpfnWndProc = addressof(WndProc), hInstance = module, lpszClassName = \"yTest\" };\n"
			"	if (RegisterClassExW(addressof(wce)) == 0u16) { return 1; }\n"
			// -3 は HWND_MESSAGE
			"	const window = CreateWindowExW(0u32, \"yTest\", \"\", 0u32, 0, 0, 0, 0, cast<handle>(-3i64), cast<handle>(0), module, cast<handle>(0));\n"
			"	if (window == cast<handle>(0)) { return 2; }\n"
			"	cast<int32>(SendMessageW(window, 1024u32, 40u64, 2i64))\n"
			"}\n");
	}

	/// <summary>多数の構造体が連なっていても、コンパイルできること。</summary>
	TEST_METHOD(LongChain)
	{
		constexpr int count = 3000;
		std::string source = "package t;\n";
		// 使う側を先に宣言する
		for (int i = count; i > 0; --i) {
			const std::string next = "S" + std::to_string(i - 1);
			source += "internal struct S" + std::to_string(i) + (i % 2 == 0 ? ": " + next + " { }\n" : " { f: " + next + "; }\n");
		}
		source += "internal struct S0 { x: int32; }\n"
			"internal func last(s: S" + std::to_string(count) + "): S" + std::to_string(count) + " { s }\n"
			"public func entrypoint(): int32 { cast<int32>(sizeof(S" + std::to_string(count) + ")) }\n";
		const TemporaryDirectory directory;
		directory.write(L"main.y", source);
		const ProcessResult result = runCompiler(L"-g main.y", directory);
		Assert::AreEqual(0, result.exitCode, widen(result.error.substr(0, 500)).c_str());
		Assert::AreEqual(4, runProcess(directory.path() / L"main.exe", L"", directory).exitCode);
	}

	/// <summary>大きすぎる構造体は、異常終了せずに拒否すること。</summary>
	TEST_METHOD(TooLarge)
	{
		std::string source = "package t;\ninternal struct S0 { a: int8; }\n";
		for (int i = 1; i <= 70; ++i) {
			const std::string next = "S" + std::to_string(i - 1);
			source += "internal struct S" + std::to_string(i) + " { a: " + next + "; b: " + next + "; }\n";
		}
		const TemporaryDirectory directory;
		directory.write(L"main.y", source + "public func entrypoint(): int32 { if (sizeof(S30) == 1073741824i64) 5 else 6 }\n");
		Assert::AreEqual(0, runCompiler(L"main.y", directory).exitCode);
		Assert::AreEqual(5, runProcess(directory.path() / L"main.exe", L"", directory).exitCode);
		for (const std::string name : { "S31", "S70" }) {
			directory.write(L"large.y", source + "public func entrypoint(): int32 { cast<int32>(sizeof(" + name + ")) }\n");
			const ProcessResult result = runCompiler(L"large.y", directory);
			Assert::AreEqual(3, result.exitCode);
			Assert::IsTrue(result.error.starts_with("yc: error: ") && result.error.find("大きすぎます") != std::string::npos, widen(result.error).c_str());
		}
	}
};

/// <summary>列挙と sizeof のテスト。</summary>
TEST_CLASS(EnumTests)
{
public:
	/// <summary>値の採番、比較、変換、受け渡し。</summary>
	TEST_METHOD(Values)
	{
		CheckProgram program(
			"internal enum Color { Red, Green = 5, Blue, Max = 4294967295u32 }\n"
			"internal enum Other { Red = 1, }\n"
			"internal struct S { a: int8; color: Color; }\n"
			"internal func next(c: Color): Color { if (c == Color.Red) Color.Green else Color.Blue }\n"
			"internal func blue(c: Color): bool { c == t.Color.Blue }\n");
		program.check("cast<int32>(Color.Red) == 0 && cast<int32>(Color.Green) == 5 && cast<uint8>(Color.Blue) == 6u8 && cast<int32>(Other.Red) == 1");
		// uint32 なので、符号は広がらない
		program.check("cast<int64>(Color.Max) == 4294967295i64 && cast<int32>(Color.Max) == -1");
		program.statement("var c = Color.Red;");
		program.check("c == Color.Red && c != Color.Green && blue(next(next(c)))");
		program.statement("c = Color.Max;");
		program.check("c == Color.Max && cast<uint64>(c) == 4294967295u64 && cast<Color>(c) == c");
		program.statement("var s: S = { a = -1i8 };");
		program.check("s.color == Color.Red && sizeof(S) == 8i64");
		program.statement("s.color = next(s.color);");
		program.check("s.color == Color.Green && s.a == -1i8");
		program.run();
	}

	/// <summary>sizeof の値。</summary>
	TEST_METHOD(SizeOf)
	{
		CheckProgram program("internal enum E { A }");
		for (const auto& [type, size] : std::initializer_list<std::pair<std::string, int>>{ { "int8", 1 }, { "uint8", 1 }, { "char8", 1 }, { "bool", 1 },
			{ "int16", 2 }, { "uint16", 2 }, { "char16", 2 }, { "int32", 4 }, { "uint32", 4 }, { "char32", 4 }, { "float", 4 }, { "E", 4 },
			{ "int64", 8 }, { "uint64", 8 }, { "double", 8 }, { "string8", 8 }, { "string16", 8 }, { "string32", 8 }, { "handle", 8 }, { "int", 4 } }) {
			program.check("sizeof(" + type + ") == " + std::to_string(size) + "i64");
		}
		program.run();
	}

	/// <summary>別のソースで宣言した型を使えること。</summary>
	TEST_METHOD(OtherSource)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib; public func entrypoint(): int32 { const p: Pair = make(Kind.Two); p.a + cast<int32>(p.kind) }");
			directory.write(L"lib.y", "package lib; public func make(kind: Kind): Pair { { a = 40, kind = kind } } public struct Pair { a: int32; kind: Kind; } public enum Kind { One = 1, Two }");
			const ProcessResult result = runCompiler(option + L"main.y lib.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(42, runProcess(directory.path() / L"main.exe", L"", directory).exitCode);
		}
	}
};

/// <summary>クラスのテスト。</summary>
TEST_CLASS(ClassTests)
{
public:
	/// <summary>どの経路でも、所有者を決まった順に 1 回ずつ破棄すること。</summary>
	TEST_METHOD(Destruction)
	{
		CheckProgram program(traceDeclarations);
		int index = 0;
		// 本体を持つ関数に n を渡して呼び出し、破棄と log の順と、残っているオブジェクトが無いことを確認する
		const auto check = [&](const std::string& order, const std::string& body, int n = 0) {
			const std::string name = "f" + std::to_string(index++);
			program.declare("internal func " + name + "(n: int32) { " + body + " }\n");
			program.statement("Log.order = 0u64; " + name + "(" + std::to_string(n) + ");");
			program.check("Log.order == " + order + "u64 && Log.live == 0");
		};
		// 有効範囲の終わりで、宣言と逆の順
		check("321", "const $a: T = new(1u32); const $b: T = new(2u32); const $c: T = new(3u32);");
		check("2914", "const $a: T = new(4u32); if (true) { const $b: T = new(2u32); } log(9u32); const $c: T = new(1u32);");
		// 引数は変数の後に、書いた順と逆に破棄する
		check("321", "take2(new(1u32), new(2u32), 3u32);");
		check("9128", "const $b: T = new(8u32); const $a: T = new(1u32); log(9u32); take($a); const $c: T = new(2u32);");
		// 再代入
		check("1923", "var $a: T = new(1u32); a = new(3u32); log(9u32); const $b: T = new(2u32);");
		check("192", "var $a: T = new(1u32); const $b: T = new(2u32); a = $b; log(9u32);");
		// 受け取らない戻り値は、式全体の評価が終わった後
		check("5197", "log(borrow(make(1u32)) + 4u32); log(9u32); make(7u32);");
		check("9212", "log(borrow(make(1u32)) + borrow(make(2u32)) + 6u32); const x = make(2u32).id;");
		check("519", "log(5u32); if (borrow(make(1u32)) == 1u32) { log(9u32); }");
		check("112", "var i = 0; while (borrow(make(1u32)) == 1u32 && i == 0) { ++i; } log(2u32);");
		check("10", "var x = false && borrow(make(5u32)) == 5u32; x = true && borrow(make(1u32)) == 1u32; log(0u32);");
		// 一部の分岐だけでの移動と、return
		constexpr const char* partialMove = "const $a: T = new(1u32); const $b: T = new(3u32); if (n == 1) { take($a); } log(9u32); const $c: T = new(2u32);";
		check("1923", partialMove, 1);
		check("9231", partialMove, 2);
		check("21", "const $a: T = new(1u32); const $b: T = new(2u32); if (n == 1) { return; } log(9u32);", 1);
		check("21", "const $a: T = new(1u32); if (n == 1) { const $b: T = new(2u32); return; } log(9u32);", 1);
		// 繰り返し
		check("1239", "for (var i = 1u32; i < 4u32; ++i) { const $a: T = new(i); } log(9u32);");
		check("1239", "for (var i = 1u32; i < 9u32; ++i) { const $a: T = new(i); if (i == 3u32) { break; } } log(9u32);");
		check("1525359", "for (var i = 1u32; i < 4u32; ++i) { const $a: T = new(5u32); log(i); if (i < 3u32) { continue; } } log(9u32);");
		check("321", "for (var $a: T = new(1u32); n == 1;) { const $b: T = new(2u32); while (true) { const $c: T = new(3u32); return; } }", 1);
		check("5123", "const $x: T = new(3u32); const $y: T = new(2u32); loop { const $z: T = new(5u32); break; } log(1u32);");
		check("152", "var $x: T = new(1u32); const $y: T = new(2u32); loop { if (n == 1) { x = $y; break; } } log(5u32);", 1);
		// 関数、if、ブロックの値
		check("91", "const $a: T = $make(1u32); log(9u32);");
		check("925", "const $b: T = new(5u32); const $a: T = if (n == 1) $make(2u32) else new(3u32); log(9u32);", 1);
		constexpr const char* values = "const $b: T = $pick(n == 1, new(5u32), new(4u32));"
			" const $a: T = if (n == 1) { const $t: T = new(2u32); $t } else new(3u32); log(9u32);";
		check("4925", values, 1);
		check("5934", values, 2);
		// 引数などを評価している途中で抜ける
		constexpr const char* earlyExit = "take2(new(1u32), if (n == 1) { return; } else new(2u32), 3u32);";
		check("1", earlyExit, 1);
		check("321", earlyExit, 2);
		check("71", "loop { log(borrow(make(1u32)) + if (n == 1) { log(7u32); break; } else 1u32); }", 1);
		// プロパティが所有するオブジェクトは、デストラクタの後に、宣言と逆の順
		check("9321", "const $p: Pair = new(); log(9u32);");
		check("94321", "const $p: Pair = new(); log(9u32); const $h: Holder = new($p, 4u32);");
		check("192345", "const $p: Pair = new(); p.first = new(5u32); log(9u32); p.second = new(4u32);");
		check("8197", "log(8u32); if (true) { const $g: Giver = new(1u32, 7u32); }");
		check("810", "log(8u32); if (true) { const $g: Giver = new(1u32, 0u32); }");
		program.run();
	}

	/// <summary>継承したクラスの生成と破棄の順、基底クラスへの変換、継承したメンバー。</summary>
	TEST_METHOD(Inheritance)
	{
		CheckProgram program(std::string(traceDeclarations) +
			"internal class Leaf: Derived { }\n"
			"internal class Derived: Base {\n"
			"	public prop $own: T = new(4u32);\n"
			"	public prop wide: int64 = 6i64;\n"
			"	public Derived() { log(5u32); }\n"
			"	public Derived(n: int32): base(n + one(), make(6u32)) { log(7u32); }\n"
			"	public Derived($t: T): base($t) { }\n"
			"	public Derived(n: int32, $t: T): base(if (n == 1) { const $u: T = new(9u32); $t } else new(2u32)) { part = new(8u32); }\n"
			"	public ~Derived() { log(8u32); }\n"
			"	public method sum(): int32 { extra + this.extra + read() }\n"
			"	public method asBase(): Base { this }\n"
			"	public method bump() { doubled += 2; ++extra; ++made; }\n"
			"}\n"
			"internal class Base {\n"
			"	public prop $part: T = new(1u32);\n"
			"	public prop small: int8 = 5i8;\n"
			"	protected prop extra: int32;\n"
			"	public static prop made: int32 = 0;\n"
			"	public Base() { extra = 10; log(2u32); }\n"
			"	public Base(n: int32, t: T) { extra = n; log(t.id); }\n"
			"	public Base($t: T) { part = $t; extra = 7; }\n"
			"	public ~Base() { log(3u32); }\n"
			"	public method read(): int32 { extra }\n"
			"	public prop doubled: int32 { get { extra * 2 } set { extra = value / 2; } }\n"
			"}\n"
			"internal class Keeper { public prop $base: Base; public Keeper($d: Derived) { this.base = $d; } }\n"
			"internal class NoMembers { }\n"
			"internal class Tail: NoMembers { public prop $a: T = new(1u32); }\n"
			"internal func $create(): Derived { new() }\n"
			"internal func $upcast($d: Derived): Base { $d }\n"
			"internal func takeBase($b: Base) { }\n"
			"internal func readBase(b: Base): int32 { b.read() }\n");
		int index = 0;
		const auto check = [&](const std::string& order, const std::string& body, int n = 0) {
			const std::string name = "f" + std::to_string(index++);
			program.declare("internal func " + name + "(n: int32) { " + body + " }\n");
			program.statement("Log.order = 0u64; " + name + "(" + std::to_string(n) + ");");
			program.check("Log.order == " + order + "u64 && Log.live == 0");
		};
		check("2508431", "const $d: Derived = new(); log(0u32);");
		check("2508431", "const $d: Leaf = new(); log(0u32);");
		check("901", "log(9u32); const $t: Tail = new(); log(0u32);");
		// base(...) の引数の一時オブジェクトは、基底クラスのコンストラクタの後で破棄する
		check("66708431", "const $d: Derived = new(3); log(0u32);");
		check("108439", "const $d: Derived = new(new(9u32)); log(0u32);");
		check("91508438", "const $d: Derived = new(1, new(5u32)); log(0u32);");
		check("12508438", "const $d: Derived = new(2, new(5u32)); log(0u32);");
		// 基底クラスの変数・引数・プロパティ・戻り値が所有していても、実際のクラスのデストラクタを実行する
		check("2508431", "const $b: Base = $create(); log(0u32);");
		check("2253108431", "var $b: Base = new(); b = $create(); log(0u32);");
		check("2584310", "const $d: Derived = new(); takeBase($d); log(0u32);");
		check("2508431", "const $b: Base = $upcast(new()); log(0u32);");
		check("2508431", "const $k: Keeper = new(new()); log(0u32);");
		constexpr const char* choice = "const $b: Base = if (n == 1) $create() else new(); log(0u32);";
		check("2508431", choice, 1);
		check("2031", choice, 2);

		program.statement("const $d: Derived = new(); const b: Base = d; const $e: Derived = new(20);");
		program.check("d.small == 5i8 && d.wide == 6i64 && d.part.id == 1u32 && d.own.id == 4u32 && b.part.id == 1u32");
		program.check("d.sum() == 30 && d.read() == 10 && b.read() == 10 && readBase(d) == 10 && readBase(e) == 21 && d.asBase().read() == 10 && cast<Base>(e).read() == 21");
		program.statement("d.bump(); d.small = 9i8; Derived.made += 5;");
		program.check("b.read() == 12 && b.doubled == 24 && b.small == 9i8 && d.wide == 6i64 && Base.made == 6 && Leaf.made == 6");
		program.statement("b.doubled = 50; b.part = new(3u32);");
		program.check("d.doubled == 50 && d.part.id == 3u32 && d.own.id == 4u32");
		program.run();
	}

	/// <summary>インタフェースの実装、変換、呼び出し、オーバーライド。</summary>
	TEST_METHOD(Interfaces)
	{
		CheckProgram program(
			"internal struct Pair { x: int32; y: int64; }\n"
			"internal struct Wide { a: int64; b: int64; c: int64; }\n"
			"internal interface Named { method name(): string; }\n"
			"internal interface Shape: Named {\n"
			"	method area(scale: int32): int32;\n"
			"	prop size: int32;\n"
			"	prop kind: int8 { get; }\n"
			"	prop pair: Pair { get; set; }\n"
			"	method wide(w: Wide, flag: bool): Wide;\n"
			"	method isBig(): bool;\n"
			"	prop enabled: bool;\n"
			"	prop total: Wide;\n"
			"}\n"
			"internal interface Counted { prop count: int32 { get; } method bump(); method area(scale: int32): int32; }\n"
			"internal class Square: Shape, Counted {\n"
			"	public prop size: int32 = 3;\n"
			"	public readonly prop kind: int8;\n"
			"	public prop pair: Pair = { x = 1, y = 2i64 };\n"
			"	public prop enabled: bool = true;\n"
			"	public prop total: Wide = { a = 1i64 };\n"
			"	public prop count: int32 = 0;\n"
			"	public Square() { kind = 4i8; size += 2; this.pair.x = 7; }\n"
			"	public method name(): string { \"square\" }\n"
			"	public method area(scale: int32): int32 { size * size * scale }\n"
			"	public method wide(w: Wide, flag: bool): Wide { { a = w.c, b = w.a, c = if (flag) 1i64 else 2i64 } }\n"
			"	public method isBig(): bool { area(1) > 100 }\n"
			"	public method bump() { ++count; count += 1; }\n"
			"	public method self(): Square { this }\n"
			"	public method asShape(): Shape { this }\n"
			"}\n"
			"internal class Tall: Square {\n"
			"	public prop height: int32 = 10;\n"
			"	public prop reads: int32 = 0;\n"
			"	public override method area(scale: int32): int32 { size * height * scale }\n"
			"	public override method name(): string { \"tall\" }\n"
			"	public override prop size: int32 { get { ++reads; height / 2 } set { height = value * 2; } }\n"
			"	public override prop count: int32 = 100;\n"
			"}\n"
			"internal class Taller: Tall, Extra {\n"
			"	public override method area(scale: int32): int32 { -1 }\n"
			"	public method extra(): int32 { 77 }\n"
			"}\n"
			"internal interface Extra { method extra(): int32; method name(): string; }\n"
			"internal func areaOf(s: Shape): int32 { s.area(2) }\n"
			"internal func nameOf(n: Named): string { n.name() }\n"
			"internal func bumpTwice(c: Counted): int32 { c.bump(); c.bump(); c.count }\n"
			"internal func same(s: Shape): Shape { ++calls.n; s }\n"
			"internal class calls { public static prop n: int32 = 0; }\n");
		program.statement("const $q: Square = new(); const s: Shape = q; const n: Named = s; const c: Counted = q;");
		program.check("s.area(1) == 25 && areaOf(q) == 50 && areaOf(s) == 50 && c.area(1) == 25 && n.name() == \"square\" && nameOf(q) == \"square\" && nameOf(s) == \"square\" && s.name() == \"square\"");
		program.check("s.size == 5 && s.kind == 4i8 && s.pair.x == 7 && s.pair.y == 2i64 && s.enabled && q.total.a == 1i64 && s.total.a == 1i64 && s.total.c == 0i64");
		program.statement("s.size = 6; s.pair = { x = 8, y = 9i64 }; s.enabled = false; s.total = { b = 5i64, c = 6i64 };");
		program.check("q.size == 6 && q.pair.x == 8 && q.pair.y == 9i64 && !q.enabled && q.total.a == 0i64 && q.total.b == 5i64 && q.total.c == 6i64");
		program.statement("calls.n = 0; same(s).size += 4; ++same(q).size;");
		program.check("calls.n == 2 && q.size == 11 && s.isBig() && s.size++ == 11 && --s.size == 11 && (s.size = 2) == 2 && q.size == 2");
		program.check("s.wide({ a = 3i64, c = 4i64 }, true).a == 4i64 && s.wide({ a = 3i64 }, true).b == 3i64 && s.wide({ a = 3i64 }, false).c == 2i64 && q.wide({ a = 3i64 }, false).c == 2i64");
		program.check("bumpTwice(q) == 4 && c.count == 4 && q.count == 4 && q.self().asShape().size == 2 && cast<Named>(q).name() == \"square\" && cast<Named>(cast<Shape>(q)).name() == \"square\"");
		// 派生クラスの実装に置き換わる。クラス型を通した場合も、基底クラスの中からの呼び出しも同じ
		program.statement("const $t: Tall = new(); const b: Square = t; const ts: Shape = b;");
		program.check("t.reads == 0 && t.height == 10 && t.size == 5 && b.size == 5 && ts.size == 5 && t.reads == 3");
		program.check("b.area(1) == 50 && ts.area(1) == 50 && b.name() == \"tall\" && nameOf(b) == \"tall\" && b.isBig() == false && t.self().area(2) == 100");
		program.statement("b.size = 30; ts.size += 1;");
		program.check("t.height == 62 && b.isBig() && ts.isBig()");
		program.check("b.count == 100 && bumpTwice(b) == 104 && t.count == 104");
		program.statement("const $z: Taller = new(); const zs: Square = z; const e: Extra = z;");
		program.check("zs.area(1) == -1 && areaOf(z) == -1 && cast<Counted>(z).area(3) == -1 && e.extra() == 77 && e.name() == \"tall\" && zs.size == 5 && zs.asShape().name() == \"tall\"");
		// if の値の変換。else if が続く場合も、すべての分岐を変換する
		for (const char* index : { "1", "2", "3" }) {
			program.declare("internal func pick" + std::string(index) + "(n: int32, q: Square, t: Tall, z: Taller): Named { if (n == 1) q else if (n == 2) { t } else z }\n");
		}
		program.check("pick1(1, q, t, z).name() == \"square\" && pick2(2, q, t, z).name() == \"tall\" && pick3(3, q, t, z).name() == \"tall\"");
		program.statement("const p: Shape = if (q.size == 2) s else ts; const r: Shape = if (q.size == 3) q else if (q.size == 4) q else t; var v: Named = q; v = t;");
		program.check("p.size == 2 && r.name() == \"tall\" && v.name() == \"tall\"");
		program.run();
	}

	/// <summary>インタフェース型の所有者の破棄と、生成・破棄の途中の呼び出し。</summary>
	TEST_METHOD(InterfaceOwnership)
	{
		CheckProgram program(std::string(traceDeclarations) +
			"internal interface I { method id(): uint32; prop item: T { get; } }\n"
			"internal interface J: I { method set($t: T); prop part: T; }\n"
			"internal class A: J {\n"
			"	public prop $part: T = new(1u32);\n"
			"	public prop item: T { get { part } }\n"
			"	public method id(): uint32 { 2u32 }\n"
			"	public method set($t: T) { part = $t; }\n"
			"	public A() { log(id()); }\n"
			"	public ~A() { log(id()); }\n"
			"}\n"
			"internal class B: A {\n"
			"	public prop $own: T = new(4u32);\n"
			"	public override method id(): uint32 { 3u32 }\n"
			"	public B() { log(id()); }\n"
			"	public ~B() { log(id()); }\n"
			"}\n"
			"internal class C: A {\n"
			"	public override prop $part: T = new(5u32);\n"
			"	public C() { part = new(6u32); }\n"
			"	public ~C() { const $p: T = $part; log(7u32); }\n"
			"}\n"
			"internal class Keeper { public prop $i: I; public Keeper($j: J) { i = $j; } public method change($n: I) { i = $n; } }\n"
			"internal class Copy: Hold { public prop $i: I = $makeA(); }\n"
			"internal interface Hold { prop i: I { get; } }\n"
			"internal func $makeA(): A { new() }\n"
			"internal func $makeB(): J { const $b: B = new(); $b }\n"
			"internal func takeI($i: I) { log(i.id()); }\n"
			"internal func takeBoth($i: I, $j: I) { }\n"
			"internal func use(i: I): uint32 { i.id() }\n"
			"internal func $pickOne(n: int32): I { if (n == 1) $makeB() else if (n == 2) $makeB() else $makeB() }\n");
		int index = 0;
		const auto check = [&](const std::string& order, const std::string& body, int n = 0) {
			const std::string name = "f" + std::to_string(index++);
			program.declare("internal func " + name + "(n: int32) { " + body + " }\n");
			program.statement("Log.order = 0u64; " + name + "(" + std::to_string(n) + ");");
			program.check("Log.order == " + order + "u64 && Log.live == 0");
		};
		// コンストラクタとデストラクタの間は、そのクラスの実装を呼び出す
		check("23934210", "const $b: B = new(); log(9u32); if (true) { const $x: J = $b; } log(0u32);");
		check("2303421", "const $j: J = $makeB(); log(0u32);");
		check("23303421", "const $j: I = $makeB(); log(j.id()); log(0u32);");
		check("22210", "takeI($makeA()); log(0u32);");
		check("230334219", "const $b: B = new(); log(0u32); takeI($b); log(9u32);");
		// 受け取らない戻り値は、式全体の評価が終わった後
		check("2334210", "makeB().id(); log(0u32);");
		check("23334210", "log(use(makeB())); log(0u32);");
		check("2303421", "const $k: Keeper = new($makeB()); log(0u32);");
		check("2323421021", "const $k: Keeper = new($makeB()); k.change($makeA()); log(0u32);");
		check("2303421", "const $i: I = $pickOne(n); log(0u32);", 2);
		check("2303421", "const $i: I = $pickOne(n); log(0u32);", 3);
		check("2021", "const $c: Copy = new(); log(0u32);");
		check("221", "takeBoth($makeA(), if (n == 1) { return; } else $makeB());", 1);
		// インタフェースを通した代入はできないので、メソッドで所有権を渡す
		check("21028", "const $a: A = new(); const j: J = a; j.set(new(8u32)); log(0u32);");
		check("2118028", "const $a: A = new(); log(a.item.id); a.part = new(8u32); log(cast<I>(a).item.id); log(0u32);");
		// 置き換えたプロパティは、基底クラスのものとは別の領域を持ち、クラスごとに破棄する
		check("2566607621", "const $c: C = new(); const a: A = c; log(a.part.id); log(cast<J>(c).part.id); log(a.item.id); log(0u32);");
		check("25607921", "const $c: C = new(); const a: A = c; a.part = new(9u32); log(0u32);");
		program.run();
	}

	/// <summary>基底クラスから継承したメンバーによる、インタフェースの実装。</summary>
	TEST_METHOD(InheritedImplementation)
	{
		CheckProgram program(
			"internal struct Big { a: int64; b: int64; c: int64; }\n"
			"internal interface I { method m(b: Big, n: int32): Big; prop stored: int32; prop big: Big; prop computed: int32; method late(): int32; prop fixed: int32 { get; } }\n"
			"internal interface J { method late(): int32; }\n"
			"internal class A: J {\n"
			"	public method m(b: Big, n: int32): Big { { a = b.b, b = cast<int64>(n), c = cast<int64>(stored) } }\n"
			"	public prop stored: int32 = 5;\n"
			"	public prop big: Big = { b = 6i64 };\n"
			"	public prop computed: int32 { get { stored * 2 } set { stored = value / 2; } }\n"
			"	public method late(): int32 { 1 }\n"
			"	public readonly prop fixed: int32;\n"
			"	public A() { fixed = 12; }\n"
			"}\n"
			"internal class B: A, I { public prop tail: int32 = 3; }\n"
			"internal class C: B { public override method late(): int32 { 2 } }\n");
		program.statement("const $b: B = new(); const i: I = b; const $c: C = new(); const ci: I = c; const cj: J = c;");
		program.check("i.m({ b = 4i64 }, 8).a == 4i64 && i.m({ b = 4i64 }, 8).b == 8i64 && i.m({ b = 4i64 }, 8).c == 5i64 && i.stored == 5 && i.big.b == 6i64 && i.computed == 10 && i.fixed == 12");
		program.statement("i.stored = 9; i.big = { c = 1i64 }; i.computed += 2;");
		program.check("b.stored == 10 && b.big.b == 0i64 && b.big.c == 1i64 && b.tail == 3 && i.late() == 1 && b.late() == 1");
		program.check("ci.late() == 2 && cj.late() == 2 && c.late() == 2 && ci.stored == 5 && ci.computed == 10");
		program.run();
	}

	/// <summary>別のソースのインタフェースとクラス。</summary>
	TEST_METHOD(InterfaceSources)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g ", L"-g -O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib;\n"
				"internal class Last: Middle { public override method value(): int32 { step * 2 } }\n"
				"internal func read(v: Value): int32 { v.value() + v.step }\n"
				"internal func $make(): Value { const $l: Last = new(); l.step = 8; $l }\n"
				"internal func test(): int32 { const $v: Value = $make(); const $m: Middle = new(); read(v) + read(m) }\n"
				"public func entrypoint(): int32 { const result = test(); result + Middle.dropped }");
			directory.write(L"middle.y", "package lib;\npublic class Middle: Value { public prop step: int32 = 2; public method value(): int32 { step + 1 } public static prop dropped: int32 = 0; public ~Middle() { ++dropped; } }\n");
			directory.write(L"value.y", "package lib;\npublic interface Value { method value(): int32; prop step: int32; }\n");
			const ProcessResult result = runCompiler(option + L"main.y middle.y value.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(31, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, option.c_str());
		}
	}

	/// <summary>別のソースのクラスの継承。</summary>
	TEST_METHOD(InheritanceSources)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g ", L"-g -O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib; internal class Last: Middle { public Last(): base(5) { } }\n"
				"internal func test(): int32 { const $b: Base = $make(); const $l: Last = new(); b.value() + l.value() + l.step }\n"
				"internal func $make(): Base { const $l: Last = new(); $l }\n"
				"public func entrypoint(): int32 { const result = test(); result + Base.dropped }");
			directory.write(L"middle.y", "package lib;\npublic class Middle: Base { public prop step: int32; public Middle(n: int32) { step = n; } public ~Middle() { ++dropped; } }\n");
			directory.write(L"base.y", "package lib;\npublic class Base { public prop item: int32 = 8; public static prop dropped: int32 = 0; public method value(): int32 { item } public ~Base() { dropped += 10; } }\n");
			const ProcessResult result = runCompiler(option + L"main.y middle.y base.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(43, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, option.c_str());
		}
	}

	/// <summary>プロパティの読み書き、アクセサ、メソッド、関数、this。</summary>
	TEST_METHOD(Members)
	{
		CheckProgram program(
			"internal enum Kind { None, One, Two }\n"
			"internal struct Point { x: int32; y: int64; }\n"
			"internal struct Line { from: Point; to: Point; }\n"
			"internal class Counter {\n"
			"	public prop small: int8 = -1i8;\n"
			"	public prop count: int32;\n"
			"	public prop line: Line = { to = { x = 3 } };\n"
			"	private prop flag: bool = true;\n"
			"	public readonly prop kind: Kind;\n"
			"	public prop name: string16 = \"abc\";\n"
			"	public static prop total: int64 = -5i64;\n"
			"	public static readonly prop limit: float = -1.5f32;\n"
			"	public static prop title: string = \"題\";\n"
			"	public static prop mark: Kind = Kind.Two;\n"
			"	public static prop enabled: bool = true;\n"
			"	public static prop size: uint8 = cast<uint8>(sizeof(Line));\n"
			"	public Counter() { count = 10; kind = Kind.One; }\n"
			"	public Counter(count: int32, kind: Kind) { this.count = count; this.kind = kind; count = 0; }\n"
			"	public Counter(value: int64) { if (value == 1i64) { count = 1; } else { count = 2; } kind = Kind.None; if (value == 3i64) { return; } count += 100; }\n"
			"	public prop twice: int32 { get { ++reads; count * 2 } set { count = value / 2; } }\n"
			"	public prop middle: Point { get { line.to } set { line.to = value; } }\n"
			"	public prop isSet: bool { set { flag = value; } get { return flag; } }\n"
			"	public static prop sum: int64 { get { total } set { total = value + 1i64; } }\n"
			"	public prop reads: int32 = 0;\n"
			"	public method add(n: int32): int32 { this.count += n; count }\n"
			"	public method addTwice(n: int32): int32 { add(n); this.add(n) }\n"
			"	public method pointAt(x: int32): Point { { x = x + count, y = 7i64 } }\n"
			"	public method self(): Counter { this }\n"
			"	public method other(o: Counter): bool { o.flag == flag }\n"
			"	public func square(n: int32): int32 { n * one() * n }\n"
			"	public func quad(n: int32): int32 { square(square(n)) }\n"
			"	public func address(): handle { addressof(square) }\n"
			"}\n"
			"internal class Empty { }\n"
			"internal func next(c: Counter): Counter { ++c.count; c }\n");
		program.statement("const $c: Counter = new();");
		program.check("c.count == 10 && c.small == -1i8 && c.kind == Kind.One && c.name == \"abc\" && c.isSet && c.reads == 0");
		program.check("c.line.to.x == 3 && c.line.to.y == 0i64 && c.line.from.x == 0");
		program.statement("c.twice = 50;");
		program.check("c.count == 25 && c.twice == 50 && c.reads == 1");
		// 対象は 1 回だけ評価し、get と set を 1 回ずつ呼び出す
		program.statement("next(c).twice += 8;");
		program.check("c.count == 30 && c.reads == 2");
		program.check("c.twice++ == 60 && c.count == 30 && ++c.twice == 61 && c.reads == 4");
		program.check("(c.twice = 7) == 7 && c.count == 3");
		program.statement("next(c).count *= 5;");
		program.check("c.count == 20 && next(c).count++ == 21 && c.count == 22");
		program.statement("c.isSet = false;");
		program.check("!c.isSet && (c.isSet = true) && c.isSet");
		program.check("c.middle.x == 3 && c.pointAt(1).x == 23 && c.pointAt(1).y == 7i64");
		program.statement("c.middle = { x = 8, y = 9i64 }; c.line.from = c.middle; c.line.from.x += 1;");
		program.check("c.line.to.x == 8 && c.line.to.y == 9i64 && c.line.from.x == 9 && c.line.from.y == 9i64");
		program.check("c.addTwice(4) == 30 && c.self().self().count == 30");
		program.check("Counter.quad(3) == 81 && t.Counter.square(4) == 16 && Counter.address() != cast<handle>(0)");
		program.check("Counter.total == -5i64 && Counter.limit == -1.5f32 && Counter.title == \"題\" && Counter.mark == Kind.Two && Counter.enabled && Counter.size == 32u8");
		program.statement("Counter.sum = 4i64; Counter.sum += 2i64; ++Counter.total; Counter.mark = Kind.One; Counter.enabled = false; Counter.title = \"x\";");
		program.check("Counter.sum == 9i64 && t.Counter.total == 9i64 && Counter.mark == Kind.One && !Counter.enabled && Counter.title == \"x\"");
		// コンストラクタの選択
		program.statement("const $d: Counter = new(5, Kind.Two); const $e: Counter = new(1i64); const $f: Counter = new(3i64);");
		program.check("d.count == 5 && d.kind == Kind.Two && e.count == 101 && f.count == 2 && c.other(d)");
		program.statement("const $x: Empty = new(); const y: Empty = x;");
		program.run();
	}

	/// <summary>クラスだけのソースがある場合と、別のソースのクラスを使う場合。</summary>
	TEST_METHOD(MultipleSources)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g ", L"-g -O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib; public func entrypoint(): int32 { const $s: Stack = $create(2); s.push(20); s.push(s.top); s.top + Stack.pushed }");
			directory.write(L"lib.y", "package lib;\npublic func $create(first: int32): Stack { const $s: Stack = new(); s.push(first); $s }\n");
			directory.write(L"stack.y", "package lib;\npublic class Stack {\n"
				"	private prop $head: Node = new(0);\n"
				"	public static prop pushed: int32 = 19;\n"
				"	public prop top: int32 { get { head.item } }\n"
				"	public method push(value: int32) { head.item = value; ++pushed; }\n"
				"}\n"
				"internal class Node { public prop item: int32; public Node(value: int32) { item = value; } }\n");
			const ProcessResult result = runCompiler(option + L"main.y lib.y stack.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(42, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, option.c_str());
		}
	}

	/// <summary>仕様の例のうち、段階 1 の範囲のもの（docs/example/002.y のクラス）をコンパイルして実行できること。</summary>
	TEST_METHOD(WindowExample)
	{
		assertExitCode(42, "package MyApplication;\n"
			"import \"user32.dll\" {\n"
			"	internal func DefWindowProc(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64 as \"DefWindowProcW\";\n"
			"	internal func RegisterClassEx(lpWce: handle): uint16 as \"RegisterClassExW\";\n"
			"	internal func SetWindowText(hwnd: handle, title: string16): uint32 as \"SetWindowTextW\";\n"
			"}\n"
			"internal struct WNDCLASSEXW { cbSize: uint32; style: uint32; lpfnWndProc: WNDPROC?; cbClsExtra: int32; cbWndExtra: int32; hInstance: handle;\n"
			"	hIcon: handle; hCursor: handle; hbrBackground: handle; lpszMenuName: string16; lpszClassName: string16; hIconSm: handle; }\n"
			"internal WNDPROC: func(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64;\n"
			"internal func WndProc(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64 { DefWindowProc(hwnd, msg, wParam, lParam) }\n"
			"public class MyWindow {\n"
			"	owner prop hwnd: handle = cast<handle>(0);\n"
			"	public prop caption: string { get { \"caption\" } set { SetWindowText(hwnd, value); } }\n"
			"	public MyWindow() { registerClass(cast<handle>(0)); }\n"
			"	public ~MyWindow() { }\n"
			"	private method registerClass(hInstance: handle) {\n"
			"		const wce: WNDCLASSEXW = { cbSize = cast<uint32>(sizeof(WNDCLASSEXW)), lpfnWndProc = addressof(WndProc), hInstance = hInstance, lpszClassName = \"yExample\", };\n"
			"		RegisterClassEx(addressof(wce));\n"
			"	}\n"
			"	private func myFunc(): int32 { 100 }\n"
			"	public method value(): int32 { myFunc() - 58 }\n"
			"}\n"
			"public func entrypoint(): int32 { const $w: MyWindow = new(); w.caption = \"x\"; if (w.caption == \"caption\") w.value() else 1 }\n");
	}

	/// <summary>クラスも配列も使わないプログラムは、オブジェクトのための関数をインポートしないこと。</summary>
	TEST_METHOD(UnusedRuntime)
	{
		for (const std::string declaration : { "", "internal class C { } ", "internal func f(a: int8[]) { } ", "internal func f() { const $a: int8[] = new(1); } " }) {
			const TemporaryDirectory directory;
			const std::filesystem::path executable = compile(directory, "package t; " + declaration + "public func entrypoint(): int32 { 0 }", false);
			const std::string content = yc::readSourceFile(executable.wstring());
			Assert::AreEqual(!declaration.empty(), content.find("HeapAlloc") != std::string::npos);
		}
	}

	/// <summary>初期値が変換先の範囲に収まらない静的プロパティと、大きすぎるオブジェクトは、異常終了せずに拒否すること。</summary>
	TEST_METHOD(Unsupported)
	{
		std::string structures = "internal struct S0 { a: int8; }\n";
		for (int i = 1; i <= 30; ++i) {
			const std::string next = "S" + std::to_string(i - 1);
			structures += "internal struct S" + std::to_string(i) + " { a: " + next + "; b: " + next + "; }\n";
		}
		for (const auto& [message, source] : std::initializer_list<std::pair<std::string, std::string>>{
			{ "範囲に収まりません", "internal class C { public static prop x: int32 = cast<int32>(1.0e10); }" },
			{ "大きすぎます", "internal class C { public prop a: S30; public prop b: S30; public C(s: S30) { a = s; b = s; } }" } }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package t;\n" + structures + source + "\npublic func entrypoint(): int32 { 0 }\n");
			const ProcessResult result = runCompiler(L"main.y", directory);
			Assert::AreEqual(3, result.exitCode, widen(result.error).c_str());
			Assert::IsTrue(result.error.starts_with("yc: error: ") && result.error.find(message) != std::string::npos, widen(result.error).c_str());
		}
	}
};

/// <summary>配列のテスト。</summary>
TEST_CLASS(ArrayTests)
{
public:
	/// <summary>すべての種類の要素の、既定値、リテラル、読み書き。</summary>
	TEST_METHOD(ElementTypes)
	{
		CheckProgram program("internal struct Small { a: int8; b: int8; c: int8; }\ninternal struct Large { a: int64; s: Small; b: double; }\ninternal enum Kind { A = 1, B, C }\n");
		// 型、値を 3 つ、0 の値
		const std::vector<std::vector<std::string>> types = {
			{ "bool", "true", "(one() == 2)", "true", "false" }, { "int8", "-1i8", "2i8", "-128i8", "0i8" }, { "uint8", "255u8", "2u8", "3u8", "0u8" },
			{ "int16", "-1i16", "2i16", "300i16", "0i16" }, { "uint16", "65535u16", "2u16", "3u16", "0u16" }, { "int32", "-1", "one() + 1", "70000", "0" },
			{ "uint32", "4294967295u32", "2u32", "3u32", "0u32" }, { "int64", "-1i64", "2i64", "5000000000i64", "0i64" }, { "uint64", "18446744073709551615u64", "2u64", "3u64", "0u64" },
			{ "float", "1.5f32", "-2.5f32", "3f32", "0f32" }, { "double", "1.5", "-2.5", "1e300", "0.0" },
			{ "char8", "cast<char8>(97)", "cast<char8>(98)", "cast<char8>(255)", "cast<char8>(0)" }, { "char16", "cast<char16>(97)", "cast<char16>(12354)", "cast<char16>(65535)", "cast<char16>(0)" },
			{ "char32", "cast<char32>(97)", "cast<char32>(128512)", "cast<char32>(1)", "cast<char32>(0)" }, { "string8", "\"a\"u8", "\"bc\"u8", "\"\"u8", "" },
			{ "string16", "\"a\"u16", "\"bc\"u16", "\"\"u16", "" }, { "string32", "\"a\"u32", "\"bc\"u32", "\"\"u32", "" },
			{ "handle", "cast<handle>(1)", "cast<handle>(2)", "cast<handle>(-1)", "cast<handle>(0)" }, { "Kind", "Kind.A", "Kind.B", "Kind.C", "" },
		};
		for (const auto& type : types) {
			program.statement("const $a: " + type[0] + "[] = [" + type[1] + ", " + type[2] + ", " + type[3] + "];");
			program.check("a.length == 3i64 && a[0] == " + type[1] + " && a[one()] == " + type[2] + " && a[2] == " + type[3]);
			program.statement("const $b: " + type[0] + "[] = new(one() + 2);");
			if (!type[4].empty()) program.check("b[0] == " + type[4] + " && b[1] == " + type[4] + " && b[2] == " + type[4]);
			program.statement("b[0] = a[0]; b[2] = a[2]; b[1] = " + type[2] + ";");
			program.check("b.length == 3i64 && b[0] == a[0] && b[1] == a[1] && b[2] == a[2]");
			program.nextFunction();
		}
		// 構造体。前後の要素を書き換えないこと
		program.statement("const $s: Small[] = [{ a = 1i8, c = 3i8 }, { b = 5i8 }, { a = 7i8 }]; s[1].a = 4i8; s[1].c += 6i8; s[one()].b++;");
		program.check("s[0].a == 1i8 && s[0].b == 0i8 && s[0].c == 3i8 && s[1].a == 4i8 && s[1].b == 6i8 && s[1].c == 6i8 && s[2].a == 7i8 && s[2].b == 0i8");
		program.statement("s[2] = s[0]; s[0] = { b = 9i8 };");
		program.check("s[2].a == 1i8 && s[2].c == 3i8 && s[0].a == 0i8 && s[0].b == 9i8 && s[1].a == 4i8");
		program.statement("const $l: Large[] = new(3); l[1] = { a = 1i64, s = s[1], b = 2.5 }; var copy = l[1]; l[1].s.b = 8i8; l[2].s = l[1].s;");
		program.check("l[0].a == 0i64 && l[0].b == 0.0 && l[1].a == 1i64 && l[1].b == 2.5 && l[2].a == 0i64 && l[2].s.b == 8i8 && l[2].s.a == 4i8 && copy.s.b == 6i8");
		program.run();
	}

	/// <summary>引数・戻り値・プロパティと、所有権の受け渡し。</summary>
	TEST_METHOD(Ownership)
	{
		CheckProgram program(
			"internal func sum(v: array<const int32>): int32 { var total = 0; for (var i: int64 = 0; i < v.length; ++i) { total += v[i]; } total }\n"
			"internal func $make(n: int32): int32[] { const $r: int32[] = new(n); for (var i = 0; i < n; ++i) { r[i] = i; } $r }\n"
			"internal func $literal(n: int32): array<const int32> { if (n > 0) { return [n]; } [1, 2] }\n"
			"internal func drop($v: int32[]): int32 { sum(v) }\n"
			"internal func fill(v: int32[], n: int32) { for (var i: int64 = 0; i < v.length; ++i) { v[i] = n; } }\n"
			"internal func same(v: int32[]): int32[] { v }\n"
			"internal class Box {\n"
			"	public prop $items: int32[] = [1, 2, 3];\n	public prop flag: int8 = 1i8;\n	public prop kind: int32 = 0;\n"
			"	public Box() { }\n	public Box($v: int32[]) { items = $v; kind = 1; }\n	public Box(v: array<const int32>, n: int32) { items = new(n); items[0] = v[0]; kind = 2; }\n"
			"	public prop view: int32[] { get { items } }\n	public method $copy(): int32[] { [items[0], items[1]] }\n"
			"}\n");
		program.statement("const $a: int32[] = [10, 22, 5];");
		program.check("sum(a) == 37 && drop([4, 5]) == 9 && drop(new(3)) == 0 && drop($make(4)) == 6 && sum(make(5)) == 10 && make(5)[4] == 4 && make(7).length == 7i64");
		program.check("sum(literal(9)) == 9 && sum(literal(0)) == 3");
		program.statement("fill(a, 7); same(a)[1] = 1;");
		program.check("a[0] == 7 && a[1] == 1 && a[2] == 7");
		program.statement("var $c: array<const int32> = $make(4); const before = sum(c); c = [5]; const between = sum(c); c = $a;");
		program.check("before == 6 && between == 5 && sum(c) == 15");
		program.statement("const $b: Box = new(); b.items[1] = 9; b.view[2] += 1; const $d: int32[] = b.$copy();");
		program.check("sum(b.items) == 14 && sum(d) == 10 && b.items.length == 3i64 && d.length == 2i64");
		program.statement("b.items = $d; const first = sum(b.items); b.items = new(0);");
		program.check("first == 10 && b.items.length == 0i64 && sum(b.items) == 0");
		program.statement("const $e: Box = new($make(3)); const $f: Box = new(c, 2);");
		program.check("e.kind == 1 && sum(e.items) == 3 && f.kind == 2 && f.items[0] == 7 && f.items[1] == 0");
		program.run();
	}

	/// <summary>評価の順序と、1 回だけ評価すること。</summary>
	TEST_METHOD(EvaluationOrder)
	{
		CheckProgram program(std::string(traceDeclarations)
			+ "internal func at(a: int32[], n: uint32): int32[] { log(n); a }\ninternal func value(i: int32, n: uint32): int32 { log(n); i }\n");
		program.statement("const $a: int32[] = new(3);");
		const auto check = [&](const std::string& statement, const std::string& order, const std::string& condition) {
			program.statement("Log.order = 0u64; " + statement);
			program.check("Log.order == " + order + "u64 && " + condition);
		};
		check("at(a, 1u32)[value(0, 2u32)] = value(5, 3u32);", "123", "a[0] == 5");
		check("at(a, 1u32)[value(0, 2u32)] += value(6, 3u32);", "123", "a[0] == 11");
		check("at(a, 1u32)[value(1, 2u32)]++;", "12", "a[1] == 1");
		check("const c = --at(a, 1u32)[value(1, 2u32)];", "12", "a[1] == 0 && c == 0");
		check("const $l: int32[] = [value(7, 1u32), 8, value(9, 2u32)];", "12", "l[0] == 7 && l[1] == 8 && l[2] == 9");
		check("const $n: int32[] = new(value(2, 4u32));", "4", "n.length == 2i64");
		program.run();
	}

	/// <summary>リテラルの途中で抜ける場合と、要素が多い場合。</summary>
	TEST_METHOD(Literals)
	{
		std::string numbers, texts;
		for (int i = 0; i < 1000; ++i) numbers += (i == 0 ? "" : ", ") + (i == 500 ? "n" : std::to_string(i));
		for (int i = 0; i < 50; ++i) texts += (i == 0 ? "\"" : ", \"") + std::string(i, 'x') + "\"";
		CheckProgram program("internal func early(n: int32): int32 { const $a: int32[] = [1, 2, 3, 4, if (n > 0) { return 7; } else { 2 }, 3]; a[4] }\n"
			"internal func skip(n: int32): int32 { var total = 0; for (var i = 0; i < n; ++i) { const $a: int32[] = [i, if (i == 1) { continue; } else if (i == 3) { break; } else i]; total += a[1]; } total }\n"
			"internal func numbers(n: int32): bool { const $a: int32[] = [" + numbers + "]; if (a.length != 1000i64 || a[500] != n) { return false; } a[500] = 500; for (var i = 0; i < 1000; ++i) { if (a[i] != i) { return false; } } true }\n"
			"internal func texts(): bool { const $a: array<const string> = [" + texts + "]; a.length == 50i64 && a[0] == \"\" && a[3] == \"xxx\" && a[49] != a[48] }\n");
		program.check("early(1) == 7 && early(0) == 2 && skip(6) == 2 && skip(1) == 0");
		program.check("numbers(3) && numbers(-1) && texts()");
		program.run();
	}

	/// <summary>使い終わった配列のメモリを、すべて 1 回だけ解放すること。</summary>
	TEST_METHOD(Release)
	{
		CheckProgram program(
			"import \"kernel32.dll\" { internal func GetProcessHeap(): handle; internal func HeapValidate(h: handle, f: uint32, p: handle): int32; internal func HeapSummary(h: handle, f: uint32, p: handle): int32; }\n"
			"internal struct Summary { size: uint32; allocated: uint64; committed: uint64; reserved: uint64; maximum: uint64; }\n"
			"internal func used(): uint64 { var s: Summary = { size = 40u32 }; if (HeapSummary(GetProcessHeap(), 0u32, addressof(s)) == 0) { return 0u64; } s.allocated }\n"
			"internal class Box { public prop $items: int64[] = new(10000); public prop $boxes: array<$Big> = new(20); }\n"
			"internal class Big { public prop $items: int64[] = new(500); }\n"
			"internal func $make(): int64[] { new(10000) }\ninternal func drop($v: int64[]) { }\n"
			"internal func $pick(b: bool): int64[] { const $x: int64[] = new(10000); const $y: int64[] = new(10000); if (b) $x else $y }\n"
			"internal func leave(n: int32): int64 { const $v: int64[] = $make(); const $w: int64[] = [v[0], if (n > 0) { return 1i64; } else 2i64, 3i64]; w.length }\n"
			"internal func cycle(i: int32) {\n"
			"	make(); drop($make()); drop(new(10000)); make().length; const $p: int64[] = $pick(i < 100); var $q: int64[] = new(10000); q = $p; q = new(10000);\n"
			"	const $b: Box = new(); b.items = $q; b.items = $make(); b.boxes[3] = new(); b.boxes = new(10); leave(i - 100);\n"
			"}\n");
		program.statement("cycle(1); const before = used(); for (var i = 0; i < 200; ++i) { cycle(i); } const after = used();");
		program.check("before != 0u64 && after < before + 400000u64");
		program.check("HeapValidate(GetProcessHeap(), 0u32, cast<handle>(0)) != 0");
		program.run();
	}

	/// <summary>オブジェクトを要素とする配列の、生成と破棄の順序と回数。</summary>
	TEST_METHOD(ObjectElements)
	{
		CheckProgram program(std::string(traceDeclarations)
			+ "internal interface Item { prop id: uint32; method twice(): uint32; }\n"
			"internal class N: Item { public static prop next: uint32 = 0u32; public prop head: int8 = 1i8; public prop id: uint32; public N() { ++next; id = next; log(next); } public N(n: uint32) { id = n; } public method twice(): uint32 { id * 2u32 } public ~N() { log(id); } }\n"
			"internal class M: N { public prop $inner: T; public M(n: uint32): base(n) { inner = new(n + 1u32); } public override method twice(): uint32 { id * 3u32 } }\n"
			"internal class Empty { }\ninternal class Node { public prop $kids: array<$Node> = new(0); public prop $t: T; public Node() { t = new(0u32); } public Node(n: uint32) { t = new(n); } }\n"
			"internal class Nodes { public prop $list: array<$N> = new(2); }\n"
			"internal func count(n: int32) { const $a: array<$N> = new(n); log(0u32); }\n"
			"internal func literal() { const $x: T = new(1u32); const $a: array<$T> = [$x, $make(2u32), new(3u32)]; }\n"
			"internal func replace() { const $a: array<$T> = [new(1u32), new(2u32)]; a[0] = new(3u32); log(0u32); a[1] = $make(4u32); log(0u32); }\n"
			"internal func early(n: int32): uint32 { const $k: T = new(9u32); const $a: array<$T> = [new(1u32), if (n == 0) { return 5u32; } else if (n == 1) $k else new(2u32), new(3u32)]; a[1].id }\n"
			"internal func loops() { for (var i = 0; i < 3; ++i) { const $a: array<$T> = [new(1u32), if (i == 1) { continue; } else new(2u32)]; } }\n"
			"internal func interfaces(): uint32 { const $m: M = new(5u32); const $a: array<$Item> = [$m, $new2(), $item(7u32)]; a[1] = $item(3u32); const b: array<const $Item> = a; b[0].twice() + b[1].twice() + b[2].id }\n"
			"internal func $new2(): N { new(2u32) }\ninternal func $item(n: uint32): Item { const $o: N = new(n); $o }\n"
			"internal func tree() { const $r: Node = new(1u32); r.kids = [new(2u32), new(3u32)]; r.kids[0].kids = [new(4u32)]; }\n"
			"internal func $give(): array<$T> { const $a: array<$T> = [new(1u32), new(2u32)]; $a }\n"
			"internal func drop($a: array<const $T>) { log(0u32); }\n"
			"internal func held(c: int32) { give()[c].id; log(0u32); drop($give()); }\n"
			"internal func property() { N.next = 0u32; const $n: Nodes = new(); n.list = [new(8u32)]; log(0u32); }\n"
			"internal func empties(n: int64): int64 { const $e: array<$Empty> = new(n); e[0] = new(); e.length }\n");
		const auto check = [&](const std::string& statement, const std::string& order) {
			program.statement("Log.order = 0u64; " + statement);
			program.check("Log.order == " + order + "u64 && Log.live == 0");
		};
		check("N.next = 0u32; count(3);", "1230321");
		check("count(0);", "0");
		check("literal();", "321");
		check("replace();", "102043");
		// 作りかけの配列を破棄する。まだ書いていない要素は無視する
		check("const e0 = early(0);", "19");
		check("const e1 = early(1);", "391");
		check("const e2 = early(2);", "3219");
		program.check("e0 == 5u32 && e1 == 9u32 && e2 == 2u32");
		check("loops();", "21121");
		check("const s = interfaces();", "27365");
		program.check("s == 28u32");
		check("tree();", "1324");
		check("held(1);", "210021");
		check("property();", "122108");
		program.check("empties(5i64) == 5i64");
		program.run();
	}

	/// <summary>要素のない配列と、引数の無いコンストラクタがないクラスでの使用。</summary>
	TEST_METHOD(EmptyArrays)
	{
		CheckProgram program(std::string(traceDeclarations)
			+ "internal interface Item { }\n"
			"internal class Node { public prop $kids: array<$Node> = []; public prop $items: array<$Item> = new(); public prop $t: T; public Node(n: uint32) { t = new(n); } }\n"
			"internal func $empty(n: int32): int32[] { if (n == 0) { return new(); } else if (n == 1) { return []; } [n] }\n"
			"internal func tree(): int64 { const $r: Node = new(1u32); r.kids = [new(2u32), new(3u32)]; r.kids[1].kids = [new(4u32)]; r.kids[0].kids = new(); r.kids.length + r.kids[0].kids.length + r.items.length }\n");
		program.statement("var $a: int32[] = []; var $b: int32[] = new(); const $c: array<$Item> = []; const $d: array<const $Node> = new();");
		program.check("a.length == 0i64 && b.length == 0i64 && c.length == 0i64 && d.length == 0i64");
		program.statement("a = [1, 2]; b = $a; const first = b.length; b = []; const second = b.length; b = new();");
		program.check("first == 2i64 && second == 0i64 && b.length == 0i64");
		program.check("empty(0).length == 0i64 && empty(1).length == 0i64 && empty(2)[0] == 2");
		program.statement("Log.order = 0u64; const count = tree();");
		program.check("count == 2i64 && Log.order == 1342u64 && Log.live == 0");
		program.run();
	}

	/// <summary>配列の要素の並びを、外部関数と受け渡しできること。</summary>
	TEST_METHOD(Handle)
	{
		CheckProgram program(
			"import \"kernel32.dll\" { internal func copy(to: handle, from: handle, size: uint64) as \"RtlMoveMemory\"; internal func lstrlenA(text: handle): int32;\n"
			"	internal func MultiByteToWideChar(page: uint32, flags: uint32, text: handle, size: int32, buffer: handle, count: int32): int32; }\n"
			"internal struct Pair { a: int8; b: int32; }\ninternal enum Kind { A = 1, B }\n"
			"internal class Box { public prop $items: int16[] = new(4); public method fill(from: handle) { copy(items.handle, from, 8u64); } }\n"
			"internal func $make(n: int32): int32[] { [n, n + 1, n + 2] }\n"
			"internal func pass(a: array<const int32>): handle { a.handle }\n");
		program.statement("const $a: int32[] = [1, 2, 3]; const $b: int32[] = new(3); const zero = b[0]; copy(b.handle, a.handle, 12u64);");
		program.check("zero == 0 && b[0] == 1 && b[1] == 2 && b[2] == 3 && b.length == 3i64 && pass(a) == a.handle && a.handle != b.handle");
		// 一時的な配列は、呼び出しが終わるまで破棄しない
		program.statement("copy(b.handle, make(7).handle, 12u64);");
		program.check("b[0] == 7 && b[1] == 8 && b[2] == 9");
		program.statement("copy(cast<handle>(cast<uint64>(b.handle) + 4u64), a.handle, 4u64);");
		program.check("b[0] == 7 && b[1] == 1 && b[2] == 9");
		program.nextFunction();
		program.statement("const $p: Pair[] = [{ a = 1i8, b = 2 }, { a = 3i8, b = 4 }]; const $q: Pair[] = new(2); copy(q.handle, p.handle, cast<uint64>(sizeof(Pair)) * 2u64);");
		program.check("q[0].a == 1i8 && q[0].b == 2 && q[1].a == 3i8 && q[1].b == 4");
		program.statement("const $k: Kind[] = [Kind.B]; const $l: Kind[] = [Kind.A]; copy(l.handle, k.handle, cast<uint64>(sizeof(Kind)));");
		program.check("l[0] == Kind.B");
		// 0 と 1 以外を書き込まれた bool
		program.statement("const $n: int8[] = [2i8, 0i8]; const $f: bool[] = [false, true]; copy(f.handle, n.handle, 2u64);");
		program.check("f[0] && !f[1]");
		program.statement("const $s: int16[] = [5i16, 6i16, 7i16, 8i16]; const $x: Box = new(); x.fill(s.handle);");
		program.check("x.items[0] == 5i16 && x.items[3] == 8i16");
		program.statement("const $t: array<const uint8> = [97u8, 98u8, 99u8, 0u8]; const $w: uint16[] = new(8); const size = MultiByteToWideChar(65001u32, 0u32, t.handle, -1, w.handle, 8);");
		program.check("lstrlenA(t.handle) == 3 && size == 4 && w[0] == 97u16 && w[2] == 99u16 && w[3] == 0u16");
		program.statement("const $e: int32[] = []; copy(e.handle, make(1).handle, 0u64);");
		program.check("e.handle != cast<handle>(0)");
		program.run();
	}

	/// <summary>所有者どうしのオブジェクトの交換。オブジェクトを生成も破棄もしないこと。</summary>
	TEST_METHOD(Swap)
	{
		CheckProgram program(std::string(traceDeclarations)
			+ "internal interface Item { prop t: T; method number(): uint32; }\n"
			"internal class N: Item { public prop pad: int8 = 1i8; public prop $t: T; public N(n: uint32) { t = new(n); var $o: T = new(n + 1u32); t $$ o; } public method number(): uint32 { t.id } }\n"
			"internal func $item(n: uint32): Item { const $o: N = new(n); $o }\n"
			"internal func at(a: array<$T>, n: uint32): array<$T> { log(n); a }\ninternal func index(i: int32, n: uint32): int32 { log(n); i }\n"
			"internal func exchange($x: T, a: array<$T>) { a[0] $$ x; }\ninternal func both(p: Pair) { p.first $$ p.second }\n");
		int number = 0;
		const auto check = [&](const std::string& order, const std::string& body, int n = 0) {
			const std::string name = "f" + std::to_string(number++);
			program.declare("internal func " + name + "(n: int32) { " + body + " }\n");
			program.statement("Log.order = 0u64; " + name + "(" + std::to_string(n) + ");");
			program.check("Log.order == " + order + "u64 && Log.live == 0");
		};
		check("212", "var $a: T = new(1u32); var $b: T = new(2u32); a $$ b; log(a.id);");
		check("121", "var $a: T = new(1u32); var $b: T = new(2u32); a $$ b; b $$ a; log(a.id);");
		check("123", "const $a: array<$T> = [new(1u32), new(2u32), new(3u32)]; a[0] $$ a[n];", 2);
		check("321", "const $a: array<$T> = [new(1u32), new(2u32), new(3u32)]; a[0] $$ a[n];");
		check("12345", "const $a: array<$T> = [new(1u32), new(2u32), new(3u32), new(4u32), new(5u32)]; for (var i: int64 = 0; i < a.length / 2i64; ++i) { a[i] $$ a[a.length - 1i64 - i]; }");
		check("1325", "const $p: Pair = new(); var $t: T = new(5u32); p.first $$ t;");
		check("312", "const $p: Pair = new(); both(p);");
		check("122", "const $a: array<$T> = [new(1u32)]; exchange(new(2u32), a); log(a[0].id);");
		check("2132", "var $a: array<$T> = [new(1u32)]; var $b: array<$T> = [new(2u32), new(3u32)]; a $$ b; log(cast<uint32>(a.length));");
		check("123456", "const $a: array<$T> = [new(5u32)]; const $b: array<$T> = [new(6u32)]; at(a, 1u32)[index(0, 2u32)] $$ at(b, 3u32)[index(0, 4u32)];");
		// 交換した後の所有権の移動と、分岐
		check("192", "var $a: T = new(1u32); var $b: T = new(2u32); if (n == 1) a $$ b; if (n == 0) { a $$ b } const $c: T = $b; const $d: array<$T> = [$c]; d[0] = new(9u32);");
		// インタフェース。コンストラクタでは、実装するプロパティも交換できる
		check("14525", "var $a: Item = $item(1u32); var $b: Item = $item(4u32); a $$ b; log(a.number());");
		program.run();
	}

	/// <summary>範囲外の添え字と要素数で、異常終了すること。</summary>
	TEST_METHOD(Traps)
	{
		const std::vector<std::string> cases = { "o[n + 2] $$ v;", "v $$ o[-n];", "z[0];", "z[n] = 1;", "a[n + 2];", "a[-n];", "a[n + 2] = 1;", "a[-n] += 1;", "a[n + 2]++;", "a[9223372036854775807i64];", "a[-9223372036854775808i64] = 1;", "s[n + 2].y;", "s[n + 2].y = 1i8;",
			"s[-n] = { x = 1 };", "a[3];", "e[0];", "e[n - 1] = 1;", "make(0i64)[0];",
			// 範囲の検査は、右側の式より先
			"a[n + 2] = quit();",
			"make(-1i64 * n);", "o[n + 2] = new();", "o[-n].x;", "objects(-1i64 * n);", "make(9223372036854775807i64);", "make(2305843009213693952i64 * n);", "make(4611686018427387904i64);", "make(1099511627776i64);" };
		std::string source = "package t;\n"
			"import \"kernel32.dll\" { internal func GetEnvironmentVariableW(name: string16, buffer: handle, size: uint32): uint32; internal func ExitProcess(code: uint32); internal func MulDiv(a: int32, b: int32, c: int32): int32; }\n"
			"internal struct S { x: int32; y: int8; }\ninternal func quit(): int32 { ExitProcess(9u32); 0 }\ninternal func $make(n: int64): int64[] { new(n) }\ninternal class O { public prop x: int32 = 1; }\ninternal func objects(n: int64) { const $a: array<$O> = new(n); }\n"
			"public func entrypoint(): int32 {\n	const n = MulDiv(1, 1, 1); const $a: int32[] = new(3); const $s: S[] = new(3); const $e: int32[] = new(0); const $z: int32[] = []; var $v: O = new(); const $o: array<$O> = new(3); o[n + 1].x = 1; a[n + 1] = 1; s[n - 1].y = 1i8;\n"
			"	const number = GetEnvironmentVariableW(\"YC_TEST_CASE\"u16, cast<handle>(0), 0u32);\n";
		for (size_t i = 0; i < cases.size(); ++i) source += "\tif (number == " + std::to_string(i + 2) + "u32) { " + cases[i] + " }\n";
		source += "\t0\n}\n";
		for (const bool optimize : { false, true }) {
			const TemporaryDirectory directory;
			const std::filesystem::path executable = compile(directory, source, optimize);
			Assert::AreEqual(0, runProcess(executable, L"", directory).exitCode);
			for (size_t i = 0; i < cases.size(); ++i) {
				SetEnvironmentVariableW(L"YC_TEST_CASE", std::wstring(i + 1, L'x').c_str());
				const int exitCode = runProcess(executable, L"", directory).exitCode;
				SetEnvironmentVariableW(L"YC_TEST_CASE", nullptr);
				Assert::AreEqual(uncaughtExitCode, exitCode, (std::wstring(optimize ? L"-O2 " : L"-O0 ") + widen(cases[i])).c_str());
			}
		}
	}

	/// <summary>別のソースの、配列を使う宣言。</summary>
	TEST_METHOD(MultipleSources)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g ", L"-g -O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib;\npublic func entrypoint(): int32 { const $a: P[] = $make(2); a[1].x = 5; const $h: Holder = new($a); const $n: array<const int32> = [1, 2]; const $c: Holder = new($n);\n"
				"	const i: Source = h; total(h.items) + i.read()[0].x + c.count }");
			directory.write(L"lib.y", "package lib;\npublic struct P { x: int32; }\npublic interface Source { method read(): array<const P>; }\n"
				"public class Holder: Source { public prop $items: P[] = new(1); public prop count: int32 = 0; public Holder($p: P[]) { items = $p; } public Holder($n: array<const int32>) { count = n[0] + n[1]; }\n"
				"	public method read(): array<const P> { items } }\n"
				"public func $make(n: int32): P[] { const $r: P[] = new(n); r[0].x = 10; $r }\npublic func total(p: array<const P>): int32 { p[0].x + p[1].x }\n");
			const ProcessResult result = runCompiler(option + L"main.y lib.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(28, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, option.c_str());
		}
	}
};

/// <summary>null のテスト。</summary>
TEST_CLASS(NullTests)
{
public:
	/// <summary>判定、変数・引数・戻り値・if の値での受け渡しと、文字列の null。</summary>
	TEST_METHOD(Values)
	{
		CheckProgram program(
			"import \"kernel32.dll\" { internal func lstrlenW(text: string16): int32; internal func GetModuleHandleW(name: string16): handle; }\n"
			"internal class C { public prop x: int32 = 5; public prop $next: C? = null; public C() { } public C(n: int32) { x = n; } }\n"
			"internal class Texts { public static prop none: string8 = null; public static readonly prop some: string16 = \"a\"u16; public prop text: string32 = null; }\n"
			"internal struct S { a: string16; b: int8; }\n"
			"internal func isNull(c: C?): bool { c is null }\ninternal func value(c: C?): int32 { if (c is null || c.x == 0) -1 else c.x }\n"
			"internal func $make(n: int32): C? { if (n == 0) null else new(n) }\ninternal func pass(c: C?): C? { c }\n"
			"internal func sum(first: C?): int32 { var total = 0; var n: C? = first; while (n is not null) { total += n.x; n = n.next; } total }\n"
			"internal func text(n: int32): string16 { if (n == 0) { return null; } \"abc\"u16 }\n"
			"internal func first(a: int32[]?): int32 { if (a is not null && a.length > 0i64) a[0] else -1 }\ninternal func firstOwned($a: int32[]?): int32 { first(a) }\n");
		program.statement("const $c: C = new(7); var n: C? = null;");
		program.check("n is null && !(n is not null) && isNull(null) && isNull(n) && !isNull(c) && value(null) == -1 && value(c) == 7");
		program.statement("n = c;");
		program.check("n is not null && n.x == 7 && value(n) == 7 && value(pass(n)) == 7 && pass(null) is null");
		program.check("make(0) is null && make(3) is not null && value(make(4)) == 4 && value(if (one() == 1) null else c) == -1 && value(if (one() == 1) c else null) == 7");
		program.statement("const $l: C? = new(1); if (l is not null) { l.next = new(2); const m: C? = l.next; if (m is not null) { m.next = $make(3); } }");
		program.check("sum(l) == 6 && sum(null) == 0");
		program.nextFunction();
		program.check("first(null) == -1 && firstOwned([]) == -1 && firstOwned(null) == -1 && firstOwned([4, 5]) == 4");
		program.statement("const $e: int32[]? = if (one() == 1) null else [1]; const $f: int32[]? = if (one() == 1) [6] else null;");
		program.check("e is null && f is not null && first(f) == 6");
		program.nextFunction();
		// 文字列
		program.statement("const s: S = { b = 1i8 }; const t: S = { a = null }; const $a: string16[] = [null, \"\"u16, \"x\"u16]; const $o: Texts = new();");
		program.check("s.a is null && t.a is null && s.a == t.a && a[0] is null && a[1] is not null && a[0] != a[1] && a[0] == s.a && a[2] == \"x\"u16");
		program.check("Texts.none is null && Texts.some is not null && o.text is null && text(0) is null && text(1) == \"abc\"u16");
		program.check("lstrlenW(null) == 0 && lstrlenW(text(0)) == 0 && GetModuleHandleW(null) != cast<handle>(0)");
		program.statement("Texts.none = \"b\"u8; o.text = \"c\"u32; o.text = null;");
		program.check("Texts.none is not null && o.text is null");
		program.run();
	}

	/// <summary>null を許す所有者が、オブジェクトをちょうど 1 回だけ破棄すること。</summary>
	TEST_METHOD(Ownership)
	{
		CheckProgram program(std::string(traceDeclarations)
			+ "internal class N { public prop $t: T; public prop $next: N? = null; public N(n: uint32) { t = new(n); } }\n"
			"internal func $maybe(n: uint32): T? { if (n == 0u32) { return null; } new(n) }\ninternal func eat($t: T?) { log(9u32); }\n"
			"internal func $list(n: uint32): N? { var $head: N? = null; for (var i: uint32 = n; i > 0u32; --i) { var $o: N? = new(i); if (o is not null) { o.next $$ head; } head $$ o; } $head }\n");
		int number = 0;
		const auto check = [&](const std::string& order, const std::string& body, int n = 0) {
			const std::string name = "f" + std::to_string(number++);
			program.declare("internal func " + name + "(n: int32) { " + body + " }\n");
			program.statement("Log.order = 0u64; " + name + "(" + std::to_string(n) + ");");
			program.check("Log.order == " + order + "u64 && Log.live == 0");
		};
		check("0", "var $a: T? = null; a = null; const $b: T? = $maybe(0u32);");
		check("19", "var $a: T? = new(1u32); a = null; log(9u32);");
		check("12", "var $a: T? = new(1u32); a = new(2u32); a = null;");
		check("91", "eat(new(1u32));");
		check("9", "eat(null);");
		check("1", "maybe(1u32); maybe(0u32);");
		check("21", "const $a: T? = new(1u32); if (n == 0) { const $b: T? = if (n == 0) new(2u32) else null; }");
		check("1", "var $a: T? = new(1u32); if (n == 0) { a = null; }");
		check("1", "var $a: T? = new(1u32); if (n == 1) { a = null; }");
		// プロパティと、交換による取り出し
		check("9321", "const $a: N = new(1u32); a.next = new(2u32); const b: N? = a.next; if (b is not null) { b.next = new(3u32); } log(9u32);");
		check("2931", "const $a: N = new(1u32); a.next = new(2u32); var $taken: N? = new(3u32); a.next $$ taken; taken = null; log(9u32);");
		check("39291", "const $a: N = new(1u32); a.next = new(2u32); var $rest: N? = null; a.next $$ rest; if (rest is not null) { rest.next = new(3u32); rest.next = null; log(9u32); rest = null; } log(9u32);");
		// 連結リスト
		check("4321", "const $l: N? = $list(4u32);");
		check("921", "const $l: N? = $list(2u32); log(9u32);");
		check("0", "const $l: N? = $list(0u32);");
		program.run();
	}

	/// <summary>null を許す値の、インタフェースと基底クラスへの変換。</summary>
	TEST_METHOD(Conversions)
	{
		CheckProgram program(
			"internal interface A { method a(): int32; }\ninternal interface B: A { prop b: int32; }\ninternal interface Other { }\n"
			"internal class Base { public prop pad: int64 = 1; }\n"
			"internal class C: Base, Other, B { public method a(): int32 { b + 1 } public prop b: int32 = 10; }\n"
			"internal func a(v: A?): int32 { if (v is null) { return -1; } v.a() }\ninternal func b(v: B?): int32 { if (v is null) -1 else v.b + a(v) }\ninternal func base(v: Base?): bool { v is null }\n"
			"internal func $make(n: int32): A? { if (n == 0) { return null; } const $c: C? = if (n == 1) null else new(); $c }\n"
			"internal func $create(n: int32): C? { if (n == 0) null else new() }\ninternal func $up($b: B?): A? { $b }\n"
			"internal class Holder { public prop $v: A?; public Holder($c: C?) { v = $c; } }\n");
		program.statement("const $c: C = new(); var n: C? = null; var i: B? = n;");
		program.check("a(null) == -1 && a(n) == -1 && b(n) == -1 && base(n) && i is null && a(i) == -1 && a(c) == 11 && b(c) == 21 && !base(c)");
		program.statement("n = c; i = n; const j: A? = i; const $x: C? = $create(1); const y: C? = if (one() == 1) x else null;");
		program.check("a(n) == 11 && a(i) == 11 && b(i) == 21 && a(j) == 11");
		program.check("make(0) is null && make(1) is null && a(make(2)) == 11 && a(create(0)) == -1 && a(create(1)) == 11");
		program.check("a(cast<A?>(create(0))) == -1 && a(cast<B?>(create(1))) == 11 && a(y) == 11 && a(if (one() == 1) i else null) == 11");
		program.nextFunction();
		program.statement("const $h: Holder = new($create(0)); const $k: Holder = new($create(1)); const $l: Holder = new(null); const $u: A? = $up($create(0)); const $w: A? = $up($two());");
		program.declare("internal func $two(): B? { const $c: C = new(); $c }\n");
		program.check("h.v is null && k.v is not null && a(k.v) == 11 && l.v is null && u is null && w is not null");
		program.run();
	}

	/// <summary>要素に null を許す配列。</summary>
	TEST_METHOD(Arrays)
	{
		CheckProgram program(std::string(traceDeclarations)
			+ "internal interface Item { method id(): uint32; }\ninternal class N: Item { public prop $t: T; public N(n: uint32) { t = new(n); } public method id(): uint32 { t.id } }\n"
			"internal func $item(n: uint32): Item? { const $o: N? = if (n == 0u32) null else new(n); $o }\ninternal func isEmpty(a: array<const $T?>): bool { for (var i: int64 = 0; i < a.length; ++i) { if (a[i] is not null) { return false; } } true }\n"
			"internal func idOf(a: array<$Item?>, i: int32): uint32 { const v: Item? = a[i]; if (v is null) 0u32 else v.id() }\n");
		program.statement("const $a: array<$T?> = new(3); const $i: array<$Item?> = new(2);");
		program.check("a.length == 3i64 && isEmpty(a) && idOf(i, 0) == 0u32 && idOf(i, 1) == 0u32");
		program.statement("a[1] = new(5u32); i[1] = $item(6u32); var $x: T? = null;");
		program.check("!isEmpty(a) && idOf(i, 1) == 6u32");
		program.statement("Log.order = 0u64; a[1] $$ x;");
		program.check("isEmpty(a) && x is not null && x.id == 5u32 && Log.order == 0u64");
		program.statement("a[0] $$ x; a[0] = null;");
		program.check("Log.order == 5u64 && x is null");
		program.nextFunction();
		program.declare("internal func literal() { const $a: array<$T?> = [null, new(1u32), null, null, null, null, new(2u32)]; const $e: array<$T?> = new(); const $b: array<$Item?>? = [$item(0u32), $item(3u32)]; if (b is not null) log(idOf(b, 1)); }\n");
		program.statement("Log.order = 0u64; const live = Log.live; literal();");
		program.check("Log.order == 3321u64 && Log.live == live");
		program.run();
	}
};

namespace {

/// <summary>y-lang の com interface と同じ順にメソッドを宣言した、C++ の COM インタフェース。</summary>
struct __declspec(novtable) IExample : IUnknown {
	virtual int32_t STDMETHODCALLTYPE add(int32_t a, int32_t b) = 0;
	virtual Floats STDMETHODCALLTYPE pair(float a, float b) = 0;
	virtual Three STDMETHODCALLTYPE three(Three value) = 0;
	virtual One STDMETHODCALLTYPE one(One value) = 0;
	virtual Derived STDMETHODCALLTYPE big(Derived value, int8_t n) = 0;
	virtual double STDMETHODCALLTYPE scale(double a, float b) = 0;
	virtual void STDMETHODCALLTYPE note(int64_t value) = 0;
	virtual uint8_t STDMETHODCALLTYPE many(int8_t a, uint16_t b, float c, double d, int64_t e, void* f) = 0;
};

/// <summary>QueryInterface で得る、別の COM インタフェース。</summary>
struct __declspec(novtable) IOther : IUnknown {
	virtual int64_t STDMETHODCALLTYPE twice(int64_t value) = 0;
};

constexpr IID exampleIid{ 0x6F9619FF, 0x8B86, 0xD011, { 0xB4, 0x2D, 0x00, 0xC0, 0x4F, 0xC9, 0x64, 0xFF } };
constexpr IID otherIid{ 0x00112233, 0x4455, 0x6677, { 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF } };

int32_t comReferences = 0; // すべてのオブジェクトの、COM 参照の数
int32_t comObjects = 0; // 破棄していないオブジェクトの数
int64_t comNote = 0; // note に渡された値

/// <summary>参照の数を記録する COM オブジェクト。2 つ目のインタフェースの this は、オブジェクトの先頭ではない。</summary>
class ComObject final : public IExample, public IOther {
public:
	/// <summary>COM 参照が 1 つのオブジェクトを作る。</summary>
	ComObject()
	{
		++comObjects;
		++comReferences;
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override
	{
		if (iid == exampleIid) {
			*result = static_cast<IExample*>(this);
		} else if (iid == otherIid) {
			*result = static_cast<IOther*>(this);
		} else {
			return E_NOINTERFACE; // 出力先を書き換えない、行儀の悪い実装
		}
		AddRef();
		return S_OK;
	}

	ULONG STDMETHODCALLTYPE AddRef() override
	{
		++comReferences;
		return ++count_;
	}

	ULONG STDMETHODCALLTYPE Release() override
	{
		--comReferences;
		const ULONG count = --count_;
		if (count == 0) delete this;
		return count;
	}

	int32_t STDMETHODCALLTYPE add(int32_t a, int32_t b) override
	{
		return a + b;
	}

	Floats STDMETHODCALLTYPE pair(float a, float b) override
	{
		return { b, a };
	}

	Three STDMETHODCALLTYPE three(Three value) override
	{
		return { value.c, value.b, value.a };
	}

	One STDMETHODCALLTYPE one(One value) override
	{
		return { static_cast<uint8_t>(value.a + 1) };
	}

	Derived STDMETHODCALLTYPE big(Derived value, int8_t n) override
	{
		return { { value.base.a + n, value.c }, value.base.b };
	}

	double STDMETHODCALLTYPE scale(double a, float b) override
	{
		return a * b;
	}

	void STDMETHODCALLTYPE note(int64_t value) override
	{
		comNote = value;
	}

	uint8_t STDMETHODCALLTYPE many(int8_t a, uint16_t b, float c, double d, int64_t e, void* f) override
	{
		return a == -1 && b == 60000 && c == 1.5f && d == -2.5 && e == -5000000000 && f == this ? 200 : 0;
	}

	int64_t STDMETHODCALLTYPE twice(int64_t value) override
	{
		return value * 2;
	}

private:
	~ComObject()
	{
		--comObjects;
	}

	ULONG count_ = 1;
};

/// <summary>COM インタフェースを使うプログラムの、先頭の宣言。</summary>
constexpr const char* comDeclarations = "using system;\n"
	"public struct Floats { a: float; b: float; }\n"
	"public struct Three { a: int8; b: int8; c: int8; }\n"
	"public struct One { a: uint8; }\n"
	"public struct Base { a: int64; b: int8; }\n"
	"public struct Derived: Base { c: int8; }\n"
	"public com interface IExample iid \"6F9619FF-8B86-D011-B42D-00C04FC964FF\" {\n"
	"	public method add(a: int32, b: int32): int32;\n"
	"	public method pair(a: float, b: float): Floats;\n"
	"	public method three(value: Three): Three;\n"
	"	public method one(value: One): One;\n"
	"	public method big(value: Derived, n: int8): Derived;\n"
	"	public method scale(a: double, b: float): double;\n"
	"	public method note(value: int64);\n"
	"	public method many(a: int8, b: uint16, c: float, d: double, e: int64, f: handle): uint8;\n"
	"}\n"
	"public com interface IOther iid \"00112233-4455-6677-8899-aabbccddeeff\" { public method twice(value: int64): int64; }\n"
	"public com interface IMissing iid \"00112233-4455-6677-8899-aabbccddee00\" { }\n"
	"import \"yc_tests.dll\" {\n"
	"	internal func testCreateCom(): handle;\n"
	"	internal func testComReferences(): int32;\n"
	"	internal func testComNote(): int64;\n"
	"	internal func testIsExampleIid(iid: handle): int32;\n"
	"}\n"
	"public func $create(): IExample { const $e: IExample? = com.adopt<IExample>(testCreateCom()); if (e is null) { throw<Exception> new(); } com.addRef<IExample>(e) }\n";

/// <summary>DLL を読み込み、run 関数を呼び出して 0 が返ることと、COM 参照が残らないことを確認する。</summary>
void assertComRun(const TemporaryDirectory& directory, const std::wstring& option)
{
	comReferences = 0;
	comObjects = 0;
	// 参照する DLL を、同じフォルダから読み込めるようにする
	const HMODULE module = LoadLibraryExW((directory.path() / L"t.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	Assert::IsNotNull(module, option.c_str());
	const std::unique_ptr<HINSTANCE__, decltype(&FreeLibrary)> releaser(module, &FreeLibrary);
	const FARPROC function = GetProcAddress(module, "t.run");
	Assert::IsNotNull(reinterpret_cast<void*>(function));
	Assert::AreEqual(0, reinterpret_cast<int32_t (*)()>(reinterpret_cast<void*>(function))(), option.c_str());
	Assert::AreEqual(0, comReferences, option.c_str());
	Assert::AreEqual(0, comObjects, option.c_str());
}

/// <summary>COM インタフェースを使うプログラムを、最適化の有無などを変えてコンパイルし、実行する。</summary>
/// <param name="declarations">関数などの宣言。</param>
/// <param name="body">run 関数の本体。正しくない場合に 0 以外を返す。</param>
void assertCom(const std::string& declarations, const std::string& body)
{
	for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
		const TemporaryDirectory directory;
		directory.write(L"t.y", "package t;\n" + std::string(comDeclarations) + declarations + "public func run(): int32 {\n" + body + "\n0 }\n");
		const ProcessResult result = runCompiler(option + L"--target=dll t.y", directory);
		Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
		assertComRun(directory, option);
	}
}

} // namespace

/// <summary>y-lang から呼び出す。COM 参照が 1 つのオブジェクトを作る。</summary>
extern "C" __declspec(dllexport) void* testCreateCom()
{
	return static_cast<IExample*>(new ComObject());
}

/// <summary>y-lang から呼び出す。解放していない COM 参照の数を返す。</summary>
extern "C" __declspec(dllexport) int32_t testComReferences()
{
	return comReferences;
}

/// <summary>y-lang から呼び出す。最後に note に渡された値を返す。</summary>
extern "C" __declspec(dllexport) int64_t testComNote()
{
	return comNote;
}

/// <summary>y-lang から呼び出す。IExample の IID かどうかを返す。</summary>
extern "C" __declspec(dllexport) int32_t testIsExampleIid(const IID* iid)
{
	return *iid == exampleIid ? 1 : 0;
}

/// <summary>関数ポインタのテスト。</summary>
TEST_CLASS(FunctionPointerTests)
{
public:
	/// <summary>代入と呼び出し。いろいろな場所の値を通して呼び出せること。</summary>
	TEST_METHOD(Calls)
	{
		CheckProgram program(
			"internal OP: func(a: int32, b: int32): int32;\n"
			"internal BIG: func(s: Big, o: OP?): Big;\n"
			"internal SMALL: func(s: Small, b: bool, d: double): Small;\n"
			"internal MANY: func(a: int8, b: uint16, c: float, d: double, e: int64, f: uint8): double;\n"
			"internal VOID: func(p: handle);\n"
			"internal struct Big { a: int64; b: int64; c: int64; op: OP?; }\n"
			"internal struct Small { a: int32; b: int32; }\n"
			"internal func add(a: int32, b: int32): int32 { a + b }\n"
			"internal func sub(a: int32, b: int32): int32 { a - b }\n"
			"internal func big(s: Big, o: OP?): Big { var r = s; r.a = s.b; r.b = s.a; r.op = o; r }\n"
			"internal func small(s: Small, b: bool, d: double): Small { { a = if (b) s.b else 0, b = cast<int32>(d) } }\n"
			"internal func many(a: int8, b: uint16, c: float, d: double, e: int64, f: uint8): double { cast<double>(a) + cast<double>(b) + c + d + cast<double>(e) + cast<double>(f) }\n"
			"internal func count(p: handle) { ++C.count; }\n"
			"internal func pick(isAdd: bool): OP { if (isAdd) addressof(add) else addressof(sub) }\n"
			"internal func apply(o: OP, a: int32, b: int32): int32 { o(a, b) }\n"
			"internal class C {\n"
			"	public static prop count: int32 = 0; public static prop last: OP? = null; public static prop zero: OP? = cast<OP?>(cast<handle>(0));\n"
			"	public prop op: OP; public C(o: OP) { op = o; } public C(n: int32) { op = addressof(mine); }\n"
			"	private func mine(a: int32, b: int32): int32 { a * b } public method call(a: int32): int32 { op(a, 2) } }\n");
		program.statement("const p: OP = addressof(add);");
		program.check("p(1, 2) == 3 && (p)(1i8, 2) == 3 && pick(false)(5, 2) == 3 && apply(addressof(sub), 9, 4) == 5 && apply(p, 9, 4) == 13");
		program.statement("const b: BIG = addressof(big); const r = b({ a = 1i64, b = 2i64 }, p); const ro = r.op;");
		program.check("r.a == 2i64 && r.b == 1i64 && ro == p && ro is not null && ro(3, 4) == 7");
		program.check("b({ a = 1i64 }, null).op is null");
		program.statement("const s: SMALL = addressof(small); const t = s({ a = 1, b = 7 }, true, 3.5);");
		program.check("t.a == 7 && t.b == 3");
		program.statement("const m: MANY = addressof(many);");
		program.check("m(-1i8, 60000u16, 1.5f32, -2.5, -5000000000i64, 200u8) == -4999939802.0");
		program.statement("const v: VOID = addressof(count); v(p); v(cast<handle>(0));");
		program.check("C.count == 2");
		// プロパティと配列
		program.check("C.last is null && C.zero is null");
		program.statement("C.last = p; const last = C.last;");
		program.check("last is not null && last(1, 1) == 2");
		program.statement("const $c: C = new(addressof(sub)); const $d: C = new(1);");
		program.check("c.call(5) == 3 && d.call(5) == 10 && c.op(1, 1) == 0");
		program.statement("const $a: array<OP?> = new(2); a[1] = addressof(sub); const e = a[1];");
		program.check("a[0] is null && e is not null && e(4, 1) == 3");
		// 同じ名前の変数があっても、addressof は関数を指す
		program.statement("if (true) { const sub = 5; const q: OP = addressof(sub);");
		program.check("q(sub, 1) == 4");
		program.statement("}");
		program.run();
	}

	/// <summary>比較、null、handle との変換。</summary>
	TEST_METHOD(Values)
	{
		CheckProgram program(
			"internal OP: func(a: int32): int32; internal OTHER: func(a: int32): int32;\n"
			"internal func twice(a: int32): int32 { a * 2 } internal func thrice(a: int32): int32 { a * 3 }\n");
		program.statement("const p: OP = addressof(twice); var n: OP? = null; const o: OP? = null;");
		program.check("p == p && p != n && n == o && !(n != o)");
		program.statement("n = addressof(twice);");
		program.check("p == n && n != o");
		program.statement("n = addressof(thrice);");
		program.check("p != n && sizeof(OP) == 8i64");
		program.statement("const h: handle = p; const z: handle = o; const x = addressof(twice); const y: handle = x;");
		program.check("h == y && h != cast<handle>(0) && z == cast<handle>(0) && cast<OP?>(z) is null");
		program.statement("const c = cast<OTHER?>(h);");
		program.check("c is not null && c(21) == 42");
		program.statement("const i: handle = if (one() == 1) o else h; const j: OP? = if (one() == 2) null else p;");
		program.check("i == cast<handle>(0) && j == p");
		program.run();
	}

	/// <summary>関数ポインタの式を評価してから、引数を左から順に評価すること。</summary>
	TEST_METHOD(EvaluationOrder)
	{
		CheckProgram program(
			"internal OP: func(a: int32, b: int32): int32;\n"
			"internal class L { public static prop order: int32 = 0; }\n"
			"internal func log(n: int32): int32 { L.order = L.order * 10 + n; n }\n"
			"internal func add(a: int32, b: int32): int32 { a + b } internal func sub(a: int32, b: int32): int32 { a - b }\n"
			"internal func get(): OP { log(1); addressof(sub) }\n");
		program.check("get()(log(2), log(3)) == -1 && L.order == 123");
		program.statement("var p: OP = addressof(sub); const q = p(5, if (true) { p = addressof(add); 2 } else 0);");
		program.check("q == 3 && p(5, 2) == 7");
		program.run();
	}

	/// <summary>Windows API から取得した関数を呼び出し、関数を渡せること。</summary>
	TEST_METHOD(WindowsApi)
	{
		assertExitCode(0, "package t;\n"
			"import \"kernel32.dll\" { internal func GetModuleHandleW(name: string16): handle; internal func GetProcAddress(module: handle, name: string8): MULDIV?;\n"
			"	internal func GetAddress(module: handle, name: string8): handle as \"GetProcAddress\"; internal func MulDiv(a: int32, b: int32, c: int32): int32; internal func EnumSystemCodePagesW(callback: CODEPAGE, flags: uint32): int32; }\n"
			"internal MULDIV: func(a: int32, b: int32, c: int32): int32; internal CODEPAGE: func(name: handle): int32;\n"
			"internal class C { public static prop count: int32 = 0; }\n"
			"internal func callback(name: handle): int32 { ++C.count; if (C.count == 3) 0 else 1 }\n"
			"public func entrypoint(): int32 {\n"
			"	const module = GetModuleHandleW(\"kernel32\"u16);\n"
			"	const m = GetProcAddress(module, \"MulDiv\"u8); if (m is null) { return 1; } if (m(6, 4, 3) != 8) { return 2; }\n"
			"	if (GetProcAddress(module, \"None\"u8) is not null || cast<MULDIV?>(GetAddress(module, \"None\"u8)) is not null) { return 3; }\n"
			"	const e: MULDIV = addressof(MulDiv); if (e(6, 4, 3) != 8) { return 4; }\n"
			"	EnumSystemCodePagesW(addressof(callback), 1u32); if (C.count != 3) { return 5; }\n"
			"	0 }\n");
	}

	/// <summary>C 言語の関数との間で、引数、戻り値、構造体のフィールドとして受け渡せること。</summary>
	TEST_METHOD(CompatibleWithC)
	{
		const std::string source = "package t;\n"
			"public struct Three { a: int8; b: int8; c: int8; } public struct Table { value: int32; function: Calculate?; }\n"
			"public Calculate: func(value: Three, other: int32): int32;\n"
			"import \"yc_tests.dll\" { internal func testCallBack(function: Calculate, value: int32): int32; internal func testSum(value: Three, other: int32): int32;\n"
			"	internal func testChoose(exists: bool): Calculate?; internal func testCallTable(table: handle): int32; }\n"
			"internal func product(value: Three, other: int32): int32 { (value.a + value.b + value.c) * other }\n"
			"public func run(): int32 {\n"
			"	if (testCallBack(addressof(product), 10) != 60 || testCallBack(addressof(testSum), 10) != 16) { return 1; }\n"
			"	const c = testChoose(true); if (c is null || c({ a = 1i8, b = 2i8, c = 3i8 }, 4) != 10 || testCallBack(c, 1) != 7) { return 2; }\n"
			"	if (testChoose(false) is not null) { return 3; }\n"
			"	var t: Table = { value = 7 }; if (testCallTable(addressof(t)) != -1) { return 4; }\n"
			"	const f = t.function; if (f is null || f({ a = 1i8 }, 1) != 2) { return 5; }\n"
			"	t.function = addressof(product); if (testCallTable(addressof(t)) != 42) { return 6; }\n"
			"	0 }\n"
			"public func call(function: Calculate?): int32 { if (function is null) { return -1; } function({ a = 5i8 }, 6) }\n"
			"public func get(): Calculate { addressof(product) }\n";
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g " }) {
			const TemporaryDirectory directory;
			directory.write(L"t.y", source);
			const ProcessResult result = runCompiler(option + L"--target=dll t.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			const HMODULE module = LoadLibraryW((directory.path() / L"t.dll").c_str());
			Assert::IsNotNull(module, option.c_str());
			// 失敗しても DLL を解放してからディレクトリを消す
			const std::unique_ptr<HINSTANCE__, decltype(&FreeLibrary)> releaser(module, &FreeLibrary);
			const auto find = [&]<typename Function>(Function, const char* name) {
				const FARPROC function = GetProcAddress(module, name);
				Assert::IsNotNull(reinterpret_cast<void*>(function), widen(name).c_str());
				return reinterpret_cast<Function>(reinterpret_cast<void*>(function));
			};
			using Run = int32_t (*)();
			using Call = int32_t (*)(Calculate);
			using Get = Calculate (*)();
			Assert::AreEqual(0, find(Run{}, "t.run")(), option.c_str());
			Assert::AreEqual(11, find(Call{}, "t.call")(&testSum), option.c_str());
			Assert::AreEqual(-1, find(Call{}, "t.call")(nullptr), option.c_str());
			Assert::AreEqual(24, find(Get{}, "t.get")()({ 1, 2, 3 }, 4), option.c_str());
		}
	}

	/// <summary>別のソースで宣言した関数ポインタ型と関数を使えること。</summary>
	TEST_METHOD(MultipleSources)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g ", L"-g -O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib;\ninternal func sub(a: int32, b: S): int32 { a - b.x }\n"
				"public func entrypoint(): int32 { const p: OP = addressof(add); const $h: Holder = new(addressof(sub)); p(1, { x = 2 }) * 10 + h.op(9, { x = 4 }) + run(p) }");
			directory.write(L"lib.y", "package lib;\ninternal OP: func(a: int32, b: S): int32; internal struct S { x: int32; }\n"
				"internal func add(a: int32, b: S): int32 { a + b.x } internal func run(p: OP): int32 { p(3, { x = 4 }) }\n"
				"internal class Holder { public prop op: OP; public Holder(o: OP) { op = o; } }\n");
			const ProcessResult result = runCompiler(option + L"main.y lib.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(42, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, option.c_str());
		}
	}
};

/// <summary>COM インタフェースのテスト。</summary>
TEST_CLASS(ComTests)
{
public:
	/// <summary>C++ の COM オブジェクトのメソッドを呼び出せること。小さな構造体も、隠しポインタで返ること。</summary>
	TEST_METHOD(Calls)
	{
		assertCom("", "const $e: IExample = $create();\n"
			"if (e.add(40, 2) != 42) { return 1; }\n"
			"const p = e.pair(1.5f32, 2.5f32); if (p.a != 2.5f32 || p.b != 1.5f32) { return 2; }\n"
			"const t = e.three({ a = 1i8, b = 2i8, c = 3i8 }); if (t.a != 3i8 || t.b != 2i8 || t.c != 1i8) { return 3; }\n"
			"if (e.one({ a = 9u8 }).a != 10u8) { return 4; }\n"
			"const d = e.big({ a = 5000000000i64, b = 4i8, c = 5i8 }, -1i8); if (d.a != 4999999999i64 || d.b != 5i8 || d.c != 4i8) { return 5; }\n"
			"if (e.scale(3.0, 0.5f32) != 1.5) { return 6; }\n"
			"e.note(-7i64); if (testComNote() != -7i64) { return 7; }\n"
			"if (e.many(-1i8, 60000u16, 1.5f32, -2.5, -5000000000i64, com.pointer(e)) != 200u8) { return 8; }\n"
			"if (testIsExampleIid(com.iid<IExample>()) != 1 || testIsExampleIid(com.iid<IOther>()) != 0) { return 9; }\n");
	}

	/// <summary>組み込み操作と、COM 参照の数。</summary>
	TEST_METHOD(References)
	{
		assertCom("internal func take($e: IExample) { }\n"
			"internal func borrow(e: IExample): int32 { e.add(testComReferences(), 0) }\n"
			"internal func $pass($e: IExample, $f: IExample, first: bool): IExample { if (first) $e else $f }\n",
			"if (testComReferences() != 0) { return 1; }\n"
			"if (true) { const $e: IExample = $create(); if (testComReferences() != 1 || borrow(e) != 1) { return 2; } }\n"
			"if (testComReferences() != 0) { return 3; }\n"
			// 0 は null になる
			"if (true) { const $n: IExample? = com.adopt<IExample>(cast<handle>(0)); const b: IExample? = com.borrow<IExample>(cast<handle>(0)); if (n is not null || b is not null) { return 4; } }\n"
			"var $e: IExample = $create(); const $f: IExample = com.addRef<IExample>(e); if (testComReferences() != 2 || com.pointer(e) != com.pointer(f)) { return 5; }\n"
			"const b: IExample? = com.borrow<IExample>(com.pointer(e)); if (b is null) { return 6; } if (b.add(1, 1) != 2 || testComReferences() != 2) { return 7; }\n"
			// 置き換え、移動、式の途中の値
			"e = $create(); if (testComReferences() != 2 || com.pointer(e) == com.pointer(f)) { return 8; }\n"
			"take($e); if (testComReferences() != 1) { return 9; }\n"
			"if (create().add(1, 2) != 3) { return 10; } if (testComReferences() != 1) { return 16; }\n"
			"take(com.addRef<IExample>(f)); if (testComReferences() != 1) { return 11; }\n"
			"if (true) { const $g: IExample = $pass($create(), com.addRef<IExample>(f), false); if (testComReferences() != 2 || com.pointer(g) != com.pointer(f)) { return 12; } }\n"
			"if (true) { var $x: IExample? = null; var $y: IExample? = com.addRef<IExample>(f); x $$ y; if (x is null || y is not null || testComReferences() != 2) { return 13; } }\n"
			"for (var i: int32 = 0; i < 3; ++i) { const $l: IExample? = if (i == 1) null else com.adopt<IExample>(testCreateCom()); if (i == 0) { continue; } if (testComReferences() != (if (i == 1) 1 else 2)) { return 14; } }\n"
			"if (testComReferences() != 1) { return 15; }\n");
	}

	/// <summary>QueryInterface。失敗した場合は、出力先が 0 になること。</summary>
	TEST_METHOD(Query)
	{
		assertCom("", "const $e: IExample = $create(); var raw: handle = cast<handle>(1);\n"
			"if (com.query<IOther>(e, addressof(raw)) != 0 || testComReferences() != 2) { return 1; }\n"
			"if (true) { const $o: IOther? = com.adopt<IOther>(raw); if (o is null) { return 2; } if (o.twice(21i64) != 42i64 || com.pointer(o) == com.pointer(e)) { return 3; }\n"
			"var back: handle = cast<handle>(0); if (com.query<IExample>(o, addressof(back)) != 0 || back != com.pointer(e)) { return 4; } const $b: IExample? = com.adopt<IExample>(back); }\n"
			"if (testComReferences() != 1) { return 5; }\n"
			"if (com.query<IMissing>(e, addressof(raw)) >= 0 || raw != cast<handle>(0)) { return 6; }\n");
	}

	/// <summary>例外と finally で有効範囲を抜けるときに、1 回だけ解放すること。</summary>
	TEST_METHOD(Exceptions)
	{
		assertCom("internal func fail(): int32 { throw<Exception> new(); }\n"
			"internal func two($a: IExample, n: int32) { }\n"
			"internal func $leave(): IExample { const $e: IExample = $create(); try { return $e; } finally { fail(); } }\n"
			"internal func $keep(): IExample { const $e: IExample = $create(); try { return $e; } finally { testComReferences(); } }\n",
			"try { const $e: IExample = $create(); e.add(1, fail()); return 1; } catch { }\n"
			"if (testComReferences() != 0) { return 2; }\n"
			"try { two($create(), fail()); return 3; } catch { }\n"
			"if (testComReferences() != 0) { return 4; }\n"
			"try { const $e: IExample = $leave(); return 5; } catch { }\n"
			"if (testComReferences() != 0) { return 6; }\n"
			"if (true) { const $e: IExample = $keep(); if (testComReferences() != 1) { return 7; } }\n"
			"const $v: IExample = try { $create() } finally { testComReferences(); }; if (testComReferences() != 1) { return 8; }\n");
	}

	/// <summary>クラスのプロパティが COM 参照を所有すること。</summary>
	TEST_METHOD(Properties)
	{
		assertCom("public interface Source { prop e: IExample { get; } prop last: IExample?; }\n"
			"public class Holder: Source { public prop $e: IExample; public prop $last: IExample? = null; public prop $plain: IExample? = null; public Holder($e: IExample) { this.e = $e; } }\n",
			"if (true) { const $h: Holder = new($create()); const s: Source = h; if (testComReferences() != 1 || s.e.add(2, 3) != 5) { return 1; }\n"
			"h.last = $create(); h.last = com.addRef<IExample>(s.e); h.plain = $create(); if (testComReferences() != 3) { return 2; }\n"
			"h.plain = null; if (testComReferences() != 2) { return 3; } }\n"
			"if (testComReferences() != 0) { return 4; }\n");
	}

	/// <summary>別の DLL で宣言した COM インタフェースを使えること。</summary>
	TEST_METHOD(Library)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"lib.y", "package lib;\n" + std::string(comDeclarations) + "public class Holder { public prop $e: IExample; public Holder($e: IExample) { this.e = $e; } }\n");
			const ProcessResult library = runCompiler(option + L"--target=dll lib.y", directory);
			Assert::AreEqual(0, library.exitCode, widen(library.error).c_str());
			directory.write(L"t.y", "package t; using lib;\n"
				"internal class Mine: Holder { public Mine($e: IExample): base($e) { } }\n"
				"public func run(): int32 { const $h: Mine = new($create()); const $e: IExample = $create(); if (e.pair(1.0f32, 2.0f32).a != 2.0f32 || h.e.add(1, 2) != 3) { return 1; }\n"
				"var raw: handle = cast<handle>(0); if (com.query<IOther>(e, addressof(raw)) != 0) { return 2; } const $o: IOther? = com.adopt<IOther>(raw); if (o is null) { return 3; } if (o.twice(4i64) != 8i64) { return 4; } 0 }\n");
			const ProcessResult result = runCompiler(option + L"--target=dll -r lib.dll t.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			assertComRun(directory, option);
		}
	}
};

/// <summary>文字列の連結・複製・部分文字列と、所有権のテスト。</summary>
TEST_CLASS(StringTests)
{
	/// <summary>使用中のヒープのブロックを数える関数と、文字列を受け渡しする関数。</summary>
	/// <remarks>解放し忘れた文字列があるとブロックの数が増え、2 回解放すると HeapValidate が失敗するか異常終了する。</remarks>
	static constexpr const char* declarations =
		"import \"kernel32.dll\" {\n"
		"	internal func GetProcessHeap(): handle;\n"
		"	internal func HeapWalk(heap: handle, entry: handle): int32;\n"
		"	internal func HeapAlloc(heap: handle, flags: uint32, size: int64): handle;\n"
		"	internal func HeapValidate(heap: handle, flags: uint32, memory: handle): int32;\n"
		"	internal func lstrlenW(text: string16): int32;\n"
		"	internal func RtlMoveMemory(to: handle, from: handle, size: int64);\n"
		"}\n"
		"internal struct Entry { data: handle; size: uint32; overhead: uint8; region: uint8; flags: uint16; a: int64; b: int64; c: int64; }\n"
		"internal func blocks(): int32 {\n"
		"	if (HeapValidate(GetProcessHeap(), 0u32, cast<handle>(0)) == 0) { return -1; }\n"
		"	var entry: Entry = { size = 0u32 };\n"
		"	var count = 0;\n"
		"	while (HeapWalk(GetProcessHeap(), addressof(entry)) != 0) { if ((entry.flags & 4u16) != 0u16) { ++count; } }\n"
		"	count\n"
		"}\n"
		"internal func $make(text: string): string { new(text) }\n"
		"internal func $pick(c: bool, $a: string, $b: string): string { if (c) $a else $b }\n"
		"internal func take($s: string): int64 { s.length }\n"
		"internal func take2($a: string, $b: string): int64 { a.length * 10 + b.length }\n"
		"internal func borrow(s: string): int64 { s.length }\n"
		"internal func same(s: string): string { s }\n"
		"internal func fail(): string { throw<Exception> new(\"失敗\" + \"した\"); }\n"
		"internal func failNumber(): int64 { throw<Exception> new(); }\n"
		"internal class Person {\n"
		"	public prop $name: string;\n"
		"	public prop $nick: string = \"n\" + \"k\";\n"
		"	public prop title: string = \"t\";\n"
		"	public static prop $shared: string = null;\n"
		"	public static prop seen: int64 = 0;\n"
		"	public prop assigned: string { get { title } set { seen = value.length; } }\n"
		"	public Person(name: string) { this.name = name + \"!\"; }\n"
		"	public Person(name: string, c: int32) { this.name = new(name); if (c == 0) { throw<Exception> new(); } }\n"
		"}\n"
		"internal struct Label { text: string; n: int32; }\n";

	/// <summary>文を 1 つの関数に入れ、繰り返し実行しても、使用中のブロックが増えないことの検査を追加する。</summary>
	static void checkBalanced(CheckProgram& program, int& number, const std::string& body)
	{
		const std::string name = "body" + std::to_string(number++);
		program.declare("internal func " + name + "() {\n" + body + "\n}\n");
		// 1 回目に、Windows などが使い続けるメモリを確保することがある
		const std::string before = "before" + std::to_string(number);
		program.statement(name + "(); const " + before + " = blocks(); " + name + "(); " + name + "(); check(" + std::to_string(200 + number) + "u32, blocks() == " + before + ");");
	}

public:
	/// <summary>連結した内容と、長さ・添え字・handle・比較。</summary>
	TEST_METHOD(Contents)
	{
		CheckProgram program(declarations, "using system;\n");
		program.statement("var n: string = null; const e = \"\"; var $s: string = \"ab\" + \"cd\";");
		for (const char* condition : {
			"s == \"abcd\"", "s.length == 4i64", "lstrlenW(s) == 4", "\"a\" + \"b\" + \"c\" + s == \"abcabcd\"", "(\"a\" + \"b\").length == 2i64",
			"n + n == \"\"", "n + n is not null", "n + \"x\" == \"x\"", "\"x\" + n == \"x\"", "(e + e).length == 0i64", "n.length == 0i64", "e.length == 0i64",
			"n.handle == cast<handle>(0)", "e.handle != cast<handle>(0)", "\"a\"u8 + \"あ\"u8 == \"aあ\"u8", "(\"a\"u8 + \"あ\"u8).length == 4i64",
			"\"a\"u32 + \"😀\"u32 == \"a😀\"u32", "(\"a\"u32 + \"😀\"u32).length == 2i64", "(\"a\"u16 + \"😀\"u16).length == 3i64",
			"s[0] == 'a'", "s[3] == 'd'", "s[s.length - 1] == 'd'", "\"xyz\"[one()] == 'y'", "(s + \"z\")[4] == 'z'", "\"aあ\"u8[1] == cast<char8>(0xe3)", "\"a😀\"u32[1] == '😀'u32",
			"s.substring(1, 2) == \"bc\"", "s.substring(4, 0) == \"\"", "s.substring(0, 4) == s", "n.substring(0, 0) is not null", "\"a\"u8.substring(0, 1) == \"a\"u8",
			"\"あい\"u32.substring(1, 1) == \"い\"u32", "(s + \"ef\").substring(3, 3).length == 3i64", "s.substring(one(), 1i8) == \"b\"",
			"borrow(s + s) == 8i64", "same(s) + \"!\" == \"abcd!\"",
		}) program.check(condition);
		program.statement("s += \"ef\"; s += s;");
		program.check("s == \"abcdefabcdef\"");
		program.statement("s = n + s.substring(0, 1); s = \"<\" + s + \">\";");
		program.check("s == \"<a>\"");
		program.run();
	}

	/// <summary>文字リテラルと、文字の大小比較。</summary>
	TEST_METHOD(Characters)
	{
		CheckProgram program(
			"internal class C { public static prop c: char16 = 'z'; public static prop w: char32 = '😀'u32; }\n"
			"internal func isDigit(c: char16): bool { c >= '0' && c <= '9' }\n");
		for (const char* condition : {
			"cast<int32>('A') == 65", "cast<int32>('\\n'u8) == 10", "cast<int32>('\\'') == 39", "cast<int32>('\"') == 34", "cast<int32>('あ') == 0x3042", "cast<uint32>('😀'u32) == 0x1f600u32",
			"'\\u3042' == 'あ'", "cast<int32>('\\0') == 0", "C.c == 'z'", "C.w == '😀'u32", "isDigit('5')", "!isDigit('a')", "!isDigit('/')",
			"'a' < 'b'", "!('a' < 'a')", "'a' <= 'a'", "'b' > 'a'", "'b' >= 'b'",
			// 符号なしで比べる
			"cast<char8>(255) > 'a'u8", "cast<char16>(0xffff) > 'a'u16", "cast<char32>(4294967295u32) > 'a'u32", "cast<char8>(0x80 * one()) >= cast<char8>(0x7f * one())",
		}) program.check(condition);
		program.run();
	}

	/// <summary>new() による複製と、外部のメモリからの作成。</summary>
	TEST_METHOD(Copies)
	{
		CheckProgram program(declarations, "using system;\n");
		program.statement("var n: string = null; var $s: string = new(\"abc\"); var $b: char16[] = ['x', 'y', '\\0', 'z', '\\0'];");
		program.statement("var $t: string = new(b.handle); var $u: string = new(b.handle, 4); var $v: string = new(b.handle, 0i8); var $w: string = new(n);");
		program.statement("var $x: string = new(cast<handle>(0)); var $y: string = new(cast<handle>(0), 3); var $z: string = new(\"\");");
		for (const char* condition : { "s == \"abc\"", "s.handle != \"abc\".handle", "t == \"xy\"", "u == \"xy\\0z\"", "u.length == 4i64", "v == \"\"", "w is null", "x is null", "y is null", "z == \"\"" }) program.check(condition);
		program.statement("var $b8: char8[] = ['a'u8, '\\0'u8]; var $b32: char32[] = ['😀'u32, 'b'u32, '\\0'u32];");
		program.statement("var $s8: string8 = new(b8.handle); var $s32: string32 = new(b32.handle); var $c8: string8 = new(s8);");
		program.check("s8 == \"a\"u8 && s32 == \"😀b\"u32 && c8 == s8");
		program.statement("b[0] = 'q';");
		program.check("t == \"xy\"");
		program.run();
	}

	/// <summary>範囲の外の値などで発生する例外。</summary>
	TEST_METHOD(Exceptions)
	{
		CheckProgram program(declarations, "using system;\n");
		int index = 0;
		const auto check = [&](const std::string& exception, const std::string& expression) {
			const std::string name = "case" + std::to_string(index++);
			program.declare("internal func " + name + "(): bool { const n: string = null; const $s: string = new(\"abc\"); try { " + expression + "; return false; } catch (e: " + exception + ") { return true; } catch { return false; } }\n");
			program.check(name + "()");
		};
		for (const char* expression : { "s[3]", "s[-1]", "n[0]", "\"\"[0]", "s.substring(0, 4)", "s.substring(4, 0)", "s.substring(-1, 1)", "s.substring(1, -1)", "s.substring(3, 1)", "n.substring(0, 1)", "n.substring(1, 0)",
			"s.substring(1, 9223372036854775807i64)", "s.substring(9223372036854775807i64, 1)" }) check("IndexOutOfRangeException", expression);
		check("ArgumentException", "const $t: string = new(s.handle, -1)");
		check("ArgumentException", "const $t: string = new(cast<handle>(0), -1)");
		check("OutOfMemoryException", "const $t: string = new(s.handle, 9223372036854775807i64)");
		check("OutOfMemoryException", "const $t: string = new(s.handle, 4611686018427387000i64)");
		program.run();
	}

	/// <summary>所有権の移動・交換・再代入と、途中で受け取られない文字列の破棄。</summary>
	TEST_METHOD(Ownership)
	{
		CheckProgram program(declarations, "using system;\n");
		// 解放し忘れを数えられること
		program.statement("const unbalanced = blocks(); const leaked: handle = HeapAlloc(GetProcessHeap(), 0u32, 8i64);");
		program.check("blocks() == unbalanced + 1");
		int number = 0;
		for (const char* body : {
			"const $s: string = \"a\" + \"b\";",
			"\"a\" + \"b\" + \"c\" + \"d\"; \"abc\".substring(0, 1); make(\"a\");",
			"var $s: string = \"a\" + \"b\"; s += \"c\"; s += s; s = s + s.substring(0, 1); s = null; s += \"z\"; check(100u32, s == \"z\");",
			"var $r = $make(\"a\"); var $t: string = $r; var $s: string = \"q\" + t; s $$ t; check(101u32, s == \"a\" && t == \"qa\");",
			"check(102u32, take(\"a\" + \"b\") == 2i64); check(103u32, take2(new(\"abc\"), \"x\" + \"y\") == 32i64);",
			"var $s: string = new(\"ab\"); check(105u32, take($s) == 2i64); check(106u32, take(\"abc\".$substring(1, 2)) == 2i64);",
			"const $s: string = $pick(one() == 1, \"a\" + \"b\", new(\"c\")); check(107u32, s == \"ab\");",
			"const $s: string = if (one() == 1) { const $t: string = new(\"x\"); t + \"y\" } else \"a\" + \"b\"; check(108u32, s == \"xy\");",
			"const $s: string = try { make(\"a\") + \"b\" } catch { return; } finally { take(\"f\" + \"g\"); }; check(109u32, s == \"ab\");",
			"for (var i = 0; i < 5; ++i) { const $s: string = \"a\" + \"b\"; if (i == 2) { continue; } if (borrow(s + \"c\") == 3i64 && i == 3) { break; } }",
			"var i = 0; while (make(\"a\") + \"b\" == \"ab\" && i < 3) { ++i; } check(110u32, i == 3);",
			"if (one() == 2 && \"a\" + \"b\" == \"ab\") { return; } if (one() == 1 || \"a\" + \"b\" == \"ab\") { return; }",
			// プロパティ、フィールド、配列
			"const $p: Person = new(\"bob\"); p.name += \"?\"; p.nick = $make(p.name); p.nick $$ p.name; check(111u32, p.name == \"bob!?\"); p.title = p.name; p.assigned = \"a\" + \"bc\"; check(112u32, Person.seen == 3i64);",
			"Person.shared = \"a\" + \"b\"; Person.shared += \"c\"; check(113u32, Person.shared == \"abc\"); Person.shared = null;",
			"const $s: string = \"a\" + \"b\"; const l: Label = { text = s }; check(114u32, l.text == \"ab\");",
			"var $a: array<$string> = [\"a\" + \"b\", null, new(\"c\"), $make(\"d\")]; a[1] = \"e\" + \"f\"; a[1] += \"g\"; a[0] $$ a[1]; check(115u32, a[0] == \"efg\" && a[1] == \"ab\" && a[3] == \"d\");",
			"const $a: array<$string> = new(3); check(116u32, a[0] is null && a[2] is null); a[2] = new(\"x\"); const b: array<$string> = a; check(117u32, b[2].length == 1i64);",
			"const $s: string = \"a\" + \"b\"; const $a: string[] = [s, \"c\", s]; a[1] = s; check(118u32, a[1] == \"ab\" && a[2].length == 2i64);",
			// 例外の途中での破棄
			"const $s: string = new(\"s\"); try { const $t: string = s + \"a\" + fail(); } catch { }",
			"try { take2(\"a\" + \"b\", new(fail())); } catch (e: Exception) { check(119u32, e.message == \"失敗した\"); }",
			"var $s: string = new(\"s\"); try { s += fail(); } catch { } check(120u32, s == \"s\"); try { s += s.substring(5, 1); } catch { } check(121u32, s == \"s\");",
			"try { const $p: Person = new(\"bob\", 0); } catch { } const $q: Person = new(\"bob\", 1); check(122u32, q.name == \"bob\");",
			"try { const $a: array<$string> = [\"a\" + \"b\", new(\"c\"), new(fail())]; } catch { }",
			"try { borrow(make(\"a\") + make(\"b\").substring(0, failNumber())); } catch { }",
			"try { const $s: string = try { \"a\" + \"b\" } catch { return; } finally { failNumber(); }; } catch { }",
			"throwsOwner();",
		}) {
			checkBalanced(program, number, body);
		}
		program.declare("internal func $returns(): string { try { return \"a\" + \"b\"; } finally { failNumber(); } }\ninternal func throwsOwner() { try { const $s: string = $returns(); } catch { } }\n");
		program.run();
	}

	/// <summary>例外オブジェクトが、渡した文字列の複製を所有すること。</summary>
	TEST_METHOD(ExceptionMessages)
	{
		CheckProgram program(declarations, "using system;\n");
		int number = 0;
		program.declare("internal class Mine: ArgumentException { public Mine(text: string): base(text + \"?\") { } public Mine() { } }\n"
			"internal func raise(n: int32) { const $s: string = \"m\" + \"n\"; if (n == 0) { throw<Exception> new(s); } if (n == 1) { throw<Mine> new(s); } if (n == 2) { throw<OutOfMemoryException> new(s); } if (n == 3) { throw<Mine> new(); } throw<Exception> new(null); }\n");
		checkBalanced(program, number, "try { raise(0); } catch (e: Exception) { check(100u32, e.message == \"mn\"); }");
		checkBalanced(program, number, "try { raise(1); } catch (e: Exception) { check(101u32, e.message == \"mn?\"); }");
		checkBalanced(program, number, "try { raise(2); } catch (e: OutOfMemoryException) { check(102u32, e.message == \"mn\"); }");
		checkBalanced(program, number, "try { raise(3); } catch (e: Exception) { check(103u32, e.message is null); }");
		checkBalanced(program, number, "try { raise(4); } catch (e: Exception) { check(104u32, e.message is null); }");
		checkBalanced(program, number, "try { \"a\"[5]; } catch (e: Exception) { check(105u32, e.message is null); }");
		checkBalanced(program, number, "const $e: Exception = new(\"x\" + \"y\"); const $s: string = new(e.message); check(106u32, s == \"xy\" && e.message.handle != s.handle);");
		program.run();
	}

	/// <summary>message を複製できない場合。OutOfMemoryException だけは異常終了する。</summary>
	TEST_METHOD(MessageCopyFailure)
	{
		for (const bool isOutOfMemory : { false, true }) {
			const std::string program = "package t;\nusing system;\n" + std::string(declarations) +
				"internal func run(): int32 {\n"
				"	const $s: string = new(\"abc\"); const n: int64 = 1000000000000000i64;\n"
				"	var size = n; var old = s.length;\n"
				// 長さだけを大きくして、複製するメモリを確保できないようにする
				"	RtlMoveMemory(cast<handle>(cast<int64>(s.handle) - 8), addressof(size), 8);\n"
				"	try { const $e: Exception = $makeException(s); } catch (e: OutOfMemoryException) { return 7; }\n"
				"	0\n"
				"}\n"
				"internal func $makeException(s: string): Exception { const $e: " + std::string(isOutOfMemory ? "OutOfMemoryException" : "ArgumentException") + " = new(s); $e }\n"
				"public func entrypoint(): int32 { run() }\n";
			for (const bool optimize : { false, true }) {
				const TemporaryDirectory directory;
				const int exitCode = runProcess(compile(directory, program, optimize), L"", directory).exitCode;
				Assert::AreEqual(isOutOfMemory ? uncaughtExitCode : 7, exitCode, optimize ? L"-O2" : L"-O0");
			}
		}
	}

	/// <summary>文字列型の所有者を、別のソースの関数とクラスとの間で渡す。</summary>
	TEST_METHOD(Sources)
	{
		for (const std::wstring option : { L"-O0 ", L"-O2 ", L"-g ", L"-g -O2 " }) {
			const TemporaryDirectory directory;
			directory.write(L"main.y", "package app; using lib;\n"
				"public func entrypoint(): int32 { const $n: Name = new(\"ab\"); n.text += \"c\"; const $s: string = $join(n.text, \"d\"); const $a: array<$string> = $list(); if (s == \"abcd\" && a[0] == \"xy\") 7 else 1 }");
			directory.write(L"lib.y", "package lib;\npublic class Name { public prop $text: string; public Name(t: string) { text = new(t); } }\n"
				"public func $join(a: string, b: string): string { a + b }\npublic func $list(): array<$string> { [\"x\" + \"y\"] }\n");
			const ProcessResult result = runCompiler(option + L"main.y lib.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			Assert::AreEqual(7, runProcess(directory.path() / L"main.exe", L"", directory).exitCode, option.c_str());
		}
	}
};

/// <summary>標準ライブラリ（docs/specs/library.md）のテスト。</summary>
TEST_CLASS(LibraryTests)
{
	static constexpr const char* usings = "using system;\nusing system.io;\nusing system.text;\n";

	/// <summary>例外の種類を番号で返す関数。0 は例外なし、1 は FormatException、2 は OverflowException、3 は ArgumentException。</summary>
	static constexpr const char* declarations =
		"internal func failure16(s: string16, kind: int32): int32 {\n"
		"	try { if (kind == 0) { Utf16.toInt32(s); } if (kind == 1) { Utf16.toInt64(s); } if (kind == 2) { Utf16.toUInt64(s); } }\n"
		"	catch (e: FormatException) { return 1; } catch (e: OverflowException) { return 2; }\n"
		"	0\n"
		"}\n"
		"internal func failure8(s: string8, kind: int32): int32 {\n"
		"	try { if (kind == 0) { Utf8.toInt32(s); } if (kind == 1) { Utf8.toInt64(s); } if (kind == 2) { Utf8.toUInt64(s); } }\n"
		"	catch (e: FormatException) { return 1; } catch (e: OverflowException) { return 2; }\n"
		"	0\n"
		"}\n"
		"internal func failureHex(digits: int32): int32 { try { Utf16.fromHex(0u64, digits); } catch (e: ArgumentException) { return 3; } 0 }\n";

	/// <summary>標準入力を 1 行ずつ、かっこで囲んで標準出力へ書くプログラム。</summary>
	static constexpr const char* echo =
		"package t; using system.io;\n"
		"public func entrypoint(): int32 {\n"
		"	loop { const $line: string = Console.$readLine(); if (line is null) { break; } Console.write(\"[\" + line + \"]\"); }\n"
		"	if (Console.readLine() is null) 0 else 1\n"
		"}\n";

	/// <summary>入力を渡してプログラムを実行し、標準出力を確認する。</summary>
	static void checkInput(const std::filesystem::path& executable, const TemporaryDirectory& directory, std::string_view input, const std::string& expected)
	{
		directory.write(L"input.txt", input);
		const ProcessResult result = runProcess(executable, L"", directory, L"input.txt");
		Assert::AreEqual(0, result.exitCode);
		Assert::AreEqual(expected, result.output);
	}

	/// <summary>標準入出力を指定せずに、新しい非表示のコンソールでプログラムを実行し、終了コードを返す。</summary>
	static DWORD runWithConsole(const std::filesystem::path& executable, const TemporaryDirectory& directory)
	{
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		PROCESS_INFORMATION process{};
		std::wstring commandLine = L"\"" + executable.wstring() + L"\"";
		Assert::IsTrue(CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, directory.path().c_str(), &startup, &process));
		const DWORD wait = WaitForSingleObject(process.hProcess, 30000);
		if (wait != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 99);
		DWORD exitCode = 0;
		GetExitCodeProcess(process.hProcess, &exitCode);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		Assert::AreEqual(DWORD{ WAIT_OBJECT_0 }, wait, L"プログラムが終了しない");
		return exitCode;
	}

public:
	/// <summary>文字列と数値の変換。</summary>
	TEST_METHOD(Numbers)
	{
		CheckProgram program(declarations, usings);
		for (const char* condition : {
			"Utf16.toInt32(\"-12\") == -12", "Utf16.toInt32(\"+007\") == 7", "Utf16.toInt32(\"2147483647\") == 2147483647", "Utf16.toInt32(\"-2147483648\") == -2147483647 - 1",
			"Utf16.toInt64(\"9223372036854775807\") == 9223372036854775807i64", "Utf16.toInt64(\"-9223372036854775808\") == -9223372036854775807i64 - 1i64",
			"Utf16.toUInt64(\"18446744073709551615\") == 18446744073709551615u64", "Utf16.toUInt64(\"+0\") == 0u64", "Utf16.toInt32(\"-0\") == 0", "Utf16.toInt64(\"000000000000000000000000000001\") == 1i64",
			"Utf8.toInt32(\"-12\"u8) == -12", "Utf8.toInt64(\"-9223372036854775808\"u8) == -9223372036854775807i64 - 1i64", "Utf8.toUInt64(\"18446744073709551615\"u8) == 18446744073709551615u64",
			"Utf16.toInt32Or(\"12\", 5) == 12", "Utf16.toInt32Or(\"2147483648\", 5) == 5", "Utf16.toInt32Or(\"x\", 5) == 5", "Utf16.toInt32Or(null, 5) == 5",
			"Utf16.toInt64Or(\"-7\", 5i64) == -7i64", "Utf16.toInt64Or(\"9223372036854775808\", 5i64) == 5i64", "Utf16.toUInt64Or(\"7\", 5u64) == 7u64", "Utf16.toUInt64Or(\"-1\", 5u64) == 5u64",
			"Utf8.toInt32Or(\"\"u8, 5) == 5", "Utf8.toInt64Or(\"8\"u8, 5i64) == 8i64", "Utf8.toUInt64Or(\"8\"u8, 5u64) == 8u64",
			// 値が範囲外で、形式も正しくない場合は、形式の誤り
			"failure16(\"99999999999999999999999x\", 1) == 1", "failure16(\"2147483648\", 0) == 2", "failure16(\"-2147483649\", 0) == 2", "failure16(\"9223372036854775808\", 1) == 2",
			"failure16(\"-9223372036854775809\", 1) == 2", "failure16(\"18446744073709551616\", 2) == 2", "failure16(\"18446744073709551620\", 2) == 2", "failure16(\"-0\", 2) == 1",
			"failure16(\"\", 0) == 1", "failure16(null, 0) == 1", "failure16(\"+\", 0) == 1", "failure16(\"-\", 1) == 1", "failure16(\"+-1\", 0) == 1", "failure16(\" 1\", 0) == 1", "failure16(\"1 \", 0) == 1",
			"failure16(\"1,000\", 0) == 1", "failure16(\"0x1\", 0) == 1", "failure16(\"１\", 0) == 1", "failure16(\"1\\0\", 0) == 1", "failure16(\"1/\", 0) == 1", "failure16(\"1:\", 0) == 1",
			"failure8(\"2147483648\"u8, 0) == 2", "failure8(\"9223372036854775808\"u8, 1) == 2", "failure8(\"-1\"u8, 2) == 1", "failure8(null, 0) == 1", "failure8(\"1\"u8, 0) == 0",
			"Utf16.fromInt64(-9223372036854775807i64 - 1i64) == \"-9223372036854775808\"", "Utf16.fromInt64(0) == \"0\"", "Utf16.fromInt64(-10i8) == \"-10\"", "Utf16.fromInt64(4294967295u32) == \"4294967295\"",
			"Utf16.fromUInt64(18446744073709551615u64) == \"18446744073709551615\"", "Utf8.fromInt64(-12) == \"-12\"u8", "Utf8.fromUInt64(12u64) == \"12\"u8", "Utf8.fromHex(171u64, 4) == \"00ab\"u8",
			"Utf16.fromHex(0u64, 1) == \"0\"", "Utf16.fromHex(4096u64, 1) == \"1000\"", "Utf16.fromHex(255u64, 16) == \"00000000000000ff\"", "Utf16.fromHex(18446744073709551615u64, 3) == \"ffffffffffffffff\"",
			"Utf16.fromHex(0x123456789abcdefu64, 16) == \"0123456789abcdef\"", "failureHex(0) == 3", "failureHex(17) == 3", "failureHex(-1) == 3", "failureHex(16) == 0",
			"system.text.Utf16.toInt32(\"3\") == 3",
		}) program.check(condition);
		program.run();
	}

	/// <summary>文字コードの変換。正しくない並びは U+FFFD に置き換える。</summary>
	TEST_METHOD(Encodings)
	{
		CheckProgram program("internal func $bytes(a: uint8, b: uint8, c: uint8, d: uint8, n: int32): string8 { const $x: uint8[] = [a, b, c, d]; new(x.handle, n) }\n"
			"internal func $units(a: uint16, b: uint16, c: uint16, n: int32): string16 { const $x: uint16[] = [a, b, c]; new(x.handle, n) }\n", usings);
		program.statement("const $a: string16 = system.text.Utf8.$toUtf16(\"あ\"u8); const $b: string8 = Utf16.$toUtf8(a);");
		for (const char* condition : {
			"a == \"あ\"u16 && b == \"あ\"u8", "Utf16.toUtf8(null) is null", "Utf8.toUtf16(null) is null", "Utf16.toUtf8(\"\") == \"\"u8", "Utf8.toUtf16(\"\"u8) == \"\"",
			"Utf16.toUtf8(\"\\u{7f}\\u{80}\\u{7ff}\\u{800}\\u{ffff}\\u{10000}\\u{10ffff}\") == \"\\u{7f}\\u{80}\\u{7ff}\\u{800}\\u{ffff}\\u{10000}\\u{10ffff}\"u8",
			"Utf8.toUtf16(\"\\u{7f}\\u{80}\\u{7ff}\\u{800}\\u{d7ff}\\u{e000}\\u{ffff}\\u{10000}\\u{10ffff}\"u8) == \"\\u{7f}\\u{80}\\u{7ff}\\u{800}\\u{d7ff}\\u{e000}\\u{ffff}\\u{10000}\\u{10ffff}\"",
			"Utf16.toUtf8(\"a\\0b\") == \"a\\0b\"u8", "Utf8.toUtf16(\"\\u{feff}a\"u8) == \"\\u{feff}a\"",
			// 対になっていないサロゲート
			"Utf16.toUtf8(units(0xd800u16, 97u16, 0u16, 2)) == \"\\u{fffd}a\"u8", "Utf16.toUtf8(units(97u16, 0xdbffu16, 0u16, 2)) == \"a\\u{fffd}\"u8", "Utf16.toUtf8(units(0xdc00u16, 0xd800u16, 0xdc00u16, 3)) == \"\\u{fffd}\\u{10000}\"u8",
			// 途中で終わる並び、続きのバイトだけの並び、長すぎる表現、サロゲート、範囲外
			"Utf8.toUtf16(bytes(0xe3u8, 0x81u8, 0u8, 0u8, 2)) == \"\\u{fffd}\"", "Utf8.toUtf16(bytes(0xe3u8, 0x81u8, 97u8, 0u8, 3)) == \"\\u{fffd}a\"", "Utf8.toUtf16(bytes(0x80u8, 97u8, 0xffu8, 0xc2u8, 4)) == \"\\u{fffd}a\\u{fffd}\\u{fffd}\"",
			"Utf8.toUtf16(bytes(0xc0u8, 0x80u8, 0xc1u8, 0xbfu8, 4)) == \"\\u{fffd}\\u{fffd}\\u{fffd}\\u{fffd}\"", "Utf8.toUtf16(bytes(0xe0u8, 0x9fu8, 97u8, 0u8, 3)) == \"\\u{fffd}\\u{fffd}a\"",
			"Utf8.toUtf16(bytes(0xedu8, 0xa0u8, 0x80u8, 97u8, 4)) == \"\\u{fffd}\\u{fffd}\\u{fffd}a\"", "Utf8.toUtf16(bytes(0xf0u8, 0x8fu8, 0xbfu8, 0xbfu8, 4)) == \"\\u{fffd}\\u{fffd}\\u{fffd}\\u{fffd}\"",
			"Utf8.toUtf16(bytes(0xf4u8, 0x90u8, 0x80u8, 0x80u8, 4)) == \"\\u{fffd}\\u{fffd}\\u{fffd}\\u{fffd}\"", "Utf8.toUtf16(bytes(0xf0u8, 0x9fu8, 0x98u8, 97u8, 4)) == \"\\u{fffd}a\"",
			"Utf8.toUtf16(bytes(0xf5u8, 0x80u8, 97u8, 0u8, 3)) == \"\\u{fffd}\\u{fffd}a\"",
		}) program.check(condition);
		program.run();
	}

	/// <summary>ファイルへの出力と、書けない場合の例外。</summary>
	TEST_METHOD(Output)
	{
		const std::string source = "package t; using system.io;\n"
			"import \"kernel32.dll\" {\n"
			"	internal func SetStdHandle(id: uint32, value: handle): int32;\n"
			"	internal func CreateFileW(path: string16, access: uint32, share: uint32, security: handle, mode: uint32, flags: uint32, template: handle): handle;\n"
			"	internal func CloseHandle(value: handle): int32;\n"
			"	internal func WriteFile(a: int32): int32 as \"GetCurrentProcessId\";\n" // 標準ライブラリが内部で使う名前と衝突しない
			"}\n"
			"internal func fails(): bool { try { Console.write(\"x\"); } catch (e: IoException) { return e.message.length > 0i64; } false }\n"
			"public func entrypoint(): int32 {\n"
			"	const $half: char16[] = [cast<char16>(0xd83d), 'z'u16]; const $broken: string16 = new(half.handle, 2);\n"
			"	Console.write(\"é あ\\n\"); Console.writeLine(\"😀\"); Console.write(null); Console.write(\"\"); Console.writeLine(null); Console.write(broken);\n"
			"	Console.writeError(\"い\"); Console.writeErrorLine(\"う\");\n"
			"	if (WriteFile(0) == 0) { return 1; }\n"
			"	const file = CreateFileW(\"main.y\"u16, 0x80000000u32, 7u32, cast<handle>(0), 3u32, 0u32, cast<handle>(0));\n"
			"	SetStdHandle(0xfffffff5u32, file); if (!fails()) { return 2; }\n"
			"	CloseHandle(file); if (fails()) { return 3; }\n"
			"	SetStdHandle(0xfffffff5u32, cast<handle>(0)); if (fails()) { return 4; }\n"
			"	0\n}\n";
		for (const bool optimize : { false, true }) {
			const TemporaryDirectory directory;
			const ProcessResult result = runProcess(compile(directory, source, optimize), L"", directory);
			Assert::AreEqual(0, result.exitCode);
			Assert::AreEqual(std::string("é あ\n😀\r\n\r\n\xef\xbf\xbdz"), result.output);
			Assert::AreEqual(std::string("いう\r\n"), result.error);
		}
	}

	/// <summary>大きな出力を、分けて書くこと。</summary>
	TEST_METHOD(LargeOutput)
	{
		const TemporaryDirectory directory;
		const std::filesystem::path executable = compile(directory, "package t; using system.io; public func entrypoint(): int32 {\n"
			"	var $s: string = new(\"0123456789abcdef\"); for (var i = 0; i < 18; ++i) { s += s; } Console.write(s); 0 }", true);
		const ProcessResult result = runProcess(executable, L"", directory);
		Assert::AreEqual(0, result.exitCode);
		Assert::AreEqual(size_t{ 16 } << 18, result.output.size());
		Assert::IsTrue(result.output.ends_with("0123456789abcdef"));
	}

	/// <summary>ファイルとパイプからの入力。</summary>
	TEST_METHOD(Input)
	{
		for (const bool optimize : { false, true }) {
			const TemporaryDirectory directory;
			const std::filesystem::path executable = compile(directory, echo, optimize);
			const auto check = [&](std::string_view input, const std::string& expected) { checkInput(executable, directory, input, expected); };
			check("", "");
			check("a", "[a]");
			check("\n", "[]");
			check("a\r\n\nb\n\r\nあ", "[a][][b][][あ]");
			check("a\rb\r\r\nc\r", "[a\rb\r][c\r]");
			// 先頭の BOM だけを読み飛ばす
			check("\xef\xbb\xbf" "a\n\xef\xbb\xbf" "b", "[a][\xef\xbb\xbf" "b]");
			check("\xef\xbb\xbf", "");
			check("\xef\xbb\xbf\n", "[]");
			check("x\xff\n", "[x\xef\xbf\xbd]");

			// 読み取る単位（8192 バイト）の境目と、それより長い行
			std::string input;
			std::string expected;
			for (const size_t length : { size_t{ 8190 }, size_t{ 8191 }, size_t{ 8192 }, size_t{ 1 }, size_t{ 8193 }, size_t{ 4095 }, size_t{ 4096 }, size_t{ 100000 }, size_t{ 0 }, size_t{ 3 } }) {
				const std::string line(length, static_cast<char>('a' + expected.size() % 26));
				input += line + "\r\n";
				expected += "[" + line + "]";
			}
			check(input, expected);

			directory.write(L"input.txt", "a\r\nあ\n" + input);
			wchar_t command[MAX_PATH];
			Assert::IsTrue(GetEnvironmentVariableW(L"ComSpec", command, MAX_PATH) != 0);
			const ProcessResult piped = runProcess(command, L"/d /c \"type input.txt | .\\main.exe\"", directory);
			Assert::AreEqual(0, piped.exitCode, widen(piped.error).c_str());
			Assert::AreEqual("[a][あ]" + expected, piped.output);
		}
	}

	/// <summary>入力元がない場合と、読み取れない場合。</summary>
	TEST_METHOD(MissingInput)
	{
		assertExitCode(0, "package t; using system.io;\n"
			"import \"kernel32.dll\" {\n"
			"	internal func SetStdHandle(id: uint32, value: handle): int32;\n"
			"	internal func CreateFileW(path: string16, access: uint32, share: uint32, security: handle, mode: uint32, flags: uint32, template: handle): handle;\n"
			"	internal func CloseHandle(value: handle): int32;\n"
			"}\n"
			"public func entrypoint(): int32 {\n"
			"	SetStdHandle(0xfffffff6u32, cast<handle>(0)); if (Console.readLine() is not null) { return 1; }\n"
			"	const file = CreateFileW(\"new.txt\"u16, 0x40000000u32, 7u32, cast<handle>(0), 2u32, 0u32, cast<handle>(0));\n"
			"	SetStdHandle(0xfffffff6u32, file);\n"
			"	try { Console.readLine(); return 2; } catch (e: IoException) { }\n"
			"	CloseHandle(file); if (Console.readLine() is not null) { return 3; }\n"
			"	0\n}\n");
	}

	/// <summary>コンソールの画面への出力と、キーの入力。コンソールのない GUI アプリケーションでは、何もしないこと。</summary>
	TEST_METHOD(ConsoleDevice)
	{
		const std::string source = "package t; using system.io;\n"
			"import \"kernel32.dll\" {\n"
			"	internal func GetStdHandle(id: uint32): handle;\n"
			"	internal func ReadConsoleOutputCharacterW(output: handle, buffer: handle, length: uint32, position: uint32, read: handle): int32;\n"
			"	internal func WriteConsoleInputW(input: handle, records: handle, length: uint32, written: handle): int32;\n"
			"}\n"
			"internal struct Key { kind: uint16; isDown: int32; count: uint16; code: uint16; scan: uint16; character: char16; state: uint32; }\n"
			"internal func send(text: string16) {\n"
			"	for (var i = 0; i < text.length; ++i) {\n"
			"		var key: Key = { kind = 1u16, isDown = 1, count = 1u16, code = if (text[i] == '\\r'u16) 13u16 else 0u16, scan = 0u16, character = text[i], state = 0u32 }; var n: uint32 = 0u32;\n"
			"		WriteConsoleInputW(GetStdHandle(0xfffffff6u32), addressof(key), 1u32, addressof(n));\n"
			"	}\n"
			"}\n"
			"public func entrypoint(): int32 {\n"
			"	Console.write(\"aéz\"); Console.writeError(\"!\");\n"
			"	const $screen: char16[] = new(4); var n: uint32 = 0u32;\n"
			"	if (ReadConsoleOutputCharacterW(GetStdHandle(0xfffffff5u32), screen.handle, 4u32, 0u32, addressof(n)) == 0) { return 1; }\n"
			"	const $shown: string16 = new(screen.handle, 4); if (shown != \"aéz!\"u16) { return 2; }\n"
			"	send(\"xé\\r\\r\\u{1a}\\r\"u16);\n"
			"	if (Console.readLine() != \"xé\") { return 3; } if (Console.readLine() != \"\") { return 4; } if (Console.readLine() is not null) { return 5; }\n"
			// 16384 単位ずつ書く。境目は、サロゲートペアの途中
			"	var $s: string = new(\"a\"); for (var i = 0; i < 14; ++i) { s += s; } s = s.substring(0, 16383) + \"😀\" + s; Console.writeLine(s);\n"
			"	0\n}\n";
		const TemporaryDirectory directory;
		Assert::AreEqual(DWORD{ 0 }, runWithConsole(compile(directory, source, false), directory));

		directory.write(L"gui.y", "package t; using system.io; public func entrypoint(): int32 { Console.writeLine(\"a\"); Console.writeErrorLine(\"b\"); if (Console.readLine() is null) 7 else 8 }");
		const ProcessResult result = runCompiler(L"--subsystem=windows gui.y", directory);
		Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
		Assert::AreEqual(DWORD{ 7 }, runWithConsole(directory.path() / L"gui.exe", directory));
	}

	/// <summary>例外クラスの、送出、継承、捕捉。</summary>
	TEST_METHOD(Exceptions)
	{
		CheckProgram program("internal class Missing: IoException { public Missing(): base(\"m\"u16 + \"n\"u16) { } }\n"
			"internal func kindOf(n: int32): int32 {\n"
			"	try {\n"
			"		if (n == 0) { throw<IoException> new(); } if (n == 1) { throw<FormatException> new(\"f\"u16); } if (n == 2) { throw<Missing> new(); } if (n == 3) { throw<Exception> new(); }\n"
			"	} catch (e: Missing) { return if (e.message == \"mn\"u16) 2 else -1; } catch (e: IoException) { return if (e.message is null) 0 else -1; } catch (e: FormatException) { return if (e.message == \"f\"u16) 1 else -1; } catch { return 3; }\n"
			"	-2\n"
			"}\n", usings);
		for (const char* condition : { "kindOf(0) == 0", "kindOf(1) == 1", "kindOf(2) == 2", "kindOf(3) == 3" }) program.check(condition);
		program.run();
	}

	/// <summary>エイリアスの指定によらずに使えることと、使わない機能を出力に含めないこと。</summary>
	TEST_METHOD(Options)
	{
		const TemporaryDirectory directory;
		const auto build = [&](const std::wstring& options, const std::string& body) {
			directory.write(L"main.y", "package t; using system.io; using system.text; public func entrypoint(): int32 {\n" + body + "}");
			const ProcessResult result = runCompiler(options + L" main.y", directory);
			Assert::AreEqual(0, result.exitCode, widen(result.error).c_str());
			return yc::readSourceFile((directory.path() / L"main.exe").wstring());
		};
		for (const wchar_t* options : { L"--int-type=int64 --string-type=string8 --char-type=char32", L"--string-type=string32 --char-type=char8 --string-newline=crlf -g", L"-O2 -g" }) {
			build(options, "Console.writeLine(\"あ\"u16 + Utf8.toUtf16(\"い\"u8) + Utf16.fromInt64(12i32)); Utf8.toInt32(\"0\"u8)");
			Assert::AreEqual(std::string("あい12\r\n"), runProcess(directory.path() / L"main.exe", L"", directory).output);
		}
		for (const wchar_t* options : { L"-O0", L"-O2" }) {
			const std::string unused = build(options, "0");
			Assert::AreEqual(size_t{ 3072 }, unused.size());
			const std::string output = build(options, "Console.write(\"a\"); 0");
			Assert::IsTrue(output.find("WriteFile") != std::string::npos && output.find("ReadFile") == std::string::npos && output.find("ReadConsoleW") == std::string::npos);
		}
	}

	/// <summary>標準ライブラリが作る文字列と配列を、すべて破棄すること。</summary>
	TEST_METHOD(Ownership)
	{
		CheckProgram program("import \"kernel32.dll\" { internal func GetProcessHeap(): handle; internal func HeapWalk(heap: handle, entry: handle): int32;\n"
			"	internal func SetStdHandle(id: uint32, value: handle): int32; internal func CreateFileW(path: string16, access: uint32, share: uint32, security: handle, mode: uint32, flags: uint32, template: handle): handle; }\n"
			"internal struct Entry { data: handle; size: uint32; overhead: uint8; region: uint8; flags: uint16; a: int64; b: int64; c: int64; }\n"
			"internal func blocks(): int32 { var entry: Entry = { size = 0u32 }; var count = 0; while (HeapWalk(GetProcessHeap(), addressof(entry)) != 0) { if ((entry.flags & 4u16) != 0u16) { ++count; } } count }\n"
			"internal func work() {\n"
			"	Console.write(Utf8.toUtf16(Utf16.toUtf8(\"あ\"u16))); Console.writeLine(\"b\"u16); Console.readLine(); Utf16.fromInt64(1); Utf8.fromHex(1u64, 2); Utf8.toInt32Or(\"x\"u8, 1);\n"
			"	try { Utf16.toInt32(\"x\"u16); } catch { } try { Utf8.toInt32(\"99999999999\"u8); } catch { } try { Utf16.fromHex(1u64, 0); } catch { }\n"
			"}\n", usings);
		program.statement("SetStdHandle(0xfffffff6u32, CreateFileW(\"main.y\"u16, 0x80000000u32, 7u32, cast<handle>(0), 3u32, 0u32, cast<handle>(0)));");
		program.statement("work(); work(); const before = blocks(); work(); work();");
		program.check("blocks() == before");
		program.run();
	}
};

} // namespace yc_tests
