// lexer.cpp : 字句解析
#include "pch.h"
#include "lexer.h"

#include <algorithm>
#include <iterator>

namespace yca {
namespace {

constexpr std::string_view utf8Bom = "\xEF\xBB\xBF";

// 型を表さないキーワード
constexpr std::string_view keywords[] = {
	"using", "import", "package",
	"class", "struct", "interface", "enum",
	"override", "abstract",
	"public", "publicted", "internal", "protected", "intected", "instance", "inside", "private", "owner",
	"readonly", "static",
	"prop", "method", "func",
	"new", "this",
	"const", "var",
	"if", "else", "loop", "while", "for", "foreach", "in", "switch", "case", "default",
	"continue", "break", "return",
	"try", "catch", "finally", "throw",
	"is", "as", "lock",
	"null", "true", "false", "and", "or", "not",
	"cast", "addressof", "sizeof",
};

// 型を表すキーワード
constexpr std::string_view primitiveTypes[] = {
	"object", "array",
	"bool",
	"int", "int8", "int16", "int32", "int64",
	"uint", "uint8", "uint16", "uint32", "uint64",
	"char", "char8", "char16", "char32",
	"float", "double",
	"string", "string8", "string16", "string32",
	"handle",
};

// 演算子と記号。長いものから順に調べる
constexpr std::string_view symbols[] = {
	"&&=", "||=", "^^=", "<<=", ">>=",
	"&&", "||", "^^", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "$$",
	"+", "-", "*", "/", "%", "<", ">", "=", "&", "|", "^", "!", "~", ".", "$",
	",", "(", ")", "[", "]", "{", "}", ":", ";", "?", "@",
};

constexpr std::string_view punctuations = ",()[]{}:;?@";

/// <summary>配列に文字列が含まれるかどうかを返す。</summary>
template <size_t N>
bool contains(const std::string_view (&list)[N], std::string_view text)
{
	return std::find(std::begin(list), std::end(list), text) != std::end(list);
}

/// <summary>10 進数字かどうかを返す。</summary>
bool isDigit(char c)
{
	return c >= '0' && c <= '9';
}

/// <summary>識別子の先頭に使える文字かどうかを返す。</summary>
bool isLetter(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

/// <summary>識別子の 2 文字目以降に使える文字かどうかを返す。</summary>
bool isIdentifierPart(char c)
{
	return isLetter(c) || isDigit(c);
}

/// <summary>16 進数字の値を返す。16 進数字でない場合は -1。</summary>
int hexValue(char c)
{
	if (isDigit(c)) return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/// <summary>コードポイントを UTF-8 にして追加する。</summary>
void appendUtf8(std::string& out, uint32_t codePoint)
{
	if (codePoint < 0x80) {
		out += static_cast<char>(codePoint);
	} else if (codePoint < 0x800) {
		out += static_cast<char>(0xC0 | (codePoint >> 6));
		out += static_cast<char>(0x80 | (codePoint & 0x3F));
	} else if (codePoint < 0x10000) {
		out += static_cast<char>(0xE0 | (codePoint >> 12));
		out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
		out += static_cast<char>(0x80 | (codePoint & 0x3F));
	} else {
		out += static_cast<char>(0xF0 | (codePoint >> 18));
		out += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F));
		out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
		out += static_cast<char>(0x80 | (codePoint & 0x3F));
	}
}

/// <summary>先頭にある UTF-8 の 1 文字のバイト数を返す。正しくない場合は 0。</summary>
size_t utf8SequenceLength(std::string_view text)
{
	const auto byteAt = [&](size_t i) { return static_cast<uint8_t>(text[i]); };
	const uint8_t first = byteAt(0);
	if (first < 0x80) return 1;

	// 2 バイト目の範囲を絞ることで、冗長な表現・サロゲート・U+10FFFF を超える値を除く
	size_t length = 0;
	uint8_t low = 0x80;
	uint8_t high = 0xBF;
	if (first >= 0xC2 && first <= 0xDF) {
		length = 2;
	} else if (first >= 0xE0 && first <= 0xEF) {
		length = 3;
		if (first == 0xE0) low = 0xA0;
		if (first == 0xED) high = 0x9F;
	} else if (first >= 0xF0 && first <= 0xF4) {
		length = 4;
		if (first == 0xF0) low = 0x90;
		if (first == 0xF4) high = 0x8F;
	} else {
		return 0;
	}
	if (text.size() < length || byteAt(1) < low || byteAt(1) > high) return 0;
	for (size_t i = 2; i < length; ++i) {
		if ((byteAt(i) & 0xC0) != 0x80) return 0;
	}
	return length;
}

/// <summary>字句解析器。</summary>
class Lexer {
public:
	/// <summary>解析の対象と、エラーの記録先を指定して作る。</summary>
	Lexer(std::string_view text, StringNewline newline, SourceErrors& errors)
		: text_(text), newline_(newline), errors_(errors)
	{
	}

