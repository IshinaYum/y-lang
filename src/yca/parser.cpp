// parser.cpp : 構文解析（再帰下降）
#include "pch.h"
#include "parser.h"

namespace yca {
namespace {

// 再帰の深さの上限。スタックオーバーフローを防ぐ。
// Debug ビルドでは 1 段に最大で約 2 KB 使うので、既定のスタック（1 MB）に余裕を持って収まる値にする
constexpr int maxDepth = 256;

/// <summary>構文エラーを報告した後、文や宣言の単位まで戻るための例外。</summary>
struct SyntaxError {
};

/// <summary>「is null」と「is not null」の優先順位。大小比較と同じ。</summary>
constexpr int nullTestPrecedence = 8;

/// <summary>二項演算子の優先順位を返す（大きいほど強く結合する）。二項演算子でない場合は 0。</summary>
int binaryPrecedence(const LexToken& token)
{
	struct Entry {
		std::string_view text;
		int precedence;
	};
	constexpr Entry entries[] = {
		{ "*", 11 }, { "/", 11 }, { "%", 11 },
		{ "+", 10 }, { "-", 10 },
		{ "<<", 9 }, { ">>", 9 },
		{ "<", 8 }, { "<=", 8 }, { ">", 8 }, { ">=", 8 },
		{ "==", 7 }, { "!=", 7 },
		{ "&", 6 },
		{ "^", 5 },
		{ "|", 4 },
		{ "&&", 3 },
		{ "^^", 2 },
		{ "||", 1 },
	};
	if (token.kind != LexKind::Symbol) return 0;
	for (const Entry& entry : entries) {
		if (token.text == entry.text) return entry.precedence;
	}
	return 0;
}

/// <summary>トークンが、指定した文字列のどれかかどうかを返す。</summary>
bool isAny(const LexToken& token, std::initializer_list<std::string_view> texts)
{
	for (const std::string_view text : texts) {
		if (token.is(text)) return true;
	}
	return false;
}

/// <summary>代入演算子かどうかを返す。</summary>
bool isAssignment(const LexToken& token)
{
	return isAny(token, { "=", "+=", "-=", "*=", "/=", "%=", "&&=", "||=", "^^=", "&=", "|=", "^=", "<<=", ">>=" });
}

/// <summary>関数に使えないアクセス修飾子かどうかを返す。</summary>
bool isMemberOnlyAccess(const LexToken& token)
{
	return isAny(token, { "publicted", "protected", "intected", "instance", "inside", "private", "owner" });
}

/// <summary>アクセス修飾子かどうかを返す。</summary>
bool isAccessModifier(const LexToken& token)
{
	return isAny(token, { "public", "internal" }) || isMemberOnlyAccess(token);
}

/// <summary>構造体やクラスなど、型の宣言の始まりかどうかを返す。</summary>
bool isTypeDeclaration(const LexToken& token)
{
	return isAny(token, { "class", "struct", "interface", "enum", "abstract", "override", "readonly", "static" });
}

/// <summary>クラスのメンバーの、アクセス修飾子の後に付ける修飾子かどうかを返す。</summary>
bool isMemberModifier(const LexToken& token)
{
	return isAny(token, { "static", "readonly", "override", "abstract" });
}

/// <summary>クラスのメンバーの始まりかどうかを返す。</summary>
bool isMemberStart(const LexToken& token)
{
	return isAccessModifier(token) || isMemberModifier(token) || isAny(token, { "prop", "method", "func" });
}

/// <summary>アクセス修飾子のトークンが表す値を返す。</summary>
Access accessOf(const LexToken& token)
{
	struct Entry {
		std::string_view text;
		Access access;
	};
	constexpr Entry entries[] = {
		{ "public", Access::Public },
		{ "internal", Access::Internal },
		{ "publicted", Access::Publicted },
		{ "protected", Access::Protected },
		{ "intected", Access::Intected },
		{ "instance", Access::Instance },
		{ "inside", Access::Inside },
		{ "private", Access::Private },
		{ "owner", Access::Owner },
	};
	for (const Entry& entry : entries) {
		if (token.is(entry.text)) return entry.access;
	}
	return Access::None;
}

/// <summary>構造体のフィールドに付けられない修飾子かどうかを返す。</summary>
bool isFieldModifier(const LexToken& token)
{
	return isAccessModifier(token) || isAny(token, { "var", "const", "readonly", "static" });
}

/// <summary>ファイルの直下に書く宣言の始まりかどうかを返す。</summary>
bool isDeclarationStart(const LexToken& token)
{
	return isAccessModifier(token) || isTypeDeclaration(token) || isAny(token, { "func", "import", "package", "using" });
}

/// <summary>キーワードで始まる文の始まりかどうかを返す。</summary>
bool isStatementKeyword(const LexToken& token)
{
	return isAny(token, { "const", "var", "if", "while", "loop", "for", "break", "continue", "return", "try", "throw" });
}

/// <summary>文脈によってキーワードになる名前かどうかを返す。</summary>
bool isContextual(const LexToken& token, std::string_view text)
{
	return token.kind == LexKind::Identifier && token.text == text;
}

/// <summary>構文解析器。</summary>
class Parser {
public:
	/// <summary>解析の対象と、エラーの記録先を指定して作る。</summary>
	Parser(LexResult& tokens, SourceErrors& errors)
		: tokens_(tokens.tokens), publicTokens_(tokens.publicTokens), errors_(errors)
	{
	}

	/// <summary>最後まで解析する。</summary>
	Ast run()
	{
		const SourcePosition begin = current().begin;
		ast_.root = ast_.create(NodeKind::CompilationUnit, begin);
		bool hasPackage = false;
		bool hasOther = false;
		bool hasDefinition = false;

		while (!atEnd()) {
			const size_t start = index_;
			try {
				if (current().is("package")) {
					if (hasPackage) {
						report(ErrorCode::DuplicatePackage, current().begin, "パッケージ宣言が複数あります");
					} else if (hasOther) {
						report(ErrorCode::PackageNotFirst, current().begin, "パッケージ宣言はファイルの先頭に書く必要があります");
					}
					hasPackage = true;
					add(parsePackageOrUsing(NodeKind::PackageDeclaration));
				} else if (current().is("using")) {
					hasOther = true;
					if (hasDefinition) {
						report(ErrorCode::UsingAfterDefinition, current().begin, "using 宣言は、クラスや関数の定義よりも前に書く必要があります");
					}
					add(parsePackageOrUsing(NodeKind::UsingDeclaration));
				} else {
					hasOther = true;
					hasDefinition = true;
					add(parseDefinition());
				}
			} catch (const SyntaxError&) {
				add(ast_.create(NodeKind::Error, tokens_[start].begin));
				skipToDeclaration(start);
			}
		}

		if (!hasPackage) {
			errors_.push_back({ ErrorCode::MissingPackage, begin, "パッケージ宣言がありません" });
		}
		return std::move(ast_);
	}

private:
	/// <summary>再帰の深さを数える。</summary>
	class DepthGuard {
	public:
		/// <summary>深さを 1 増やす。上限を超えた場合は例外を投げる。</summary>
		explicit DepthGuard(int& depth) : depth_(depth)
		{
			if (depth_ >= maxDepth) throw NestingTooDeepError{};
			++depth_;
		}

		/// <summary>深さを元に戻す。</summary>
		~DepthGuard()
		{
			--depth_;
		}

		DepthGuard(const DepthGuard&) = delete;
		DepthGuard& operator=(const DepthGuard&) = delete;

	private:
		int& depth_;
	};

	// ---- トークンの操作 ----

	/// <summary>現在のトークンを返す。</summary>
	const LexToken& current() const
	{
		return tokens_[index_];
	}

	/// <summary>次のトークンを返す。</summary>
	const LexToken& next() const
	{
		return ahead(1);
	}

	/// <summary>指定した数だけ先のトークンを返す。終わりを超える場合は EndOfFile を返す。</summary>
	const LexToken& ahead(size_t count) const
	{
		return tokens_[index_ + count < tokens_.size() ? index_ + count : tokens_.size() - 1];
	}

	/// <summary>ファイルの終わりに達したかどうかを返す。</summary>
	bool atEnd() const
	{
		return current().kind == LexKind::EndOfFile;
	}

	/// <summary>現在のトークンを返して、次に進む。</summary>
	const LexToken& take()
	{
		const LexToken& token = current();
		if (!atEnd()) ++index_;
		return token;
	}

