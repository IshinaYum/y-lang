// lexer.h : 字句解析
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.h"
#include "yca.h"

namespace yca {

/// <summary>構文解析で使うトークンの大分類。</summary>
enum class LexKind {
	EndOfFile,
	Invalid,       // 字句エラーの文字（エラーは報告済み）
	Identifier,
	Keyword,       // 型を表すものを含む
	Integer,
	Float,
	String,
	Character,
	Symbol,        // 演算子と記号
};

/// <summary>構文解析で使うトークン。コメントは含まない。</summary>
struct LexToken {
	/// <summary>大分類。</summary>
	LexKind kind = LexKind::EndOfFile;
	/// <summary>ソース内の文字列。寿命はソースと同じ。</summary>
	std::string_view text;
	/// <summary>開始位置。</summary>
	SourcePosition begin;
	/// <summary>終了位置（最後の文字の次）。</summary>
	SourcePosition end;
	/// <summary>公開するトークンの一覧での番号。EndOfFile の場合は無効。</summary>
	uint32_t publicIndex = 0;
	/// <summary>型を表すキーワードかどうか。</summary>
	bool isPrimitiveType = false;
	/// <summary>直前のトークンとの間にコメントがあるかどうか。</summary>
	bool afterComment = false;
	/// <summary>字句エラーの影響を受けているため、ここでの構文エラーを報告しない。</summary>
	bool suppressErrors = false;
	/// <summary>文字列リテラルと文字リテラルの内容（エスケープ処理後の UTF-8）。</summary>
	std::string value;
	/// <summary>文字列リテラルと文字リテラルの接尾辞。</summary>
	std::string_view suffix;

	/// <summary>指定した記号またはキーワードかどうかを返す。</summary>
	bool is(std::string_view expected) const
	{
		return (kind == LexKind::Symbol || kind == LexKind::Keyword) && text == expected;
	}
};

/// <summary>字句解析の結果。</summary>
struct LexResult {
	/// <summary>構文解析で使うトークン。最後は必ず EndOfFile。</summary>
	std::vector<LexToken> tokens;
	/// <summary>公開するトークン（コメントを含む）。</summary>
	std::vector<Token> publicTokens;
};

/// <summary>UTF-8 として正しいかを検査する。正しくない場合は最初の 1 か所を報告する。</summary>
/// <returns>正しい場合は true。</returns>
bool validateUtf8(std::string_view text, SourceErrors& errors);

/// <summary>識別子として使える文字だけでできているかどうかを返す。キーワードかどうかは調べない。</summary>
bool isIdentifierShape(std::string_view text);

/// <summary>字句解析を行う。text は UTF-8 として正しいこと。</summary>
LexResult tokenize(std::string_view text, StringNewline newline, SourceErrors& errors);

} // namespace yca