	/// <summary>最後まで解析する。</summary>
	LexResult run()
	{
		if (text_.starts_with(utf8Bom)) {
			position_.offset = static_cast<uint32_t>(utf8Bom.size());
		}
		while (!atEnd()) {
			scanToken();
		}
		LexToken end;
		end.begin = position_;
		end.end = position_;
		end.afterComment = afterComment_;
		end.suppressErrors = suppressNext_;
		result_.tokens.push_back(std::move(end));
		return std::move(result_);
	}

private:
	/// <summary>ソースの終わりに達したかどうかを返す。</summary>
	bool atEnd() const
	{
		return position_.offset >= text_.size();
	}

	/// <summary>現在位置から distance バイト先の文字を返す。範囲外の場合は '\0'。</summary>
	char peek(size_t distance = 0) const
	{
		const size_t index = position_.offset + distance;
		return index < text_.size() ? text_[index] : '\0';
	}

	/// <summary>現在位置に CR LF または LF があるときの改行のバイト数を返す。無い場合は 0。</summary>
	size_t newlineLength() const
	{
		if (peek() == '\n') return 1;
		return peek() == '\r' && peek(1) == '\n' ? 2 : 0;
	}

	/// <summary>1 文字（コードポイント）進む。</summary>
	void advance()
	{
		if (text_[position_.offset] == '\n') {
			++position_.offset;
			++position_.line;
			position_.column = 1;
			return;
		}
		do {
			++position_.offset;
		} while (!atEnd() && (static_cast<uint8_t>(text_[position_.offset]) & 0xC0) == 0x80);
		++position_.column;
	}

	/// <summary>指定した文字数だけ進む。</summary>
	void advance(size_t count)
	{
		for (size_t i = 0; i < count; ++i) {
			advance();
		}
	}

	/// <summary>識別子に使える文字が続く間進み、その文字列を返す。</summary>
	std::string_view takeIdentifierPart()
	{
		const uint32_t begin = position_.offset;
		while (isIdentifierPart(peek())) {
			advance();
		}
		return text_.substr(begin, position_.offset - begin);
	}

	/// <summary>数字が続く間進む。</summary>
	/// <returns>1 文字以上進んだ場合は true。</returns>
	bool takeDigits()
	{
		const uint32_t begin = position_.offset;
		while (isDigit(peek())) {
			advance();
		}
		return position_.offset != begin;
	}

	/// <summary>エラーを記録する。</summary>
	void report(ErrorCode code, const SourcePosition& position, std::string message)
	{
		errors_.push_back({ code, position, std::move(message) });
	}

	/// <summary>公開するトークンを追加する。</summary>
	void addPublicToken(TokenKind kind, const SourcePosition& begin)
	{
		result_.publicTokens.push_back({ begin.offset, position_.offset - begin.offset, kind, TokenModifierNone });
	}

	/// <summary>begin から現在位置までのトークンを追加する。</summary>
	LexToken& addToken(LexKind kind, TokenKind publicKind, const SourcePosition& begin)
	{
		LexToken token;
		token.kind = kind;
		token.text = text_.substr(begin.offset, position_.offset - begin.offset);
		token.begin = begin;
		token.end = position_;
		token.publicIndex = static_cast<uint32_t>(result_.publicTokens.size());
		token.afterComment = afterComment_;
		token.suppressErrors = suppressNext_ || kind == LexKind::Invalid;
		afterComment_ = false;
		suppressNext_ = false;
		addPublicToken(publicKind, begin);
		result_.tokens.push_back(std::move(token));
		return result_.tokens.back();
	}

	/// <summary>空白・コメント・トークンのどれか 1 つを読む。</summary>
	void scanToken()
	{
		const char c = peek();
		if (c == ' ' || c == '\t' || newlineLength() != 0) {
			advance();
		} else if (c == '/' && (peek(1) == '/' || peek(1) == '*')) {
			scanComment();
		} else if (isLetter(c)) {
			scanWord();
		} else if (isDigit(c)) {
			scanNumber();
		} else if (c == '"') {
			scanString();
		} else if (c == '\'') {
			scanCharacter();
		} else if (!scanSymbol()) {
			scanInvalid();
		}
	}