	/// <summary>指定したトークンであれば、次に進む。</summary>
	bool accept(std::string_view text)
	{
		if (!current().is(text)) return false;
		take();
		return true;
	}

	/// <summary>直前のトークンの終わりの位置を返す。</summary>
	SourcePosition previousEnd() const
	{
		return index_ == 0 ? current().begin : tokens_[index_ - 1].end;
	}

	/// <summary>現在のトークンが、直前のトークンと同じ行にあるかどうかを返す。</summary>
	bool isOnSameLine() const
	{
		return index_ != 0 && !atEnd() && tokens_[index_ - 1].end.line == current().begin.line;
	}

	/// <summary>公開するトークンの種類と修飾を設定する。</summary>
	void classify(const LexToken& token, TokenKind kind, uint32_t modifiers)
	{
		Token& publicToken = publicTokens_[token.publicIndex];
		publicToken.kind = kind;
		publicToken.modifiers = modifiers;
	}

	/// <summary>根のノードに子を追加する。</summary>
	void add(Node* node)
	{
		ast_.root->children.push_back(node);
	}

	/// <summary>ノードに、名前または演算子のトークンを記録する。</summary>
	static Node* setName(Node* node, const LexToken& token)
	{
		node->namePosition = token.begin;
		node->nameToken = token.publicIndex;
		return node;
	}

	// ---- エラー ----

	/// <summary>エラーを記録する。字句エラーの影響による場合と、同じ位置で 2 件目以降の場合は記録しない。</summary>
	void report(ErrorCode code, const SourcePosition& position, std::string message)
	{
		if (current().suppressErrors) return;
		if (hasReported_ && lastErrorOffset_ == position.offset) return;
		hasReported_ = true;
		lastErrorOffset_ = position.offset;
		errors_.push_back({ code, position, std::move(message) });
	}

	/// <summary>エラーを記録し、文や宣言の単位まで戻る。</summary>
	[[noreturn]] void fail(ErrorCode code, const SourcePosition& position, std::string message)
	{
		report(code, position, std::move(message));
		throw SyntaxError{};
	}

	/// <summary>現在のトークンを、その場所に書けないものとして報告する。</summary>
	[[noreturn]] void failUnexpected()
	{
		if (atEnd()) {
			fail(ErrorCode::UnexpectedToken, current().begin, "ファイルが途中で終わっています");
		}
		fail(ErrorCode::UnexpectedToken, current().begin, "'" + std::string(current().text) + "' はここに書けません");
	}

	/// <summary>仕様が決まっていない構文として報告する。</summary>
	[[noreturn]] void failUnsupported()
	{
		reportUnsupported();
		throw SyntaxError{};
	}

	/// <summary>規則が決まっていない構文として報告する。構文は分かるので、解析は続ける。</summary>
	void reportUnsupported()
	{
		report(ErrorCode::UnexpectedToken, current().begin,
			"'" + std::string(current().text) + "' を使う構文には、まだ対応していません");
	}

	/// <summary>指定したトークンが必要な場所で使う。無い場合は報告して戻る。</summary>
	void expect(std::string_view text)
	{
		if (accept(text)) return;
		fail(ErrorCode::MissingToken, previousEnd(), "'" + std::string(text) + "' がありません");
	}

	/// <summary>式の後で、指定したトークンが必要な場所で使う。「1000 i64」のような誤りを区別する。</summary>
	void expectAfterExpression(std::string_view text)
	{
		const LexKind kind = current().kind;
		if (isOnSameLine() && (kind == LexKind::Identifier || kind == LexKind::Integer || kind == LexKind::Float || kind == LexKind::String || kind == LexKind::Character)) {
			failUnexpected();
		}
		expect(text);
	}

	/// <summary>文の終わりの ';' を読む。次の文が続いていると考えられる場合は、報告だけして先に進む。</summary>
	void expectSemicolon()
	{
		if (accept(";")) return;
		if (isOnSameLine() && current().kind != LexKind::Keyword && !current().is("}")) {
			failUnexpected();
		}
		report(ErrorCode::MissingToken, previousEnd(), "';' がありません");
	}

	/// <summary>次の宣言の始まりまで読み飛ばす。</summary>
	void skipToDeclaration(size_t start)
	{
		if (index_ == start) take();
		while (!atEnd() && !isDeclarationStart(current())) {
			take();
		}
	}

	/// <summary>文の終わりまで読み飛ばす。</summary>
	void skipToStatementEnd(size_t start)
	{
		int depth = 0;
		while (!atEnd() && !isDeclarationStart(current())) {
			if (depth == 0) {
				if (current().is("}")) return;
				if (index_ != start && isStatementKeyword(current())) return;
				if (accept(";")) return;
			}
			if (current().is("{")) {
				++depth;
			} else if (current().is("}")) {
				--depth;
				if (depth == 0) {
					take();
					accept(";");
					if (!isAny(current(), { "else", "catch", "finally" })) return;
				}
			}
			take();
		}
	}

	/// <summary>読んだ '(' に対応する ')' の次まで読み飛ばす。</summary>
	/// <returns>対応する ')' があった場合は true。</returns>
	bool skipCloseParenthesis(size_t openIndex)
	{
		int depth = 0;
		for (size_t i = openIndex; i < tokens_.size(); ++i) {
			const LexToken& token = tokens_[i];
			if (token.is("{") || token.is("}") || isDeclarationStart(token)) return false;
			if (token.is("(")) ++depth;
			if (token.is(")") && --depth == 0) {
				// 誤りのあった場所より前には戻らない
				if (i < index_) return false;
				index_ = i + 1;
				return true;
			}
		}
		return false;
	}

	// ---- 宣言 ----

	/// <summary>名前を読む。</summary>
	/// <param name="keywordError">キーワードだった場合のエラー。</param>
	const LexToken& parseName(ErrorCode keywordError = ErrorCode::KeywordAsName)
	{
		if (current().kind == LexKind::Keyword) {
			report(keywordError, current().begin, "キーワード '" + std::string(current().text) + "' は名前に使えません");
		} else if (current().kind != LexKind::Identifier) {
			fail(ErrorCode::MissingIdentifier, current().begin, "識別子が必要です");
		}
		return take();
	}

	/// <summary>'.' に続くメンバーの名前を読む。キーワードのうち handle だけは、配列のメンバーの名前として使える。</summary>
	const LexToken& parseMemberName()
	{
		if (current().kind != LexKind::Keyword || current().text != "handle") return parseName();
		classify(current(), TokenKind::Identifier, TokenModifierNone);
		return take();
	}

	/// <summary>宣言の名前を読み、公開するトークンに種類を付ける。</summary>
	const LexToken& parseDeclaredName(TokenKind kind, uint32_t modifiers = TokenModifierNone)
	{
		const LexToken& token = parseName();
		if (token.kind == LexKind::Identifier) {
			classify(token, kind, TokenModifierDeclaration | modifiers);
		}
		return token;
	}

	/// <summary>package 宣言または using 宣言を読む。</summary>
	Node* parsePackageOrUsing(NodeKind kind)
	{
		const SourcePosition begin = take().begin;
		const uint32_t modifiers = kind == NodeKind::PackageDeclaration ? TokenModifierDeclaration : TokenModifierNone;
		std::string name;
		do {
			const LexToken& part = parseName(ErrorCode::KeywordInPackageName);
			if (part.kind == LexKind::Identifier) {
				classify(part, TokenKind::Package, modifiers);
			}
			if (!name.empty()) name += '.';
			name += part.text;
		} while (accept("."));
		expectSemicolon();
		return ast_.create(kind, begin, name);
	}

	/// <summary>外部関数・関数・クラスなどの定義を読む。</summary>
	Node* parseDefinition()
	{
		if (current().is("import")) return parseImport();
		const LexToken& keyword = isAccessModifier(current()) ? next() : current();
		if (isComInterfaceAt(isAccessModifier(current()) ? 1 : 0)) return parseComInterface();
		if (isFunctionPointerAt(isAccessModifier(current()) ? 1 : 0)) return parseFunctionPointer();
		if (keyword.is("struct")) return parseStruct();
		if (keyword.is("enum")) return parseEnum();
		if (keyword.is("class")) return parseClass();
		if (keyword.is("interface")) return parseInterface();
		if (isTypeDeclaration(keyword)) return parseUnsupportedType();
		if (!isAccessModifier(current()) && !current().is("func")) {
			failUnexpected();
		}
		return parseFunction(NodeKind::Function);
	}

