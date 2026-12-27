// diagnostics.h : 診断コードと、解析中の診断の記録
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace yca {

/// <summary>診断コード。値は docs/specs/errors.md で決めている。</summary>
enum class ErrorCode : uint32_t {
	InvalidCharacter = 0x00010001,
	UnterminatedComment = 0x00010002,
	InvalidNumberSuffix = 0x00010003,
	MissingExponentDigits = 0x00010004,
	InvalidStringSuffix = 0x00010005,
	UnknownEscape = 0x00010006,
	ShortUnicodeEscape = 0x00010007,
	InvalidUnicodeEscapeLength = 0x00010008,
	SurrogateEscape = 0x00010009,
	UnicodeEscapeOutOfRange = 0x0001000a,
	UnterminatedString = 0x0001000b,
	InvalidUtf8 = 0x0001000c,

	MissingToken = 0x00020001,
	UnexpectedToken = 0x00020002,
	MissingIdentifier = 0x00020003,
	MissingType = 0x00020004,
	MissingExpression = 0x00020005,
	KeywordAsName = 0x00020006,
	KeywordInPackageName = 0x00020007,
	MissingPackage = 0x00020008,
	DuplicatePackage = 0x00020009,
	PackageNotFirst = 0x0002000a,
	UsingAfterDefinition = 0x0002000b,
	MissingAccessModifier = 0x0002000c,
	InvalidAccessModifier = 0x0002000d,
	MissingInitializer = 0x0002000e,
	NumberStartsWithDot = 0x0002000f,
	StringSuffixMismatch = 0x00020010,
	LoopBodyNotBlock = 0x00020011,
};

/// <summary>ソース内の位置。</summary>
struct SourcePosition {
	/// <summary>先頭からのバイト数（BOM を含む）。</summary>
	uint32_t offset = 0;
	/// <summary>行（1 から）。</summary>
	uint32_t line = 1;
	/// <summary>列（1 から。コードポイント数）。</summary>
	uint32_t column = 1;
};

/// <summary>1 つのソースで見つかったエラー 1 件。</summary>
struct SourceError {
	/// <summary>診断コード。</summary>
	ErrorCode code;
	/// <summary>位置。</summary>
	SourcePosition position;
	/// <summary>メッセージ（UTF-8）。</summary>
	std::string message;
};

/// <summary>1 つのソースで見つかったエラーの一覧。</summary>
using SourceErrors = std::vector<SourceError>;

} // namespace yca