	/// <summary>コメントを読む。</summary>
	void scanComment()
	{
		const SourcePosition begin = position_;
		const bool isBlock = peek(1) == '*';
		bool closed = !isBlock;
		advance(2);
		while (!atEnd()) {
			if (!isBlock && newlineLength() != 0) break;
			if (isBlock && peek() == '*' && peek(1) == '/') {
				advance(2);
				closed = true;
				break;
			}
			advance();
		}
		afterComment_ = true;
		if (!closed) {
			report(ErrorCode::UnterminatedComment, begin, "ブロックコメントが閉じられていません");
			suppressNext_ = true;
		}
		addPublicToken(closed ? TokenKind::Comment : TokenKind::Unknown, begin);
	}

	/// <summary>識別子またはキーワードを読む。</summary>
	void scanWord()
	{
		const SourcePosition begin = position_;
		const std::string_view word = takeIdentifierPart();
		if (contains(primitiveTypes, word)) {
			addToken(LexKind::Keyword, TokenKind::PrimitiveType, begin).isPrimitiveType = true;
		} else if (contains(keywords, word)) {
			addToken(LexKind::Keyword, TokenKind::Keyword, begin);
		} else {
			addToken(LexKind::Identifier, TokenKind::Identifier, begin);
		}
	}

	/// <summary>数値リテラルを読む。値の範囲は意味解析で検査する。</summary>
	void scanNumber()
	{
		const SourcePosition begin = position_;
		bool isFloat = false;
		bool canHaveExponent = true;
		bool valid = true;

		const bool isHex = peek() == '0' && peek(1) == 'x';
		const bool isBinary = peek() == '0' && peek(1) == 'b';
		if (isHex || isBinary) {
			advance(2);
			const uint32_t digitsBegin = position_.offset;
			if (isHex) {
				while (isDigit(peek()) || (peek() >= 'a' && peek() <= 'f')) {
					advance();
				}
			} else {
				while (peek() == '0' || peek() == '1') {
					advance();
				}
			}
			if (position_.offset == digitsBegin) {
				valid = false;
			}
		} else {
			takeDigits();
		}
		if (isBinary) {
			const uint32_t invalidBegin = position_.offset;
			while (isDigit(peek())) {
				valid = false;
				advance();
			}
			if (position_.offset != invalidBegin) valid = false;
		}
		if (isHex || isBinary) {
			const std::string_view suffix = takeIdentifierPart();
			bool suffixValid = true;
			if (!suffix.empty()) {
				constexpr std::string_view integerSuffixes[] = { "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64" };
				if (!contains(integerSuffixes, suffix)) {
					report(ErrorCode::InvalidNumberSuffix, begin,
						"数値リテラルの直後に、接尾辞として使えない '" + std::string(suffix) + "' があります");
					valid = false;
					suffixValid = false;
				}
			}
			if (!valid && suffixValid) {
				report(ErrorCode::InvalidNumberSuffix, begin,
					isHex ? "16 進整数リテラルに数字がないか、16 進数字として使えない文字があります"
						: "2 進整数リテラルに数字がないか、2 進数字として使えない文字があります");
			}
			addToken(LexKind::Integer, valid ? TokenKind::Number : TokenKind::Unknown, begin)
				.suffix = suffix;
			return;
		}
		if (peek() == '.' && !isLetter(peek(1)) && peek(1) != '.') {
			isFloat = true;
			advance();
			// 小数点で終わる形（123.）には指数も接尾辞も付かない
			canHaveExponent = takeDigits();
		}
		if (canHaveExponent && peek() == 'e') {
			const bool hasSign = peek(1) == '+' || peek(1) == '-';
			// 1east のような形は、指数ではなく正しくない接尾辞として扱う
			if (hasSign || !isLetter(peek(1))) {
				isFloat = true;
				advance(hasSign ? 2 : 1);
				if (!takeDigits()) {
					report(ErrorCode::MissingExponentDigits, begin, "浮動小数リテラルの指数に数字がありません");
					takeIdentifierPart();
					valid = false;
				}
			}
		}

		const std::string_view suffix = takeIdentifierPart();
		if (suffix == "f32" || suffix == "f64") {
			isFloat = true;
		} else if (!suffix.empty()) {
			constexpr std::string_view integerSuffixes[] = { "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64" };
			if (isFloat || !contains(integerSuffixes, suffix)) {
				report(ErrorCode::InvalidNumberSuffix, begin,
					"数値リテラルの直後に、接尾辞として使えない '" + std::string(suffix) + "' があります");
				valid = false;
			}
		}
		addToken(isFloat ? LexKind::Float : LexKind::Integer, valid ? TokenKind::Number : TokenKind::Unknown, begin)
			.suffix = suffix;
	}