	/// <summary>まだ対応していない型の宣言を報告し、本体を含めて読み飛ばす。</summary>
	Node* parseUnsupportedType()
	{
		if (isAccessModifier(current())) take();
		Node* node = ast_.create(NodeKind::Error, current().begin);
		report(ErrorCode::UnexpectedToken, current().begin,
			"'" + std::string(current().text) + "' を使う宣言には、まだ対応していません");
		int depth = 0;
		while (!atEnd()) {
			const LexToken& token = take();
			if (token.is("{")) ++depth;
			if (token.is("}") && --depth <= 0) break;
			if (token.is(";") && depth == 0) break;
		}
		return node;
	}

	/// <summary>import 宣言を読む。</summary>
	Node* parseImport()
	{
		const SourcePosition begin = take().begin;
		if (current().kind != LexKind::String) {
			fail(ErrorCode::MissingToken, previousEnd(), "DLL のパスを表す文字列リテラルがありません");
		}
		Node* node = ast_.create(NodeKind::ImportDeclaration, begin, parseString()->text);
		expect("{");
		while (!atEnd() && !current().is("}")) {
			const size_t start = index_;
			if (isAny(current(), { "import", "package", "using" })) break;
			try {
				if (!isAccessModifier(current()) && !current().is("func")) failUnexpected();
				node->children.push_back(parseFunction(NodeKind::ExternFunction));
			} catch (const SyntaxError&) {
				node->children.push_back(ast_.create(NodeKind::Error, tokens_[start].begin));
				if (index_ == start) take();
				while (!atEnd() && !current().is("}") && !isDeclarationStart(current()) && !accept(";")) {
					take();
				}
			}
		}
		if (!accept("}")) {
			report(ErrorCode::MissingToken, previousEnd(), "'}' がありません");
		}
		return node;
	}

	/// <summary>関数・構造体・列挙・クラスのアクセス修飾子を読む。無い場合と使えない場合は報告し、None を返す。</summary>
	/// <param name="target">メッセージに書く、宣言の種類。</param>
	Access parseAccess(const std::string& target)
	{
		const SourcePosition begin = current().begin;
		if (!isAccessModifier(current())) {
			report(ErrorCode::MissingAccessModifier, begin, target + "の宣言には public または internal が必要です");
			return Access::None;
		}
		const LexToken& modifier = take();
		if (!isMemberOnlyAccess(modifier)) return accessOf(modifier);
		report(ErrorCode::InvalidAccessModifier, begin, "アクセス修飾子 '" + std::string(modifier.text) + "' は" + target + "に使えません");
		return Access::None;
	}

	/// <summary>構造体の宣言を読む。</summary>
	Node* parseStruct()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("構造体");
		expect("struct");
		const LexToken& name = parseDeclaredName(TokenKind::Struct);
		Node* node = setName(ast_.create(NodeKind::Struct, begin, name.text, { nullptr }), name);
		node->access = access;
		if (accept(":")) {
			node->children[0] = parseType();
			while (current().is(",")) {
				report(ErrorCode::MultipleStructBases, current().begin, "構造体の継承元は 1 つだけ指定できます");
				take();
				parseType();
			}
		}
		parseMembers([&] {
			node->children.push_back(parseField());
		});
		return node;
	}

	/// <summary>構造体のフィールドを読む。</summary>
	Node* parseField()
	{
		if (isFieldModifier(current())) {
			report(ErrorCode::FieldModifier, current().begin, "構造体のフィールドに '" + std::string(current().text) + "' は付けられません");
			while (isFieldModifier(current())) take();
		}
		const LexToken& name = parseDeclaredName(TokenKind::Property);
		expect(":");
		Node* type = parseType();
		Node* node = setName(ast_.create(NodeKind::Field, name.begin, name.text, { type }), name);
		expectSemicolon();
		return node;
	}

	/// <summary>列挙の宣言を読む。</summary>
	Node* parseEnum()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("列挙");
		expect("enum");
		const LexToken& name = parseDeclaredName(TokenKind::Enum);
		Node* node = setName(ast_.create(NodeKind::Enum, begin, name.text), name);
		node->access = access;
		if (current().is(":")) {
			report(ErrorCode::EnumBase, current().begin, "列挙は継承できません");
			while (!atEnd() && !current().is("{") && !isDeclarationStart(current())) take();
		}
		if (current().is("{") && next().is("}")) {
			report(ErrorCode::MissingIdentifier, next().begin, "列挙にはメンバーが 1 つ以上必要です");
		}
		parseMembers([&] {
			node->children.push_back(parseEnumMember());
			if (!current().is("}")) expectAfterExpression(",");
		});
		return node;
	}

	/// <summary>列挙のメンバーを、コンマの前まで読む。</summary>
	Node* parseEnumMember()
	{
		const LexToken& name = parseDeclaredName(TokenKind::EnumMember, TokenModifierReadonly);
		Node* value = nullptr;
		if (accept("=")) {
			const LexToken& first = current();
			// 負の値は、意味解析で報告する
			const bool isNegative = accept("-");
			if (current().kind != LexKind::Integer) {
				fail(ErrorCode::MissingExpression, current().begin, "列挙の値には整数リテラルが必要です");
			}
			value = parsePrimary();
			if (isNegative) value = ast_.create(NodeKind::Prefix, first.begin, first.text, { value });
		}
		return setName(ast_.create(NodeKind::EnumMember, name.begin, name.text, { value }), name);
	}

	/// <summary>構造体または列挙の、{ } の中を読む。誤りがあっても、次のフィールドやメンバーから解析を続ける。</summary>
	/// <param name="parseMember">フィールドまたはメンバーを、区切りの記号まで読む処理。</param>
	template <typename Function>
	void parseMembers(Function&& parseMember)
	{
		expect("{");
		while (!atEnd() && !current().is("}")) {
			// 「public a: int32;」は修飾子の誤り、「public func」は次の宣言とみなす
			size_t modifiers = 0;
			while (isFieldModifier(ahead(modifiers))) ++modifiers;
			if (isDeclarationStart(ahead(modifiers))) break;
			const size_t start = index_;
			try {
				parseMember();
			} catch (const SyntaxError&) {
				if (index_ == start) take();
				while (!atEnd() && !current().is("}") && !isDeclarationStart(current()) && !accept(";") && !accept(",")) {
					take();
				}
			}
		}
		if (!accept("}")) {
			report(ErrorCode::MissingToken, previousEnd(), "'}' がありません");
		}
	}

