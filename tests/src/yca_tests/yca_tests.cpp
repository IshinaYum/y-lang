// yca_tests.cpp : yca の公開 API のテスト
#include <algorithm>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <CppUnitTest.h>

#include "yca.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yca_tests {
namespace {

/// <summary>IAnalyzer を release() で解放する削除子。</summary>
struct Releaser {
	/// <summary>解放する。</summary>
	void operator()(yca::IAnalyzer* analyzer) const noexcept
	{
		analyzer->release();
	}
};

/// <summary>Status を比べる。</summary>
void assertStatus(yca::Status expected, yca::Status actual)
{
	Assert::AreEqual(static_cast<int>(expected), static_cast<int>(actual));
}

/// <summary>ソースを解析し、結果を取り出しやすくする。</summary>
class Analysis {
public:
	/// <summary>ソースを解析する。</summary>
	explicit Analysis(const std::vector<std::string>& sources, const yca::Options& options = {}) : sources_(sources)
	{
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		analyzer_.reset(created);
		for (const std::string& source : sources_) {
			assertStatus(yca::Status::Ok, analyzer_->addSource("test.y", 6, source.data(), static_cast<uint32_t>(source.size())));
		}
		assertStatus(yca::Status::Ok, analyzer_->analyze(&result_));
	}

	/// <summary>診断を「ソース番号:コード(行,列)」を空白で区切った形にする。</summary>
	std::string errors() const
	{
		const yca::Diagnostic* items = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, result_->getDiagnostics(&items, &count));
		std::string text;
		for (uint32_t i = 0; i < count; ++i) {
			char buffer[64];
			sprintf_s(buffer, "%s%u:%x(%u,%u)", i == 0 ? "" : " ", items[i].sourceIndex, items[i].code, items[i].line, items[i].column);
			text += buffer;
			Assert::AreNotEqual(0u, items[i].messageLength);
		}
		return text;
	}

	/// <summary>構文木の文字列を返す。</summary>
	std::string ast(uint32_t index = 0) const
	{
		const char* text = nullptr;
		uint64_t length = 0;
		assertStatus(yca::Status::Ok, result_->getAstDump(index, &text, &length));
		return std::string(text, static_cast<size_t>(length));
	}

	/// <summary>トークンの一覧を返す。</summary>
	std::vector<yca::Token> tokens(uint32_t index = 0) const
	{
		const yca::Token* items = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, result_->getTokens(index, &items, &count));
		return std::vector<yca::Token>(items, items + count);
	}

	/// <summary>最初のソースから、指定した文字列のトークンのうち occurrence 番目（0 から）を返す。</summary>
	yca::Token token(std::string_view text, size_t occurrence = 0) const
	{
		for (const yca::Token& item : tokens()) {
			if (std::string_view(sources_[0]).substr(item.offset, item.length) == text && occurrence-- == 0) return item;
		}
		Assert::Fail(L"トークンが見つからない");
	}

	/// <summary>解析結果を返す。</summary>
	const yca::IResult& result() const
	{
		return *result_;
	}

	/// <summary>解析器を返す。</summary>
	yca::IAnalyzer& analyzer() const
	{
		return *analyzer_;
	}

private:
	std::vector<std::string> sources_;
	std::unique_ptr<yca::IAnalyzer, Releaser> analyzer_;
	const yca::IResult* result_ = nullptr;
};

/// <summary>関数の本体にするソースを、パッケージ宣言と関数で囲む。本体は 2 行目の 1 列目から始まる。</summary>
std::string inFunction(std::string_view body)
{
	return "package p; public func f() {\n" + std::string(body) + "\n}";
}

/// <summary>関数の本体を解析し、診断を比べる。</summary>
void assertBody(std::string_view expected, std::string_view body)
{
	Assert::AreEqual(std::string(expected), Analysis({ inFunction(body) }).errors(), std::wstring(body.begin(), body.end()).c_str());
}

/// <summary>ソース全体を解析し、診断を比べる。</summary>
void assertSource(std::string_view expected, std::string_view source)
{
	Assert::AreEqual(std::string(expected), Analysis({ std::string(source) }).errors());
}

