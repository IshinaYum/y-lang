// code_tests.cpp : コンパイルしたプログラムの動作のテスト
#include "pch.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>

#include <CppUnitTest.h>

#include "test_support.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

// llvm.trap で異常終了した場合の終了コード（STATUS_ILLEGAL_INSTRUCTION）
constexpr int trapExitCode = static_cast<int>(0xC000001D);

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
	explicit CheckProgram(std::string declarations = "") : declarations_(std::move(declarations))
	{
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

	/// <summary>コンパイルして実行し、すべての検査が成り立つことを確認する。</summary>
	void run()
	{
		nextFunction();
		std::string source = "package t;\n"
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
	/// <summary>ここまでの文を 1 つの関数にする。</summary>
	void nextFunction()
	{
		functions_ += "internal func part" + std::to_string(functionCount_++) + "() {\n" + body_ + "}\n";
		body_.clear();
		count_ = 0;
	}

	std::string declarations_;
	std::string functions_;
	std::string body_;
	std::vector<std::string> conditions_;
	int functionCount_ = 0;
	int count_ = 0;
	bool isSplittable_ = false;
};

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
	/// <summary>整数の加減乗除と単項演算。桁あふれは上位ビットを切り捨て、除算はゼロ方向に切り捨てること。</summary>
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
				}
				program.check("-" + opaque(left) + " == " + literal(static_cast<Type>(0 - static_cast<uint64_t>(left))));
				program.check("+" + opaque(left) + " == " + literal(left));
				program.check("~" + opaque(left) + " == " + literal(static_cast<Type>(~static_cast<uint64_t>(left))));
			}
		});
		program.check("127i8 + 1i8 == -128i8 && 255u8 + 1u8 == 0u8 && 0u32 - 1u32 == 4294967295u32");
		program.check("-7 / 2 == -3 && 7 / -2 == -3 && -7 / -2 == 3");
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
			if (std::is_signed_v<Type>) cases.push_back(opaque((Limits::min)()) + " / " + opaque(static_cast<Type>(-1)) + ";");
		});
		cases.push_back("var a = 1; a /= one() - 1;");
		// 計算した結果を使わない場合と、値がコンパイル時に決まる場合も同じ
		cases.push_back("1 / 0;");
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
				Assert::AreEqual(trapExitCode, exitCode, (std::wstring(optimize ? L"-O2 " : L"-O0 ") + std::wstring(cases[i].begin(), cases[i].end())).c_str());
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

} // namespace yc_tests