	/// <summary>文字列リテラルを読む。隣り合うリテラルの連結は構文解析で行う。</summary>
	void scanString()
	{
		const SourcePosition begin = position_;
		const size_t errorCount = errors_.size();
		std::string value;
		bool closed = false;

		advance();
		while (!atEnd() && peek() != '\r' && peek() != '\n') {
			if (peek() == '"') {
				advance();
				closed = true;
				break;
			}
			if (peek() == '\\') {
				scanEscape(value);
				continue;
			}
			const uint32_t characterBegin = position_.offset;
			advance();
			value += text_.substr(characterBegin, position_.offset - characterBegin);
		}

		std::string_view suffix;
		if (closed) {
			const SourcePosition suffixBegin = position_;
			suffix = takeIdentifierPart();
			if (!suffix.empty() && suffix != "u8" && suffix != "u16" && suffix != "u32") {
				report(ErrorCode::InvalidStringSuffix, suffixBegin,
					"文字列リテラルの直後に、接尾辞として使えない '" + std::string(suffix) + "' があります");
			}
		} else {
			report(ErrorCode::UnterminatedString, begin, "文字列リテラルが閉じられていません");
		}

		const bool valid = errors_.size() == errorCount;
		LexToken& token = addToken(LexKind::String, valid ? TokenKind::String : TokenKind::Unknown, begin);
		token.value = std::move(value);
		token.suffix = suffix;
		// 閉じられていない文字列は、後ろの ';' や ')' も取り込んでいる
		if (!closed) {
			token.suppressErrors = true;
			suppressNext_ = true;
		}
	}

	/// <summary>文字リテラルを読む。型の 1 単位で表せるかどうかは、意味解析で調べる。</summary>
	void scanCharacter()
	{
		const SourcePosition begin = position_;
		const size_t errorCount = errors_.size();
		std::string value;
		size_t count = 0;
		bool closed = false;

		advance();
		while (!atEnd() && peek() != '\r' && peek() != '\n') {
			if (peek() == '\'') {
				advance();
				closed = true;
				break;
			}
			++count;
			if (peek() == '\\') {
				// 文字列リテラルと異なり、行継続は使えない
				if (const char next = peek(1); next == '\r' || next == '\n') {
					advance();
					break;
				}
				scanEscape(value);
				continue;
			}
			const uint32_t characterBegin = position_.offset;
			advance();
			value += text_.substr(characterBegin, position_.offset - characterBegin);
		}

		std::string_view suffix;
		if (closed) {
			const SourcePosition suffixBegin = position_;
			suffix = takeIdentifierPart();
			if (!suffix.empty() && suffix != "u8" && suffix != "u16" && suffix != "u32") {
				report(ErrorCode::InvalidStringSuffix, suffixBegin,
					"文字リテラルの直後に、接尾辞として使えない '" + std::string(suffix) + "' があります");
			}
			if (count != 1) {
				report(ErrorCode::InvalidCharacterCount, begin, count == 0 ? "文字リテラルに文字がありません" : "文字リテラルに 2 つ以上の文字があります。文字列は '\"' で囲みます");
			}
		} else {
			report(ErrorCode::UnterminatedCharacter, begin, "文字リテラルが閉じられていません");
		}

		const bool valid = errors_.size() == errorCount;
		LexToken& token = addToken(LexKind::Character, valid ? TokenKind::String : TokenKind::Unknown, begin);
		token.value = std::move(value);
		token.suffix = suffix;
		// 閉じられていない文字リテラルは、後ろの ';' や ')' も取り込んでいる
		if (!closed) {
			token.suppressErrors = true;
			suppressNext_ = true;
		}
	}

	/// <summary>'\' から始まるエスケープシーケンスまたは行継続を読む。</summary>
	void scanEscape(std::string& value)
	{
		const SourcePosition begin = position_;
		advance();
		if (const size_t length = newlineLength(); length != 0) {
			advance(length);
			value += newline_ == StringNewline::CrLf ? "\r\n" : "\n";
			return;
		}
		// 閉じられていない文字列として、呼び出し元で報告する
		if (atEnd() || peek() == '\r') return;

		const char c = peek();
		if (c == 'u') {
			advance();
			scanUnicodeEscape(value, begin);
			return;
		}

		constexpr std::string_view names = "'\"\\0nrt";
		constexpr std::string_view values("'\"\\\0\n\r\t", 7);
		const uint32_t characterBegin = position_.offset;
		advance();
		if (const size_t index = names.find(c); index != std::string_view::npos) {
			value += values[index];
		} else {
			report(ErrorCode::UnknownEscape, begin, "未定義のエスケープシーケンス '\\"
				+ std::string(text_.substr(characterBegin, position_.offset - characterBegin)) + "' があります");
		}
	}

