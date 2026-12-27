// semantic.h : 意味解析
#pragma once
#include <vector>

#include "ast.h"
#include "diagnostics.h"
#include "metadata.h"
#include "yca.h"

namespace yca {

/// <summary>意味解析の対象になるソース 1 つ。</summary>
struct SemanticSource {
	/// <summary>構文木。式の型を書き込む。</summary>
	Ast& ast;
	/// <summary>公開するトークン。使用箇所の種類を書き込む。</summary>
	std::vector<Token>& tokens;
	/// <summary>エラーと警告の記録先。</summary>
	SourceErrors& errors;
};

/// <summary>コンパイル単位全体の意味解析を行う。入れ子が深すぎる場合は NestingTooDeepError を投げる。</summary>
void analyzeSemantics(std::vector<SemanticSource>& sources, const std::vector<Reference>& references, const Options& options);

} // namespace yca
