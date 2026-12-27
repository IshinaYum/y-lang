// yca.h : yca.dll の公開 API
//
// 文字列はすべて UTF-8 で、ポインタと長さ（バイト数）の組で受け渡す。終端の '\0' には頼らない。
// 設計は docs/implementation/yca-api.md を参照。
#pragma once
#include <cstdint>

#ifdef YCA_EXPORTS
#define YCA_API __declspec(dllexport)
#else
#define YCA_API __declspec(dllimport)
#endif

/// <summary>公開 API のバージョン。ycaCreateAnalyzer に渡す。</summary>
#define YCA_API_VERSION 1u

namespace yca {

/// <summary>呼び出しの結果。ソースコードの誤りは Status ではなく Diagnostic で伝える。</summary>
enum class Status : int32_t {
	Ok = 0,                 // 成功
	InvalidArgument = 1,    // 引数が正しくない
	UnsupportedVersion = 2, // 対応していない API バージョン
	InvalidState = 3,       // 呼び出しの順序が正しくない
	OutOfMemory = 4,        // メモリ不足
	NestingTooDeep = 5,     // ソースコードの入れ子が、解析できる深さを超えている
	InternalError = 6,      // 内部エラー
};

/// <summary>int がどの型のエイリアスになるか（--int-type）。</summary>
enum class IntType : uint32_t {
	Int32 = 0,
	Int64 = 1,
};

/// <summary>char がどの型のエイリアスになるか（--char-type）。</summary>
enum class CharType : uint32_t {
	Char16 = 0,
	Char8 = 1,
	Char32 = 2,
};

/// <summary>string がどの型のエイリアスになるか（--string-type）。</summary>
enum class StringType : uint32_t {
	String16 = 0,
	String8 = 1,
	String32 = 2,
};

/// <summary>文字列リテラルの行継続で文字列に含める改行（--string-newline）。</summary>
enum class StringNewline : uint32_t {
	Lf = 0,
	CrLf = 1,
};

/// <summary>解析の指定。メンバーの追加は末尾だけに行う。</summary>
struct Options {
	/// <summary>この構造体のサイズ。</summary>
	uint32_t size = sizeof(Options);
	/// <summary>int のエイリアス先。</summary>
	IntType intType = IntType::Int32;
	/// <summary>char のエイリアス先。</summary>
	CharType charType = CharType::Char16;
	/// <summary>string のエイリアス先。</summary>
	StringType stringType = StringType::String16;
	/// <summary>文字列リテラルに含める改行。</summary>
	StringNewline stringNewline = StringNewline::Lf;
	/// <summary>0 以外の場合、字句エラーや構文エラーがあっても意味解析を続ける。意味エラーは報告しない。</summary>
	uint32_t continueOnSyntaxError = 0;
	/// <summary>0 以外の場合、entrypoint 関数がないことをエラーにする（--target=exe）。</summary>
	uint32_t requireEntrypoint = 0;
};

/// <summary>診断の種類。</summary>
enum class Severity : uint32_t {
	Error = 0,
	Warning = 1,
};

/// <summary>診断 1 件。</summary>
struct Diagnostic {
	/// <summary>ソースの番号（addSource を呼んだ順。0 から）。</summary>
	uint32_t sourceIndex;
	/// <summary>診断コード（docs/specs/errors.md の code）。</summary>
	uint32_t code;
	/// <summary>種類。</summary>
	Severity severity;
	/// <summary>行（1 から）。</summary>
	uint32_t line;
	/// <summary>列（1 から。Unicode コードポイント数）。</summary>
	uint32_t column;
	/// <summary>メッセージの長さ（バイト数）。</summary>
	uint32_t messageLength;
	/// <summary>メッセージ。</summary>
	const char* message;
};

/// <summary>トークンの種類。値を追加することがあるので、未知の値は Identifier と同じように扱うこと。</summary>
enum class TokenKind : uint32_t {
	Unknown = 0,
	Comment = 1,
	Keyword = 2,
	PrimitiveType = 3,
	Number = 4,
	String = 5,
	Operator = 6,
	Punctuation = 7,
	Identifier = 8,
	Package = 9,
	Class = 10,
	Struct = 11,
	Interface = 12,
	Enum = 13,
	Function = 14,
	Method = 15,
	Property = 16,
	Variable = 17,
	Parameter = 18,
};

/// <summary>トークンの修飾。ビットを組み合わせて使う。</summary>
enum TokenModifier : uint32_t {
	TokenModifierNone = 0,
	TokenModifierDeclaration = 1,
	TokenModifierReadonly = 2,
	TokenModifierStatic = 4,
};

/// <summary>トークン 1 件。配列で返すため、メンバーを追加しない。</summary>
struct Token {
	/// <summary>ソースの先頭からの位置（UTF-8 のバイト数。BOM を含む）。</summary>
	uint32_t offset;
	/// <summary>長さ（UTF-8 のバイト数）。</summary>
	uint32_t length;
	/// <summary>種類。</summary>
	TokenKind kind;
	/// <summary>修飾（TokenModifier の組み合わせ）。</summary>
	uint32_t modifiers;
};

/// <summary>解析がどこまで終わったか。</summary>
enum class AnalysisStage : uint32_t {
	Syntax = 0,   // 構文解析まで
	Semantic = 1, // 意味解析まで（字句エラーと構文エラーがない場合だけ）
};

/// <summary>解析結果。IAnalyzer が所有し、IAnalyzer::release() まで有効。</summary>
class IResult {
public:
	/// <summary>診断の一覧を取得する。ソースの番号、位置の順に並ぶ。</summary>
	virtual Status getDiagnostics(const Diagnostic** diagnostics, uint32_t* count) const noexcept = 0;

	/// <summary>ソースのトークンの一覧を取得する。</summary>
	virtual Status getTokens(uint32_t sourceIndex, const Token** tokens, uint32_t* count) const noexcept = 0;

	/// <summary>ソースの構文木を文字列にしたものを取得する。形式の互換性は保証しない。</summary>
	virtual Status getAstDump(uint32_t sourceIndex, const char** text, uint64_t* length) const noexcept = 0;

	/// <summary>解析がどこまで終わったかを返す。</summary>
	virtual AnalysisStage getCompletedStage() const noexcept = 0;

protected:
	~IResult() = default;
};

/// <summary>1 つのコンパイル単位の解析。複数のスレッドから同時に使わないこと。</summary>
class IAnalyzer {
public:
	/// <summary>自身と、解析結果をすべて解放する。</summary>
	virtual void release() noexcept = 0;

	/// <summary>ソースを追加する。文字列は yca がコピーする。analyze の後は呼び出せない。</summary>
	virtual Status addSource(const char* name, uint32_t nameLength, const char* text, uint32_t textLength) noexcept = 0;

	/// <summary>解析する。1 つの IAnalyzer につき 1 回だけ呼び出せる。</summary>
	virtual Status analyze(const IResult** result) noexcept = 0;

protected:
	~IAnalyzer() = default;
};

} // namespace yca

/// <summary>IAnalyzer を作る。</summary>
/// <param name="apiVersion">YCA_API_VERSION を渡す。</param>
/// <param name="options">解析の指定。</param>
/// <param name="analyzer">作成した IAnalyzer。使い終わったら release() を呼ぶ。</param>
extern "C" YCA_API yca::Status ycaCreateAnalyzer(uint32_t apiVersion, const yca::Options* options, yca::IAnalyzer** analyzer) noexcept;