/// <summary>構文木から位置と字下げを除き、本体の文だけを 1 行にする。</summary>
std::string compactBody(std::string_view body, const yca::Options& options = {})
{
	const Analysis analysis({ inFunction(body) }, options);
	Assert::AreEqual(std::string(), analysis.errors());
	const std::string dump = analysis.ast();

	// 子ノードをかっこで囲んで、木の形が分かるようにする
	std::string out;
	size_t depth = 0;
	bool started = false;
	size_t blockIndent = 0;
	for (size_t begin = 0; begin < dump.size();) {
		const size_t end = dump.find('\n', begin);
		std::string line = dump.substr(begin, end - begin);
		begin = end + 1;
		const size_t indent = line.find_first_not_of(' ') / 2;
		line = line.substr(indent * 2);
		if (line != "(none)") line = line.substr(0, line.rfind(" ("));
		if (!started) {
			if (line == "Block") {
				started = true;
				blockIndent = indent + 1;
				depth = 0;
			}
			continue;
		}
		const size_t current = indent - blockIndent;
		if (!out.empty()) {
			if (current > depth) out += "[";
			for (size_t i = current; i < depth; ++i) out += "]";
			if (current <= depth) out += ", ";
		}
		depth = current;
		out += line;
	}
	out.append(depth, ']');
	return out;
}

/// <summary>式を解析し、構文木を比べる。</summary>
void assertExpression(std::string_view expected, std::string_view expression)
{
	Assert::AreEqual(std::string(expected), compactBody(expression));
}

} // namespace

/// <summary>API の使い方に関するテスト。</summary>
TEST_CLASS(ApiTests)
{
public:
	/// <summary>対応していないバージョンでは失敗すること。</summary>
	TEST_METHOD(UnsupportedVersion)
	{
		const yca::Options options;
		yca::IAnalyzer* analyzer = nullptr;
		assertStatus(yca::Status::UnsupportedVersion, ycaCreateAnalyzer(YCA_API_VERSION + 1, &options, &analyzer));
		Assert::IsNull(analyzer);
	}

	/// <summary>正しくない引数を拒否すること。</summary>
	TEST_METHOD(InvalidArguments)
	{
		yca::Options options;
		yca::IAnalyzer* analyzer = nullptr;
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, nullptr, &analyzer));
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, &options, nullptr));
		options.size = 4;
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, &options, &analyzer));
		options = {};
		options.intType = static_cast<yca::IntType>(99);
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, &options, &analyzer));

		const Analysis analysis({ "package p;" });
		const yca::Token* tokens = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::InvalidArgument, analysis.result().getTokens(1, &tokens, &count));
	}

	/// <summary>解析の後は、ソースの追加と再解析ができないこと。</summary>
	TEST_METHOD(InvalidState)
	{
		const Analysis analysis({ "package p;" });
		const yca::IResult* result = nullptr;
		assertStatus(yca::Status::InvalidState, analysis.analyzer().addSource("a", 1, "", 0));
		assertStatus(yca::Status::InvalidState, analysis.analyzer().analyze(&result));
	}

	/// <summary>ソースが 0 件でも成功すること。</summary>
	TEST_METHOD(NoSources)
	{
		Assert::AreEqual(std::string(), Analysis(std::vector<std::string>{}).errors());
	}

	/// <summary>空のソースは、パッケージ宣言がないエラーになること。</summary>
	TEST_METHOD(EmptySource)
	{
		const Analysis analysis({ "" });
		Assert::AreEqual(std::string("0:20008(1,1)"), analysis.errors());
		Assert::AreEqual(size_t{ 0 }, analysis.tokens().size());
	}

	/// <summary>意味解析が未実装の間は、完了した段階が構文解析であること。</summary>
	TEST_METHOD(CompletedStage)
	{
		Assert::IsTrue(Analysis({ "package p;" }).result().getCompletedStage() == yca::AnalysisStage::Syntax);
	}

	/// <summary>入れ子が深すぎる場合に、異常終了せずに失敗を返すこと。</summary>
	TEST_METHOD(DeepNesting)
	{
		std::string mixed;
		for (int i = 0; i < 5000; ++i) mixed += "1||1^^1&&1|1^1&1==1<1<<1+1*(";
		std::string elseIf;
		for (int i = 0; i < 5000; ++i) elseIf += "if (a) { } else ";
		std::string blocks;
		for (int i = 0; i < 5000; ++i) blocks += "loop {";
		std::string types = "var a: ";
		for (int i = 0; i < 5000; ++i) types += "array<";
		for (const std::string& body : { std::string(5000, '('), std::string(5000, '-') + "1", mixed, elseIf, blocks, types,
			"var a = " + elseIf }) {
			const std::string source = inFunction(body);
			const yca::Options options;
			yca::IAnalyzer* created = nullptr;
			assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
			const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
			assertStatus(yca::Status::Ok, analyzer->addSource("a", 1, source.data(), static_cast<uint32_t>(source.size())));
			const yca::IResult* result = nullptr;
			assertStatus(yca::Status::NestingTooDeep, analyzer->analyze(&result));
			Assert::IsNull(result);
		}
	}

	/// <summary>実用的な深さの入れ子は解析できること。</summary>
	TEST_METHOD(PracticalNesting)
	{
		std::string elseIf;
		for (int i = 0; i < 200; ++i) elseIf += "if (a) { } else ";
		assertBody("", elseIf + "{ }");
		assertBody("", std::string(100, '(') + "a" + std::string(100, ')'));
	}

	/// <summary>長い式は、入れ子の深さの制限を受けないこと。</summary>
	TEST_METHOD(LongExpression)
	{
		std::string body = "a";
		for (int i = 0; i < 5000; ++i) body += " + a";
		const Analysis analysis({ inFunction(body) });
		Assert::AreEqual(std::string(), analysis.errors());
		Assert::IsFalse(analysis.ast().empty());
	}
};