	/// <summary>クラスの宣言を読む。</summary>
	Node* parseClass()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("クラス");
		expect("class");
		const LexToken& name = parseDeclaredName(TokenKind::Class);
		Node* node = setName(ast_.create(NodeKind::Class, begin, name.text, { nullptr }), name);
		node->access = access;
		node->children[0] = parseBaseList();
		parseObjectMembers(*node, [&] { return parseClassMember(node->text); });
		return node;
	}

	/// <summary>クラスまたはインタフェースの継承元を、「:」から読む。</summary>
	/// <returns>BaseList。継承元が無い場合は nullptr。</returns>
	Node* parseBaseList()
	{
		if (!current().is(":")) return nullptr;
		Node* const list = ast_.create(NodeKind::BaseList, take().begin);
		do {
			list->children.push_back(parseType());
		} while (accept(","));
		return list;
	}

	/// <summary>クラスまたはインタフェースのメンバーの並びを、{ から } まで読む。</summary>
	/// <param name="declaration">メンバーを子ノードに加える宣言。</param>
	/// <param name="parseMember">メンバーを 1 つ読む処理。</param>
	template <typename Function>
	void parseObjectMembers(Node& declaration, Function&& parseMember)
	{
		expect("{");
		while (!atEnd() && !current().is("}") && !isNextDeclaration()) {
			const size_t start = index_;
			try {
				declaration.children.push_back(parseMember());
			} catch (const SyntaxError&) {
				skipToMember(start);
			}
		}
		if (!accept("}")) {
			report(ErrorCode::MissingToken, previousEnd(), "'}' がありません");
		}
	}

	/// <summary>インタフェースの宣言を読む。</summary>
	Node* parseInterface()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("インタフェース");
		expect("interface");
		const LexToken& name = parseDeclaredName(TokenKind::Interface);
		Node* node = setName(ast_.create(NodeKind::Interface, begin, name.text, { nullptr }), name);
		node->access = access;
		node->children[0] = parseBaseList();
		parseObjectMembers(*node, [&] { return parseInterfaceMember(); });
		return node;
	}

	/// <summary>インタフェースのメンバーのアクセス修飾子を読む。</summary>
	/// <param name="omitted">省略した場合の値。</param>
	Access parseInterfaceAccess(Access omitted)
	{
		if (!isAccessModifier(current())) return omitted;
		const LexToken& modifier = take();
		if (isAny(modifier, { "public", "publicted", "internal", "protected" })) return accessOf(modifier);
		report(ErrorCode::InterfaceMemberAccess, modifier.begin, "アクセス修飾子 '" + std::string(modifier.text) + "' はインタフェースのメンバーに使えません");
		return omitted;
	}

	/// <summary>インタフェースのメンバーを 1 つ読む。</summary>
	Node* parseInterfaceMember()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseInterfaceAccess(Access::Public);
		if (accept("method")) {
			const LexToken& name = parseDeclaredName(TokenKind::Method);
			Node* const node = setName(ast_.create(NodeKind::InterfaceMethod, begin, name.text), name);
			node->access = access;
			node->children = { parseParameterList(false), nullptr };
			if (accept(":")) node->children[1] = parseType();
			if (current().is("{")) failUnexpected();
			expectSemicolon();
			return node;
		}
		if (!accept("prop")) failUnexpected();
		const LexToken& name = parseDeclaredName(TokenKind::Property);
		expect(":");
		Node* const type = parseType();
		Node* const node = setName(ast_.create(NodeKind::InterfaceProperty, begin, name.text, { type, nullptr, nullptr, nullptr }), name);
		node->access = access;
		node->flags = NodeFlagAccessor;
		const auto addSetter = [&](const SourcePosition& position, Access setterAccess) {
			Node* const parameter = ast_.create(NodeKind::Parameter, position, "value", { type });
			node->children[3] = ast_.create(NodeKind::Setter, position, {}, { parameter, nullptr });
			node->children[3]->access = setterAccess;
		};
		if (!accept("{")) {
			expectSemicolon();
			addSetter(name.begin, access);
			return node;
		}
		parseAccessorName("get");
		if (!current().is("}")) {
			const SourcePosition setPosition = current().begin;
			const Access setterAccess = parseInterfaceAccess(access);
			parseAccessorName("set");
			addSetter(setPosition, setterAccess);
		}
		expect("}");
		return node;
	}

	/// <summary>インタフェースのプロパティの、「get;」または「set;」を読む。</summary>
	void parseAccessorName(std::string_view expected)
	{
		const LexToken& name = current();
		if (name.kind != LexKind::Identifier || name.text != expected) failUnexpected();
		take();
		classify(name, TokenKind::Keyword, TokenModifierNone);
		expectSemicolon();
	}

	/// <summary>指定した数だけ先に、「com interface」があるかどうかを返す。com は、ここだけでキーワードになる。</summary>
	bool isComInterfaceAt(size_t count) const
	{
		return isContextual(ahead(count), "com") && ahead(count + 1).is("interface");
	}

	/// <summary>指定した数だけ先に、関数ポインタ型の宣言の「名前: func」があるかどうかを返す。名前にキーワードを書いた場合も含める。</summary>
	bool isFunctionPointerAt(size_t count) const
	{
		return (ahead(count).kind == LexKind::Identifier || ahead(count).kind == LexKind::Keyword) && ahead(count + 1).is(":") && ahead(count + 2).is("func");
	}

	/// <summary>関数ポインタ型の宣言を読む。</summary>
	Node* parseFunctionPointer()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("関数ポインタ型");
		const LexToken& name = parseDeclaredName(TokenKind::Class);
		Node* const node = setName(ast_.create(NodeKind::FunctionPointer, begin, name.text), name);
		node->access = access;
		expect(":");
		expect("func");
		node->children = { parseParameterList(true), nullptr };
		if (accept(":")) node->children[1] = parseType();
		expectSemicolon();
		return node;
	}

	/// <summary>COM インタフェースの宣言を読む。</summary>
	Node* parseComInterface()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("COM インタフェース");
		classify(take(), TokenKind::Keyword, TokenModifierNone);
		expect("interface");
		const LexToken& name = parseDeclaredName(TokenKind::Interface);
		Node* const node = setName(ast_.create(NodeKind::ComInterface, begin, name.text, { nullptr }), name);
		node->access = access;
		rejectComBase();
		if (!isContextual(current(), "iid")) fail(ErrorCode::MissingToken, previousEnd(), "'iid' がありません");
		classify(take(), TokenKind::Keyword, TokenModifierNone);
		if (current().kind != LexKind::String) {
			fail(ErrorCode::MissingToken, previousEnd(), "IID を表す文字列リテラルがありません");
		}
		// 接尾辞は IID の表記に含められないので、表記の誤りとして報告されるようにする
		const Node* const iid = parseString();
		node->detail = iid->text + iid->detail;
		node->detailPosition = iid->position;
		rejectComBase();
		parseObjectMembers(*node, [&] { return parseComMethod(); });
		return node;
	}

	/// <summary>COM インタフェースに継承元を書いている場合に、報告して読み飛ばす。</summary>
	void rejectComBase()
	{
		if (!current().is(":")) return;
		report(ErrorCode::InvalidComInheritance, current().begin, "com interface に継承元は指定できません。継承元のメソッドも、vtable の順に宣言してください");
		parseBaseList();
	}

	/// <summary>COM インタフェースのメソッドを 1 つ読む。</summary>
	Node* parseComMethod()
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("COM メソッド");
		if (isMemberModifier(current()) || isAny(current(), { "prop", "func" })) {
			report(ErrorCode::InvalidComMember, current().begin, "com interface に宣言できるのは method だけです。'" + std::string(current().text) + "' は使えません");
			while (isMemberModifier(current())) take();
			if (!current().is("method")) {
				take();
				throw SyntaxError{};
			}
		}
		if (!accept("method")) failUnexpected();
		if (current().is("$")) {
			report(ErrorCode::InvalidComMember, current().begin, "COM メソッドの名前に '$' は付けられません");
			take();
		}
		const LexToken& name = parseDeclaredName(TokenKind::Method);
		Node* const node = setName(ast_.create(NodeKind::InterfaceMethod, begin, name.text), name);
		node->access = access;
		node->children = { parseParameterList(false), nullptr };
		if (accept(":")) node->children[1] = parseType();
		if (current().is("{")) failUnexpected();
		expectSemicolon();
		return node;
	}

	/// <summary>クラスのメンバーではなく、ファイルの直下に書く宣言が続いているかどうかを返す。</summary>
	bool isNextDeclaration() const
	{
		size_t modifiers = 0;
		while (isAccessModifier(ahead(modifiers)) || isMemberModifier(ahead(modifiers))) ++modifiers;
		return isAny(ahead(modifiers), { "class", "struct", "interface", "enum", "import", "package", "using" }) || isComInterfaceAt(modifiers);
	}

	/// <summary>誤りのあったクラスのメンバーを、次のメンバーの始まりまで読み飛ばす。</summary>
	void skipToMember(size_t start)
	{
		int depth = 0;
		if (index_ == start && take().is("{")) ++depth;
		while (!atEnd() && !isMemberStart(current()) && !isDeclarationStart(current())) {
			if (current().is("}") && depth == 0) return;
			const LexToken& token = take();
			if (token.is("{")) ++depth;
			if (token.is("}")) --depth;
			if (depth == 0 && (token.is("}") || token.is(";"))) return;
		}
	}

	/// <summary>クラスのメンバーを 1 つ読む。</summary>
	Node* parseClassMember(const std::string& className)
	{
		const SourcePosition begin = current().begin;
		Access access = Access::None;
		if (isAccessModifier(current())) {
			access = accessOf(take());
		} else {
			report(ErrorCode::MissingMemberAccess, begin, "クラスのメンバーにはアクセス修飾子が必要です");
		}
		const LexToken& modifier = current();
		uint32_t flags = NodeFlagNone;
		while (isMemberModifier(current())) {
			if (current().is("abstract")) reportUnsupported();
			const uint32_t flag = current().is("static") ? NodeFlagStatic : current().is("readonly") ? NodeFlagReadonly : NodeFlagOverride;
			if ((flags & flag) != 0) failUnexpected();
			flags |= flag;
			take();
		}

		const bool isInvalidOverride = (flags & NodeFlagOverride) != 0 && ((flags & (NodeFlagStatic | NodeFlagReadonly)) != 0 || !isAny(current(), { "prop", "method" }));
		if (isInvalidOverride) {
			report(ErrorCode::UnexpectedToken, modifier.begin, "override は、static と readonly の付かないメソッドとプロパティだけに付けられます");
			flags &= ~static_cast<uint32_t>(NodeFlagOverride);
		}

		Node* node = nullptr;
		if (current().is("prop")) {
			node = parseProperty(access, flags);
		} else if (isAny(current(), { "method", "func" })) {
			if ((flags & (NodeFlagStatic | NodeFlagReadonly)) != 0) {
				report(ErrorCode::MethodModifier, modifier.begin, "'" + std::string(current().text) + "' に '" + std::string(modifier.text) + "' は付けられません");
			}
			node = parseFunctionRest(current().is("method") ? NodeKind::Method : NodeKind::ClassFunction, begin);
			node->flags |= flags & NodeFlagOverride;
		} else if (flags == NodeFlagNone && (current().is("~") || (current().kind == LexKind::Identifier && next().is("(")))) {
			node = parseConstructorOrDestructor(className);
		} else {
			failUnexpected();
		}
		node->position = begin;
		node->access = access;
		return node;
	}

	/// <summary>コンストラクタまたはデストラクタを、名前または ~ から読む。</summary>
	Node* parseConstructorOrDestructor(const std::string& className)
	{
		const bool isDestructor = accept("~");
		const LexToken& name = parseDeclaredName(TokenKind::Method);
		// text はクラス名にして、書かれた名前が違う場合だけ detail に残す。違うことは意味解析で報告する
		Node* node = setName(ast_.create(isDestructor ? NodeKind::Destructor : NodeKind::Constructor, name.begin, className), name);
		if (name.text != className) node->detail = name.text;
		if (isDestructor) {
			expect("(");
			expect(")");
			node->children = { parseBlock() };
			return node;
		}
		Node* parameters = parseParameterList(false);
		Node* base = nullptr;
		if (accept(":")) base = parseBaseInitializer();
		node->children = { parameters, base, parseBlock() };
		return node;
	}

	/// <summary>基底クラスのコンストラクタの呼び出しを、base から読む。</summary>
	Node* parseBaseInitializer()
	{
		const LexToken& keyword = parseName();
		if (keyword.kind == LexKind::Identifier) {
			if (keyword.text == "base") {
				classify(keyword, TokenKind::Keyword, TokenModifierNone);
			} else {
				report(ErrorCode::UnexpectedToken, keyword.begin, "'" + std::string(keyword.text) + "' はここに書けません。基底クラスのコンストラクタは base(...) で呼び出します");
			}
		}
		Node* const node = ast_.create(NodeKind::BaseInitializer, keyword.begin);
		expect("(");
		// プロパティの初期値と同じように、引数の中の if に return を書かせない
		isInInitializer_ = true;
		try {
			parseArguments(*node);
		} catch (const SyntaxError&) {
			isInInitializer_ = false;
			throw;
		}
		isInInitializer_ = false;
		return node;
	}

	/// <summary>プロパティの宣言を、prop から読む。</summary>
	/// <param name="access">アクセス修飾子。</param>
	/// <param name="flags">NodeFlagStatic と NodeFlagReadonly の組み合わせ。</param>
	Node* parseProperty(Access access, uint32_t flags)
	{
		take();
		const LexToken& mark = current();
		const bool isOwner = accept("$");
		const bool isStatic = (flags & NodeFlagStatic) != 0;
		const bool isReadonly = (flags & NodeFlagReadonly) != 0;
		const LexToken& name = parseDeclaredName(TokenKind::Property,
			(isStatic ? TokenModifierStatic : TokenModifierNone) | (isReadonly ? TokenModifierReadonly : TokenModifierNone));
		expect(":");
		Node* type = parseType();
		Node* node = setName(ast_.create(NodeKind::Property, name.begin, name.text, { type, nullptr, nullptr, nullptr }), name);
		node->flags = flags | (isOwner ? NodeFlagOwner : NodeFlagNone);

		if (current().is("{")) {
			if (isOwner) report(ErrorCode::AccessorOwner, mark.begin, "アクセサ付きプロパティの名前に '$' は付けられません");
			if (isStatic && isReadonly) {
				report(ErrorCode::UnexpectedToken, current().begin, "static と readonly を両方付けたプロパティに、get と set は書けません");
			}
			node->flags |= NodeFlagAccessor;
			parseAccessors(*node, access);
			return node;
		}
		if (isOwner && isReadonly) {
			report(ErrorCode::UnexpectedToken, mark.begin, "readonly を付けたプロパティの名前に '$' は付けられません");
		}
		if (accept("=")) {
			// 関数の本体ではないので、値の中の if に return を書かせない
			isInInitializer_ = true;
			try {
				node->children[1] = parseExpression();
			} catch (const SyntaxError&) {
				isInInitializer_ = false;
				throw;
			}
			isInInitializer_ = false;
		} else if (isStatic) {
			report(ErrorCode::MissingInitializer, previousEnd(), "静的プロパティの宣言には初期値が必要です");
		}
		expectSemicolon();
		return node;
	}

	/// <summary>プロパティの get と set を、{ から読む。</summary>
	void parseAccessors(Node& property, Access access)
	{
		expect("{");
		SourcePosition setPosition = current().begin;
		while (!atEnd() && !current().is("}")) {
			const LexToken* const modifier = isAccessModifier(current()) ? &take() : nullptr;
			const LexToken& name = current();
			const bool isGet = name.kind == LexKind::Identifier && name.text == "get";
			const bool isSet = name.kind == LexKind::Identifier && name.text == "set";
			if ((!isGet && !isSet) || property.children[isGet ? 2 : 3]) failUnexpected();
			if (isSet && property.has(NodeFlagReadonly)) {
				report(ErrorCode::UnexpectedToken, name.begin, "readonly を付けたプロパティに set は書けません");
			}
			if (isGet && modifier) {
				report(ErrorCode::InvalidAccessModifier, modifier->begin, "get にアクセス修飾子は付けられません");
			}
			take();
			classify(name, TokenKind::Keyword, TokenModifierNone);
			if (isGet) {
				property.children[2] = parseBlock();
				continue;
			}
			setPosition = name.begin;
			// 引数 value は、プロパティと同じ型を持つ
			Node* parameter = ast_.create(NodeKind::Parameter, name.begin, "value", { property.children[0] });
			Node* setter = ast_.create(NodeKind::Setter, modifier ? modifier->begin : name.begin, {}, { parameter, parseBlock() });
			setter->access = modifier ? accessOf(*modifier) : access;
			setter->flags = property.flags & NodeFlagStatic;
			property.children[3] = setter;
		}
		if (!property.children[2]) {
			if (property.children[3]) {
				report(ErrorCode::SetterWithoutGetter, setPosition, "プロパティ '" + property.text + "' に get がありません");
			} else {
				report(ErrorCode::MissingToken, current().begin, "プロパティ '" + property.text + "' に get がありません");
			}
		}
		expect("}");
	}

	/// <summary>関数または外部関数の宣言を読む。</summary>
	Node* parseFunction(NodeKind kind)
	{
		const SourcePosition begin = current().begin;
		const Access access = parseAccess("関数");
		if (!current().is("func")) expect("func");
		Node* node = parseFunctionRest(kind, begin);
		node->access = access;
		return node;
	}

	/// <summary>関数・メソッドの宣言を、func または method から読む。</summary>
	Node* parseFunctionRest(NodeKind kind, const SourcePosition& begin)
	{
		take();
		const bool isOwner = accept("$");
		const LexToken& name = parseDeclaredName(kind == NodeKind::Method ? TokenKind::Method : TokenKind::Function);
		Node* node = setName(ast_.create(kind, begin, name.text), name);
		if (isOwner) node->flags |= NodeFlagOwner;
		node->children.push_back(parseParameterList(kind == NodeKind::ExternFunction));
		node->children.push_back(accept(":") ? parseType() : nullptr);

		if (kind != NodeKind::ExternFunction) {
			node->children.push_back(parseBlock());
			return node;
		}
		if (accept("as")) {
			if (current().kind != LexKind::String) {
				fail(ErrorCode::MissingToken, previousEnd(), "DLL 内の関数名を表す文字列リテラルがありません");
			}
			node->detail = parseString()->text;
		}
		expectSemicolon();
		return node;
	}

	/// <summary>引数の宣言の一覧を読む。</summary>
	/// <param name="isExtern">外部関数または関数ポインタ型の引数かどうか。</param>
	Node* parseParameterList(bool isExtern)
	{
		Node* list = ast_.create(NodeKind::ParameterList, current().begin);
		expect("(");
		if (accept(")")) return list;
		do {
			const LexToken& mark = current();
			const bool isOwner = accept("$");
			if (isOwner && isExtern) report(ErrorCode::ExternOwnerParameter, mark.begin, "外部関数と関数ポインタ型の引数名に '$' は付けられません");
			const LexToken& name = parseDeclaredName(TokenKind::Parameter);
			Node* parameter = setName(ast_.create(NodeKind::Parameter, name.begin, name.text), name);
			if (isOwner) parameter->flags |= NodeFlagOwner;
			expect(":");
			if (accept("const")) {
				parameter->isConst = true;
				if (name.kind == LexKind::Identifier) {
					classify(name, TokenKind::Parameter, TokenModifierDeclaration | TokenModifierReadonly);
				}
			}
			parameter->children.push_back(parseType());
			list->children.push_back(parameter);
		} while (accept(","));
		expect(")");
		return list;
	}

	/// <summary>型を読む。</summary>
	Node* parseType()
	{
		const DepthGuard guard(depth_);
		if (current().kind != LexKind::Identifier && !current().isPrimitiveType) {
			fail(ErrorCode::MissingType, current().begin, "型が必要です");
		}
		const LexToken& name = take();
		const bool isArray = name.is("array");
		Node* argument = nullptr;
		if (isArray) expect("<");
		if (isArray || accept("<")) {
			const bool isConst = isArray && accept("const");
			const bool isOwner = isArray && accept("$");
			argument = parseType();
			argument->isConst = isConst;
			if (isOwner) argument->flags |= NodeFlagOwner;
			expectTypeClose();
		}
		Node* node = setName(ast_.create(NodeKind::Type, name.begin, name.text, { argument }), name);
		if (accept("?")) node->flags |= NodeFlagNullable;
		while (accept("[")) {
			// 「T[]」は「array<T>」と同じ
			expect("]");
			node = ast_.create(NodeKind::Type, name.begin, "array", { node });
			if (accept("?")) node->flags |= NodeFlagNullable;
		}
		return node;
	}

	/// <summary>例外クラスの型を読む。型引数と「?」は書けない。名前は、パッケージ名で修飾できる。</summary>
	Node* parseExceptionType()
	{
		if (current().kind != LexKind::Identifier && !current().isPrimitiveType) {
			fail(ErrorCode::MissingType, current().begin, "型が必要です");
		}
		const LexToken* name = &take();
		Node* const node = ast_.create(NodeKind::Type, name->begin, name->text, { nullptr });
		while (name->kind == LexKind::Identifier && accept(".")) {
			classify(*name, TokenKind::Package, TokenModifierNone);
			name = &parseName();
			node->text += '.';
			node->text += name->text;
		}
		return setName(node, *name);
	}

	/// <summary>配列リテラルを読む。</summary>
	Node* parseArrayLiteral()
	{
		Node* const node = ast_.create(NodeKind::ArrayLiteral, take().begin);
		if (accept("]")) return node;
		do {
			node->children.push_back(parseExpression());
		} while (accept(","));
		expectAfterExpression("]");
		return node;
	}

	/// <summary>型引数を閉じる '>' を読む。'>>' のようなトークンは、先頭の 1 文字だけを読む。</summary>
	void expectTypeClose()
	{
		LexToken& token = tokens_[index_];
		if (token.kind == LexKind::Symbol && token.text.size() > 1 && token.text.front() == '>') {
			token.text.remove_prefix(1);
			++token.begin.offset;
			++token.begin.column;
			return;
		}
		expect(">");
	}

	// ---- 文 ----

	/// <summary>ブロックを読む。</summary>
	Node* parseBlock()
	{
		Node* block = ast_.create(NodeKind::Block, current().begin);
		expect("{");
		while (!atEnd() && !current().is("}") && !isDeclarationStart(current())) {
			const size_t start = index_;
			try {
				block->children.push_back(parseStatement(false));
			} catch (const SyntaxError&) {
				block->children.push_back(ast_.create(NodeKind::Error, tokens_[start].begin));
				skipToStatementEnd(start);
			}
		}
		block->namePosition = current().begin;
		if (!accept("}")) {
			report(ErrorCode::MissingToken, previousEnd(), "'}' がありません");
		}
		return block;
	}

	/// <summary>文を 1 つ読む。セミコロンの無い式で終わる場合は、値として式のノードをそのまま返す。</summary>
	/// <param name="isIfBody">{ } を省略した if の本体かどうか。</param>
	Node* parseStatement(bool isIfBody)
	{
		const DepthGuard guard(depth_);
		const LexToken& token = current();
		if (isAny(token, { "const", "var" })) {
			Node* node = parseVariable();
			if (node->children[1]->kind == NodeKind::StructInitializer && !current().is(";")) {
				report(ErrorCode::StructVariableSyntax, previousEnd(), "構造体の変数宣言の終わりに ';' がありません");
				return node;
			}
			expectSemicolon();
			return node;
		}
		if (token.is("if")) return parseIfStatement();
		if (token.is("while")) return parseWhile(take().begin);
		if (token.is("loop")) return parseLoop();
		if (token.is("for")) return parseFor();
		if (isAny(token, { "break", "continue" })) {
			take();
			Node* node = ast_.create(token.is("break") ? NodeKind::Break : NodeKind::Continue, token.begin);
			expectSemicolon();
			return node;
		}
		if (token.is("return")) {
			if (isInInitializer_) failUnexpected();
			take();
			Node* value = current().is(";") || current().is("}") ? nullptr : parseExpression();
			Node* node = ast_.create(NodeKind::Return, token.begin, {}, { value });
			expectSemicolon();
			return node;
		}
		if (token.is("throw")) return parseThrow();
		if (token.is("try")) return parseTry();
		if (isAny(token, { "switch", "foreach", "lock" })) failUnsupported();
		// 文の先頭にブロックは書けないので、構造体の初期化の形の場合だけ、式として読む
		if (token.is("{") && !(next().kind == LexKind::Identifier && ahead(2).is("="))) failUnexpected();

		Node* expression = parseExpression();
		if (current().is("}") || (isIfBody && current().is("else"))) return expression;
		expectSemicolon();
		return ast_.create(NodeKind::ExpressionStatement, token.begin, {}, { expression });
	}

	/// <summary>変数宣言を、最後のセミコロンの前まで読む。</summary>
	Node* parseVariable()
	{
		const LexToken& keyword = take();
		const bool isConst = keyword.is("const");
		const bool isOwner = accept("$");
		const LexToken& name = parseDeclaredName(TokenKind::Variable, isConst ? TokenModifierReadonly : TokenModifierNone);
		Node* type = accept(":") ? parseType() : nullptr;
		Node* initializer = nullptr;
		if (accept("=")) {
			initializer = parseExpression();
		} else if (current().is("{")) {
			report(ErrorCode::StructVariableSyntax, previousEnd(), "構造体の初期化には '=' が必要です");
			initializer = parseExpression();
		} else {
			const SourcePosition position = previousEnd();
			report(ErrorCode::MissingInitializer, position, "変数宣言には初期値が必要です");
			if (!current().is(";")) throw SyntaxError{};
			initializer = ast_.create(NodeKind::Error, position);
		}
		Node* node = setName(ast_.create(NodeKind::Variable, keyword.begin, name.text, { type, initializer }), name);
		node->isConst = isConst;
		if (isOwner) node->flags |= NodeFlagOwner;
		return node;
	}

	/// <summary>かっこで囲まれた条件式を読む。誤りがあっても、かっこが閉じていれば後ろの解析を続ける。</summary>
	Node* parseCondition()
	{
		const size_t open = index_;
		expect("(");
		try {
			Node* condition = parseExpression();
			expectAfterExpression(")");
			return condition;
		} catch (const SyntaxError&) {
			if (!skipCloseParenthesis(open)) throw;
			return ast_.create(NodeKind::Error, tokens_[open].begin);
		}
	}

	/// <summary>if 文を読む。</summary>
	Node* parseIfStatement()
	{
		const SourcePosition begin = take().begin;
		Node* condition = parseCondition();
		Node* thenBody = parseIfBody();
		Node* elseBody = accept("else") ? parseIfBody() : nullptr;
		return ast_.create(NodeKind::IfStatement, begin, {}, { condition, thenBody, elseBody });
	}

	/// <summary>if 文の本体を読む。</summary>
	Node* parseIfBody()
	{
		return current().is("{") ? parseBlock() : parseStatement(true);
	}

	/// <summary>while 文を、while の次から読む。</summary>
	Node* parseWhile(const SourcePosition& begin)
	{
		Node* condition = parseCondition();
		Node* body = parseLoopBody();
		return ast_.create(NodeKind::While, begin, {}, { condition, body });
	}

	/// <summary>loop 文または loop while 文を読む。</summary>
	Node* parseLoop()
	{
		const SourcePosition begin = take().begin;
		if (accept("while")) return parseWhile(begin);
		Node* body = parseLoopBody();
		Node* condition = nullptr;
		if (accept("while")) {
			condition = parseCondition();
			expectSemicolon();
		}
		return ast_.create(NodeKind::Loop, begin, {}, { body, condition });
	}

	/// <summary>for 文を読む。</summary>
	Node* parseFor()
	{
		const SourcePosition begin = take().begin;
		const size_t open = index_;
		Node* node = ast_.create(NodeKind::For, begin);
		expect("(");
		try {
			Node* initializer = nullptr;
			if (isAny(current(), { "const", "var" })) {
				initializer = parseVariable();
			} else if (!current().is(";")) {
				initializer = parseExpression();
			}
			expectAfterExpression(";");
			Node* condition = current().is(";") ? nullptr : parseExpression();
			expectAfterExpression(";");
			Node* update = current().is(")") ? nullptr : parseExpression();
			expectAfterExpression(")");
			node->children = { initializer, condition, update };
		} catch (const SyntaxError&) {
			if (!skipCloseParenthesis(open)) throw;
			Node* error = ast_.create(NodeKind::Error, tokens_[open].begin);
			node->children = { error, error, error };
		}
		node->children.push_back(parseLoopBody());
		return node;
	}

	/// <summary>throw 文を読む。</summary>
	Node* parseThrow()
	{
		Node* const node = ast_.create(NodeKind::Throw, take().begin, {}, { nullptr, nullptr });
		if (accept("<")) {
			node->children[1] = parseExceptionType();
			expectTypeClose();
			if (current().is("new")) {
				node->children[0] = parseKeywordExpression();
			} else {
				report(ErrorCode::ThrowTypeWithoutNew, current().begin, "throw<型名> の後に書けるのは new(...) だけです");
				if (!current().is(";") && !current().is("}")) node->children[0] = parseExpression();
			}
		} else if (!current().is(";") && !current().is("}")) {
			node->children[0] = parseExpression();
		}
		expectSemicolon();
		return node;
	}

	/// <summary>try 文または try 式を読む。値の有無は、意味解析で調べる。</summary>
	Node* parseTry()
	{
		const SourcePosition begin = take().begin;
		Node* const node = ast_.create(NodeKind::Try, begin);
		node->children.push_back(parseBlock());
		while (current().is("catch")) {
			node->children.push_back(parseCatch());
		}
		if (current().is("finally")) {
			const SourcePosition position = take().begin;
			node->children.push_back(ast_.create(NodeKind::Finally, position, {}, { parseBlock() }));
		}
		if (node->children.size() == 1) {
			report(ErrorCode::TryWithoutHandler, begin, "try に catch も finally もありません");
		}
		return node;
	}

	/// <summary>catch を読む。かっこの中に誤りがあっても、かっこが閉じていれば後ろの解析を続ける。</summary>
	Node* parseCatch()
	{
		Node* const node = ast_.create(NodeKind::Catch, take().begin, {}, { nullptr });
		const size_t open = index_;
		if (accept("(")) {
			try {
				if (accept("$")) node->flags |= NodeFlagOwner;
				const LexToken& name = parseDeclaredName(TokenKind::Variable, TokenModifierReadonly);
				setName(node, name)->text = name.text;
				node->isConst = true;
				expect(":");
				node->children[0] = parseExceptionType();
				expect(")");
			} catch (const SyntaxError&) {
				if (!skipCloseParenthesis(open)) throw;
			}
		}
		node->children.push_back(parseBlock());
		return node;
	}

	/// <summary>繰り返しの本体を読む。</summary>
	Node* parseLoopBody()
	{
		if (current().is("{")) return parseBlock();
		report(ErrorCode::LoopBodyNotBlock, current().begin, "ループの本体は { } で囲む必要があります");
		return parseStatement(false);
	}

	// ---- 式 ----

	/// <summary>式を読む。</summary>
	Node* parseExpression()
	{
		const DepthGuard guard(depth_);
		Node* left = parseBinary(1);
		const bool isSwap = current().is("$$");
		if (!isSwap && !isAssignment(current())) return left;
		const LexToken& op = take();
		Node* right = parseExpression();
		if (isSwap) return setName(ast_.create(NodeKind::Swap, left->position, {}, { left, right }), op);
		return setName(ast_.create(NodeKind::Assignment, left->position, op.text, { left, right }), op);
	}

	/// <summary>指定した優先順位以上の二項演算を読む。</summary>
	Node* parseBinary(int minimum)
	{
		const DepthGuard guard(depth_);
		Node* left = parsePrefix();
		for (;;) {
			if (current().is("is") && nullTestPrecedence >= minimum) {
				left = parseNullTest(left);
				continue;
			}
			const int precedence = binaryPrecedence(current());
			if (precedence < minimum) return left;
			const LexToken& op = take();
			Node* right = parseBinary(precedence + 1);
			left = setName(ast_.create(NodeKind::Binary, left->position, op.text, { left, right }), op);
		}
	}

	/// <summary>「is null」または「is not null」を読む。</summary>
	/// <param name="operand">左側の式。</param>
	Node* parseNullTest(Node* operand)
	{
		const bool isNegated = next().is("not");
		// 型を調べる「is」は、まだ仕様が決まっていない
		if (!ahead(isNegated ? 2 : 1).is("null")) failUnsupported();
		const LexToken& op = take();
		if (isNegated) take();
		take();
		return setName(ast_.create(NodeKind::NullTest, operand->position, isNegated ? "is not null" : "is null", { operand }), op);
	}

	/// <summary>前置の単項演算を読む。</summary>
	Node* parsePrefix()
	{
		if (!isAny(current(), { "+", "-", "!", "~", "++", "--", "$" })) {
			return parsePostfix();
		}
		const DepthGuard guard(depth_);
		const LexToken& op = take();
		if (op.is("$")) {
			if (current().kind != LexKind::Identifier) {
				fail(ErrorCode::MissingIdentifier, current().begin, "'$' の後には、変数または関数の名前が必要です");
			}
			return ast_.create(NodeKind::Move, op.begin, {}, { parsePostfix() });
		}
		Node* operand = parsePrefix();
		return ast_.create(NodeKind::Prefix, op.begin, op.text, { operand });
	}

	/// <summary>呼び出し・添え字・メンバーアクセス・後置の単項演算を読む。</summary>
	Node* parsePostfix()
	{
		Node* node = parsePrimary();
		for (;;) {
			const LexToken& op = current();
			if (accept("(")) {
				node = ast_.create(NodeKind::Call, node->position, {}, { node });
				parseArguments(*node);
			} else if (accept("[")) {
				Node* index = parseExpression();
				expectAfterExpression("]");
				node = setName(ast_.create(NodeKind::Index, node->position, {}, { node, index }), op);
			} else if (accept(".")) {
				const LexToken& mark = current();
				const bool isMove = accept("$");
				const LexToken& name = parseMemberName();
				node = setName(ast_.create(NodeKind::Member, node->position, name.text, { node }), name);
				if (!isMove) continue;
				if (accept("(")) {
					node = ast_.create(NodeKind::Call, node->position, {}, { node });
					parseArguments(*node);
				}
				node = ast_.create(NodeKind::Move, node->position, {}, { node });
				node->namePosition = mark.begin;
			} else if (accept("++") || accept("--")) {
				node = setName(ast_.create(NodeKind::Postfix, node->position, op.text, { node }), op);
			} else {
				return node;
			}
		}
	}

	/// <summary>関数呼び出しなどの引数を、'(' の次から読み、call の子ノードに加える。</summary>
	void parseArguments(Node& call)
	{
		if (accept(")")) return;
		do {
			call.children.push_back(parseExpression());
		} while (accept(","));
		expectAfterExpression(")");
	}

	/// <summary>リテラル・名前・かっこなど、式の最小の単位を読む。</summary>
	Node* parsePrimary()
	{
		const LexToken& token = current();
		switch (token.kind) {
		case LexKind::Identifier:
			if (isComOperation()) return parseComOperation();
			take();
			return setName(ast_.create(NodeKind::Name, token.begin, token.text), token);
		case LexKind::Integer:
			take();
			return ast_.create(NodeKind::IntegerLiteral, token.begin, token.text);
		case LexKind::Float:
			take();
			return ast_.create(NodeKind::FloatLiteral, token.begin, token.text);
		case LexKind::String:
			return parseString();
		case LexKind::Character: {
			take();
			Node* const node = ast_.create(NodeKind::CharacterLiteral, token.begin, token.value);
			node->detail = token.suffix;
			return node;
		}
		case LexKind::Keyword:
			return parseKeywordExpression();
		case LexKind::Symbol:
			if (token.is("(")) return parseParenthesized();
			if (token.is("{")) return parseStructInitializer();
			if (token.is("[")) return parseArrayLiteral();
			if (token.is(".") && isNumberRightAfter(token)) {
				report(ErrorCode::NumberStartsWithDot, token.begin, "数値は小数点から始められません");
				take();
				return ast_.create(NodeKind::FloatLiteral, token.begin, "." + std::string(take().text));
			}
			break;
		case LexKind::EndOfFile:
		case LexKind::Invalid:
			break;
		}
		failMissingExpression();
	}

	/// <summary>「com.操作名&lt;型&gt;(」の形の、COM の組み込み操作が続いているかどうかを返す。</summary>
	/// <remarks>この形は、比較が連なる式としては型が合わないので、com という名前の変数などがあっても、意味は変わらない。</remarks>
	bool isComOperation() const
	{
		if (!isContextual(current(), "com") || !next().is(".") || ahead(2).kind != LexKind::Identifier || !isComOperationName(ahead(2).text) || !ahead(3).is("<")) return false;
		int depth = 1;
		for (size_t i = 4;; ++i) {
			const LexToken& token = ahead(i);
			if (token.is("<")) {
				++depth;
			} else if (token.is(">") || token.is(">>")) {
				depth -= token.is(">") ? 1 : 2;
				if (depth <= 0) return depth == 0 && ahead(i + 1).is("(");
			} else if (token.kind != LexKind::Identifier && token.kind != LexKind::Keyword && !isAny(token, { ".", "?", "$", "[", "]" })) {
				return false;
			}
		}
	}

	/// <summary>型引数の付いた COM の組み込み操作を読む。型引数の無いものは、意味解析で呼び出しと区別する。</summary>
	Node* parseComOperation()
	{
		const LexToken& package = take();
		classify(package, TokenKind::Keyword, TokenModifierNone);
		expect(".");
		const LexToken& name = take();
		classify(name, TokenKind::Function, TokenModifierNone);
		Node* const node = setName(ast_.create(NodeKind::ComOperation, package.begin, name.text), name);
		expect("<");
		node->children.push_back(parseType());
		expectTypeClose();
		expect("(");
		parseArguments(*node);
		return node;
	}

	/// <summary>指定した現在のトークンの直後に、空白を挟まずに数値が続くかどうかを返す。</summary>
	bool isNumberRightAfter(const LexToken& token) const
	{
		const LexToken& following = next();
		return (following.kind == LexKind::Integer || following.kind == LexKind::Float)
			&& following.begin.offset == token.end.offset;
	}

	/// <summary>式が無いことを報告して戻る。</summary>
	[[noreturn]] void failMissingExpression()
	{
		fail(ErrorCode::MissingExpression, current().begin, "式が必要です");
	}

	/// <summary>構造体の中括弧による初期化を読む。</summary>
	Node* parseStructInitializer()
	{
		const DepthGuard guard(depth_);
		Node* node = ast_.create(NodeKind::StructInitializer, take().begin);
		do {
			// 最後のフィールドの後のコンマ
			if (current().is("}") && !node->children.empty()) break;
			try {
				const LexToken& name = parseName();
				Node* field = setName(ast_.create(NodeKind::FieldInitializer, name.begin, name.text), name);
				expect("=");
				field->children.push_back(parseExpression());
				node->children.push_back(field);
				if (!current().is("}") && !current().is(",")) expectAfterExpression("}");
			} catch (const SyntaxError&) {
				node->children.push_back(ast_.create(NodeKind::Error, current().begin));
				skipToFieldEnd();
			}
		} while (accept(","));
		expect("}");
		return node;
	}

	/// <summary>中括弧による初期化の中で、次のコンマまたは閉じかっこまで読み飛ばす。閉じられていない場合は、文の単位まで戻る。</summary>
	void skipToFieldEnd()
	{
		int depth = 0;
		while (depth > 0 || (!current().is(",") && !current().is("}"))) {
			if (atEnd() || current().is(";") || isDeclarationStart(current())) throw SyntaxError{};
			if (current().is("{")) ++depth;
			if (current().is("}")) --depth;
			take();
		}
	}

	/// <summary>かっこで囲まれた式を読む。</summary>
	Node* parseParenthesized()
	{
		const SourcePosition begin = take().begin;
		Node* inner = parseExpression();
		expectAfterExpression(")");
		return ast_.create(NodeKind::Parenthesized, begin, {}, { inner });
	}

	/// <summary>キーワードで始まる式を読む。</summary>
	Node* parseKeywordExpression()
	{
		const LexToken& token = current();
		if (isAny(token, { "true", "false" })) {
			take();
			return ast_.create(NodeKind::BoolLiteral, token.begin, token.text);
		}
		if (token.is("if")) return parseIfExpression();
		if (token.is("try")) return parseTry();
		if (token.is("cast")) {
			take();
			expect("<");
			Node* type = parseType();
			expectTypeClose();
			expect("(");
			Node* operand = parseExpression();
			expectAfterExpression(")");
			return ast_.create(NodeKind::Cast, token.begin, {}, { type, operand });
		}
		if (token.is("sizeof")) {
			take();
			expect("(");
			Node* type = parseType();
			expect(")");
			return ast_.create(NodeKind::SizeOf, token.begin, {}, { type });
		}
		if (token.is("addressof")) {
			take();
			expect("(");
			const LexToken& name = parseName();
			Node* target = setName(ast_.create(NodeKind::Name, name.begin, name.text), name);
			expect(")");
			return ast_.create(NodeKind::AddressOf, token.begin, {}, { target });
		}
		if (token.is("this")) {
			take();
			return ast_.create(NodeKind::This, token.begin);
		}
		if (token.is("new")) {
			take();
			Node* node = ast_.create(NodeKind::New, token.begin);
			expect("(");
			parseArguments(*node);
			return node;
		}
		if (token.is("null")) {
			take();
			return ast_.create(NodeKind::NullLiteral, token.begin);
		}
		failMissingExpression();
	}

	/// <summary>if 式を読む。else が無い場合は、意味解析でエラーにする。</summary>
	Node* parseIfExpression()
	{
		const SourcePosition begin = take().begin;
		Node* condition = parseCondition();
		Node* thenValue = parseIfValue();
		Node* elseValue = accept("else") ? parseIfValue() : nullptr;
		return ast_.create(NodeKind::IfExpression, begin, {}, { condition, thenValue, elseValue });
	}

	/// <summary>if 式の値を読む。</summary>
	Node* parseIfValue()
	{
		return current().is("{") ? parseBlock() : parseExpression();
	}

	/// <summary>文字列リテラルを読む。空白だけを挟んで続くリテラルは連結する。</summary>
	Node* parseString()
	{
		const LexToken& first = take();
		Node* node = ast_.create(NodeKind::StringLiteral, first.begin, first.value);
		node->detail = first.suffix;
		while (current().kind == LexKind::String && !current().afterComment) {
			if (current().suffix != first.suffix) {
				report(ErrorCode::StringSuffixMismatch, current().begin, "接尾辞が異なる文字列リテラルは連結できません");
			}
			node->text += take().value;
		}
		return node;
	}

	std::vector<LexToken>& tokens_;
	std::vector<Token>& publicTokens_;
	SourceErrors& errors_;
	Ast ast_;
	size_t index_ = 0;
	int depth_ = 0;
	bool isInInitializer_ = false; // プロパティの初期値または base(...) の引数を読んでいる
	bool hasReported_ = false;
	uint32_t lastErrorOffset_ = 0;
};

} // namespace

Ast parse(LexResult& tokens, SourceErrors& errors)
{
	return Parser(tokens, errors).run();
}

} // namespace yca