	/// <summary>'\u' の後を読む。</summary>
	void scanUnicodeEscape(std::string& value, const SourcePosition& begin)
	{
		const bool braced = peek() == '{';
		if (braced) advance();

		uint32_t codePoint = 0;
		size_t digits = 0;
		while (hexValue(peek()) >= 0 && (braced || digits < 4)) {
			// 9 桁以上はエラーになるので、値があふれてもよい
			codePoint = (codePoint << 4) | static_cast<uint32_t>(hexValue(peek()));
			++digits;
			advance();
		}

		if (braced) {
			const bool closed = peek() == '}';
			if (closed) advance();
			if (!closed || digits < 1 || digits > 8) {
				report(ErrorCode::InvalidUnicodeEscapeLength, begin, "'\\u{ }' の中には 1〜8 桁の 16 進数が必要です");
				return;
			}
		} else if (digits < 4) {
			report(ErrorCode::ShortUnicodeEscape, begin, "'\\u' の後には 4 桁の 16 進数が必要です");
			return;
		}

		if (codePoint > 0x10FFFF) {
			report(ErrorCode::UnicodeEscapeOutOfRange, begin, "エスケープシーケンスの値が 10FFFF を超えています");
		} else if (codePoint >= 0xD800 && codePoint <= 0xDFFF) {
			report(ErrorCode::SurrogateEscape, begin, "エスケープシーケンスの値がサロゲートの範囲にあります");
		} else {
			appendUtf8(value, codePoint);
		}
	}

	/// <summary>演算子または記号を読む。</summary>
	/// <returns>読めた場合は true。</returns>
	bool scanSymbol()
	{
		const std::string_view rest = text_.substr(position_.offset);
		const auto found = std::find_if(std::begin(symbols), std::end(symbols),
			[&](std::string_view symbol) { return rest.starts_with(symbol); });
		if (found == std::end(symbols)) return false;

		const SourcePosition begin = position_;
		advance(found->size());
		const bool isPunctuation = found->size() == 1 && punctuations.find(found->front()) != std::string_view::npos;
		addToken(LexKind::Symbol, isPunctuation ? TokenKind::Punctuation : TokenKind::Operator, begin);
		return true;
	}

	/// <summary>トークンとして使えない文字を読む。同じ種類の文字が続く場合は 1 件にまとめる。</summary>
	void scanInvalid()
	{
		const SourcePosition begin = position_;
		const bool isAscii = static_cast<uint8_t>(peek()) < 0x80;
		advance();
		while (!isAscii && static_cast<uint8_t>(peek()) >= 0x80) {
			advance();
		}
		report(ErrorCode::InvalidCharacter, begin, "トークンとして使えない文字があります");
		addToken(LexKind::Invalid, TokenKind::Unknown, begin);
	}

	std::string_view text_;
	StringNewline newline_;
	SourceErrors& errors_;
	SourcePosition position_;
	LexResult result_;
	bool afterComment_ = false;
	bool suppressNext_ = false;
};

} // namespace

bool validateUtf8(std::string_view text, SourceErrors& errors)
{
	SourcePosition position;
	if (text.starts_with(utf8Bom)) {
		position.offset = static_cast<uint32_t>(utf8Bom.size());
	}
	while (position.offset < text.size()) {
		const size_t length = utf8SequenceLength(text.substr(position.offset));
		if (length == 0) {
			errors.push_back({ ErrorCode::InvalidUtf8, position, "UTF-8 として正しくないバイト列があります" });
			return false;
		}
		if (text[position.offset] == '\n') {
			++position.line;
			position.column = 1;
		} else {
			++position.column;
		}
		position.offset += static_cast<uint32_t>(length);
	}
	return true;
}

bool isIdentifierShape(std::string_view text)
{
	return !text.empty() && isLetter(text.front()) && std::all_of(text.begin(), text.end(), isIdentifierPart);
}

LexResult tokenize(std::string_view text, StringNewline newline, SourceErrors& errors)
{
	return Lexer(text, newline, errors).run();
}

} // namespace yca
