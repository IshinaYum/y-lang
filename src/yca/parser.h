// parser.h : 構文解析
#pragma once
#include "ast.h"
#include "diagnostics.h"
#include "lexer.h"

namespace yca {

/// <summary>入れ子が解析できる深さを超えた場合に投げる例外。yca の外には出さない。</summary>
struct NestingTooDeepError {
};

/// <summary>構文解析を行う。宣言の名前については、tokens.publicTokens の種類と修飾も更新する。</summary>
/// <param name="tokens">字句解析の結果。</param>
/// <param name="errors">エラーの記録先。</param>
/// <returns>構文木。エラーがある場合も、解析できた部分を返す。</returns>
Ast parse(LexResult& tokens, SourceErrors& errors);

} // namespace yca