/// <summary>文字コードと字句解析のテスト。</summary>
TEST_CLASS(LexerTests)
{
public:
	/// <summary>UTF-8 として正しくないソースは最初の 1 件だけを報告し、他のソースは解析すること。</summary>
	TEST_METHOD(InvalidUtf8)
	{
		const Analysis analysis({ "package p;\n// あ\xFF\xFF", "using a;" });
		Assert::AreEqual(std::string("0:1000c(2,5) 1:20008(1,1)"), analysis.errors());
		Assert::AreEqual(size_t{ 0 }, analysis.tokens(0).size());
		Assert::AreEqual(std::string(), analysis.ast(0));
		Assert::AreEqual(size_t{ 3 }, analysis.tokens(1).size());

		// 途中で切れた列、冗長な表現、サロゲート、U+10FFFF を超える値
		for (const char* bytes : { "\xE3\x81", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF0\x80\x80\x80", "\x80" }) {
			assertSource("0:1000c(1,1)", bytes);
		}
	}

	/// <summary>BOM は列に数えず、トークンの位置には含めること。</summary>
	TEST_METHOD(Bom)
	{
		const Analysis analysis({ "\xEF\xBB\xBFpackage p; #" });
		Assert::AreEqual(std::string("0:10001(1,12)"), analysis.errors());
		Assert::AreEqual(3u, analysis.tokens()[0].offset);
	}

	/// <summary>列はコードポイント数、トークンの位置はバイト数であること。</summary>
	TEST_METHOD(ColumnsAndOffsets)
	{
		const Analysis analysis({ "package p; /* あ\r\n😀 */ #" });
		Assert::AreEqual(std::string("0:10001(2,6)"), analysis.errors());
		const auto tokens = analysis.tokens();
		Assert::AreEqual(size_t{ 5 }, tokens.size());
		Assert::IsTrue(tokens[3].kind == yca::TokenKind::Comment);
		Assert::AreEqual(11u, tokens[3].offset);
		Assert::AreEqual(15u, tokens[3].length);
		Assert::IsTrue(tokens[4].kind == yca::TokenKind::Unknown);
		Assert::AreEqual(27u, tokens[4].offset);
	}

	/// <summary>コメントと、使えない文字のエラー。</summary>
	TEST_METHOD(CommentsAndInvalidCharacters)
	{
		assertSource("", "// a\npackage p; /* b * / */ // c");
		assertSource("0:10002(1,12)", "package p; /* b");
		assertBody("0:10001(2,5)", "var あい = 1;");
		assertBody("0:10001(2,3)", "a % b;");
	}

	/// <summary>数値リテラル。</summary>
	TEST_METHOD(Numbers)
	{
		assertBody("", "a = 300; a = 300i64; a = 255u8; a = 123.; a = 1.25e-4; a = 3.14f32; a = 1e10; a = 300f32; a = 1.5e+3f64;");
		assertBody("0:10003(2,1)", "1.25E-4;");
		assertBody("0:10003(2,1)", "300I64;");
		assertBody("0:10003(2,1)", "1.5u8;");
		assertBody("0:10003(2,1)", "300i64x;");
		assertBody("0:10003(2,1)", "1east;");
		assertBody("0:10004(2,1)", "1.0e+;");
		assertBody("0:10004(2,1)", "1e;");
		assertBody("0:20002(2,14)", "var g = 1000 i64;");
		assertBody("0:2000f(2,9)", "var h = .5;");
		assertExpression("Member ToString[Integer 123]", "123.ToString");
		assertExpression("Float 123.", "123.");
	}

	/// <summary>文字列リテラルの内容。</summary>
	TEST_METHOD(StringValues)
	{
		assertExpression("String \"say \\\"hi\\\"\\n\"", R"("say \"hi\"\n")");
		assertExpression("String \"abcdef\"", "\"abc\"\n\t\"def\"");
		assertExpression("String \"abcdef\" u8", R"("abc"u8 "def"u8)");
		assertExpression("String \"あ😀A\"", R"("\u3042\u{1F600}\u{00000041}")");
		assertExpression("String \"'\\\\\\u{00}\\r\\t\"", R"("\'\\\0\r\t")");
		assertExpression("String \"line1\\nline2\"", "\"line1\\\r\nline2\"");

		yca::Options options;
		options.stringNewline = yca::StringNewline::CrLf;
		Assert::AreEqual(std::string("String \"a\\r\\nb\\n\""), compactBody("\"a\\\nb\\n\"", options));
	}

	/// <summary>文字列リテラルのエラー。</summary>
	TEST_METHOD(StringErrors)
	{
		assertBody("0:10005(2,6)", "\"abc\"U8;");
		assertBody("0:10006(2,2)", R"("\x41";)");
		assertBody("0:10007(2,2)", R"("\u304";)");
		assertBody("0:10008(2,2)", R"("\u{}";)");
		assertBody("0:10008(2,2)", R"("\u{000000041}";)");
		assertBody("0:10009(2,2)", R"("\uD83D";)");
		assertBody("0:10009(2,2)", R"("\u{D83D}";)");
		assertBody("0:1000a(2,2)", R"("\u{110000}";)");
		assertBody("0:1000b(2,5)", "foo(\"abc);\nbar();");
		assertBody("0:1000b(2,1)", "\"abc\\");
		assertBody("0:1000b(2,5) 0:1000b(3,4)", "a = \"abc\ndef\";");
		assertBody("0:20010(2,9)", R"("abc"u8 "def"u16;)");
		assertBody("0:20010(2,7)", R"("abc" "def"u16;)");
		// 間にコメントがある場合は連結しない
		assertBody("0:20002(2,13)", R"("abc" /* */ "def";)");
	}

	/// <summary>トークンの種類と修飾。</summary>
	TEST_METHOD(TokenKinds)
	{
		const Analysis analysis({
			"package a.b; using c;\n"
			"public func foo(x: const int32, y: T) { const v = x + 1; var w = \"s\"; }" });
		Assert::AreEqual(std::string(), analysis.errors());

		const auto check = [&](std::string_view text, yca::TokenKind kind, uint32_t modifiers, size_t occurrence = 0) {
			const yca::Token token = analysis.token(text, occurrence);
			Assert::AreEqual(static_cast<uint32_t>(kind), static_cast<uint32_t>(token.kind), std::wstring(text.begin(), text.end()).c_str());
			Assert::AreEqual(modifiers, token.modifiers);
		};
		check("package", yca::TokenKind::Keyword, 0);
		check("b", yca::TokenKind::Package, yca::TokenModifierDeclaration);
		check("c", yca::TokenKind::Package, 0);
		check("foo", yca::TokenKind::Function, yca::TokenModifierDeclaration);
		check("x", yca::TokenKind::Parameter, yca::TokenModifierDeclaration | yca::TokenModifierReadonly);
		check("y", yca::TokenKind::Parameter, yca::TokenModifierDeclaration);
		check("int32", yca::TokenKind::PrimitiveType, 0);
		check("T", yca::TokenKind::Identifier, 0);
		check("v", yca::TokenKind::Variable, yca::TokenModifierDeclaration | yca::TokenModifierReadonly);
		check("w", yca::TokenKind::Variable, yca::TokenModifierDeclaration);
		check("x", yca::TokenKind::Identifier, 0, 1);
		check("1", yca::TokenKind::Number, 0);
		check("\"s\"", yca::TokenKind::String, 0);
		check("+", yca::TokenKind::Operator, 0);
		check("{", yca::TokenKind::Punctuation, 0);

		const auto tokens = analysis.tokens();
		for (size_t i = 1; i < tokens.size(); ++i) {
			Assert::IsTrue(tokens[i - 1].offset + tokens[i - 1].length <= tokens[i].offset);
		}
	}

	/// <summary>エラーがあってもトークンを取得でき、エラーの部分は Unknown になること。</summary>
	TEST_METHOD(TokensWithErrors)
	{
		const Analysis analysis({ "package p; public func f( { # \"a" });
		Assert::IsTrue(analysis.token("#").kind == yca::TokenKind::Unknown);
		Assert::IsTrue(analysis.token("\"a").kind == yca::TokenKind::Unknown);
		Assert::IsTrue(analysis.token("f").kind == yca::TokenKind::Function);
	}
};

/// <summary>構文解析のテスト。</summary>
TEST_CLASS(ParserTests)
{
public:
	/// <summary>優先順位と結合性。</summary>
	TEST_METHOD(Precedence)
	{
		assertExpression("Binary ||[Name a, Binary &&[Name b, Binary ==[Name c, Binary +[Name d, Binary *[Name e, Name f]]]]]",
			"a || b && c == d + e * f");
		assertExpression("Assignment =[Name a, Assignment +=[Name b, Integer 1]]", "a = b += 1");
		assertExpression("Prefix -[Postfix ++[Index[Call[Member y[Name x], Integer 1], Integer 0]]]", "-x.y(1)[0]++");
		assertExpression("Prefix $[Member p[Name o]]", "$o.p");
		assertExpression("Binary -[Binary -[Name a, Name b], Name c]", "a - b - c");
		assertExpression("Binary ||[Name a, Binary ^^[Name b, Binary &&[Name c, Binary |[Name d, Binary ^[Name e, Binary &[Name f, "
			"Binary !=[Name g, Binary <[Name h, Binary <<[Name i, Name j]]]]]]]]]",
			"a || b ^^ c && d | e ^ f & g != h < i << j");
		assertExpression("Binary *[Parenthesized[Binary +[Name a, Name b]], Name c]", "(a + b) * c");
		assertExpression("Prefix -[Integer 128i8]", "-128i8");
	}

	/// <summary>cast と型引数。</summary>
	TEST_METHOD(CastAndTypes)
	{
		assertExpression("Cast[Type handle[(none)], Integer 0]", "cast<handle>(0)");
		assertExpression("Variable a[Type array[Type array[Type int[(none)]]], Integer 1]", "var a: array<array<int>>= 1;");
		assertBody("0:20004(2,6)", "cast<1>(a);");
	}

	/// <summary>if 式の値の範囲。</summary>
	TEST_METHOD(IfExpression)
	{
		assertExpression("Variable x[(none), IfExpression[Name c, Name a, Binary +[Name b, Integer 1]]]", "var x = if (c) a else b + 1;");
		assertExpression("Variable x[(none), Binary +[Parenthesized[IfExpression[Name c, Name a, Name b]], Integer 1]]",
			"var x = (if (c) a else b) + 1;");
		assertExpression("Variable x[(none), IfExpression[Name c, Block[Integer 1], IfExpression[Name d, Block[Integer 2], Block[Integer 3]]]]",
			"var x = if (c) { 1 } else if (d) { 2 } else { 3 };");
	}

	/// <summary>if 文の本体の省略と、else の対応。</summary>
	TEST_METHOD(IfStatement)
	{
		assertExpression("IfStatement[Name c, Name a, Name b]", "if (c) a else b");
		assertExpression("IfStatement[Name c, Name a, ExpressionStatement[Name b]]", "if (c) a else b;");
		assertExpression("IfStatement[Name c, IfStatement[Name d, ExpressionStatement[Name a], ExpressionStatement[Name b]], (none)]",
			"if (c) if (d) a; else b;");
		assertExpression("IfStatement[Name c, Break, Return[Integer 1]]", "if (c) break; else return 1;");
	}

	/// <summary>繰り返し。</summary>
	TEST_METHOD(Loops)
	{
		assertExpression("While[Name c, Block], While[Name c, Block]", "while (c) {} loop while (c) {}");
		assertExpression("Loop[Block[Break], (none)], Loop[Block, Name c]", "loop { break; } loop {} while (c);");
		assertExpression("For[Variable i[(none), Integer 0], Name c, Prefix ++[Name i], Block[Continue]]", "for (var i = 0; c; ++i) { continue; }");
		assertExpression("For[(none), (none), (none), Block]", "for (;;) {}");
		assertBody("0:20011(2,11)", "while (c) a;");
		assertBody("0:20011(2,6)", "loop a;");
		assertBody("0:20011(2,10)", "for (;;) a;");
	}

	/// <summary>宣言の構文木。</summary>
	TEST_METHOD(Declarations)
	{
		const Analysis analysis({
			"package a.b;\n"
			"using c;\n"
			"import \"x.dll\" { public func g(h: handle): int32 as \"G\"; internal func i(); }\n"
			"internal func f(a: const int32): int32 { a }" });
		Assert::AreEqual(std::string(), analysis.errors());
		Assert::AreEqual(std::string(
			"CompilationUnit (1,1)\n"
			"  Package a.b (1,1)\n"
			"  Using c (2,1)\n"
			"  Import \"x.dll\" (3,1)\n"
			"    ExternFunction public g as \"G\" (3,18)\n"
			"      ParameterList (3,31)\n"
			"        Parameter h (3,32)\n"
			"          Type handle (3,35)\n"
			"            (none)\n"
			"      Type int32 (3,44)\n"
			"        (none)\n"
			"    ExternFunction internal i (3,58)\n"
			"      ParameterList (3,73)\n"
			"      (none)\n"
			"  Function internal f (4,1)\n"
			"    ParameterList (4,16)\n"
			"      Parameter const a (4,17)\n"
			"        Type int32 (4,26)\n"
			"          (none)\n"
			"    Type int32 (4,34)\n"
			"      (none)\n"
			"    Block (4,40)\n"
			"      Name a (4,42)\n"), analysis.ast());
	}

	/// <summary>ファイルの直下の誤り。</summary>
	TEST_METHOD(DeclarationErrors)
	{
		assertSource("0:20008(1,1)", "public func f() {}");
		assertSource("0:20009(1,12)", "package p; package q;");
		assertSource("0:2000a(1,10)", "using a; package p;");
		assertSource("0:2000b(1,31)", "package p; public func f() {} using a;");
		assertSource("0:20007(1,14)", "package a.my.package;");
		assertSource("0:2000c(1,12)", "package p; func f() {}");
		assertSource("0:2000d(1,12)", "package p; private func f() {}");
		assertSource("0:20006(1,24)", "package p; public func if() {}");
		assertSource("0:20003(1,24)", "package p; public func () {}");
		assertSource("0:20004(1,29)", "package p; public func f(a: ) {}");
		assertSource("0:20001(1,27)", "package p; public func f(a int32) {}");
		assertSource("0:20001(1,11)", "package pp\npublic func f() {}");
		assertSource("0:20002(2,1)", "package p;\n} public func f() {}");
		assertSource("0:20001(1,31)", "package p; public func f() { a");
	}

	/// <summary>まだ対応していない構文は、1 件だけ報告して後ろの解析を続けること。</summary>
	TEST_METHOD(UnsupportedSyntax)
	{
		assertSource("0:20002(1,19) 0:2000c(1,60)", "package p; public class C { public prop x: int32; { } }    func f() {}");
		assertBody("0:20002(2,1) 0:20005(3,5)", "switch (a) { case 1: b; }\na = ;");
		assertBody("0:20002(2,1)", "try { a; } catch (e) { b; } finally { }");
		assertBody("0:20002(2,5)", "a = null;");
	}

	/// <summary>文の誤りと、その後ろの解析の継続。</summary>
	TEST_METHOD(StatementErrors)
	{
		assertBody("0:2000e(2,6)", "var a;");
		assertBody("0:20006(2,5)", "var if = 1;");
		assertBody("0:20001(2,6)", "a = 1\nb = 2;");
		assertBody("0:20005(2,5)", "a = ;");
		assertBody("0:20005(2,5) 0:20005(3,5)", "a = ;\nb = ;");
		assertBody("0:20001(2,6)", "foo(1;\nb = 2;");
		assertBody("0:20005(2,14) 0:20005(3,5)", "for (var i = ; i < 3; ++i) {\nb = ;\n}");
		assertBody("0:20005(2,5) 0:20005(2,13)", "if () { a = ; }");
	}

	/// <summary>'}' が無い関数の後ろでも、次の関数を解析すること。</summary>
	TEST_METHOD(MissingBrace)
	{
		const Analysis analysis({ "package p; public func f() { loop {\npublic func g() { }" });
		Assert::AreEqual(std::string("0:20001(1,36)"), analysis.errors());
		Assert::IsTrue(analysis.ast().find("Function public g") != std::string::npos);
	}
};

} // namespace yca_tests
