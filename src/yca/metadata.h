// metadata.h : 参照する DLL のメタデータの読み取り（形式は docs/implementation/meta-data.md）
#pragma once
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>

#include "ast.h"
#include "yca.h"

namespace yca {

/// <summary>参照する DLL 1 つの宣言。</summary>
struct Reference {
	/// <summary>public な関数の宣言。根は NodeKind::Reference。</summary>
	Ast ast;
	/// <summary>パッケージごとの、internal な関数の名前。参照できないことを報告するために使う。</summary>
	std::map<std::string, std::set<std::string, std::less<>>, std::less<>> internals;
};

/// <summary>メタデータを検証し、宣言のノードを作る。</summary>
/// <param name="name">DLL のファイル名。</param>
/// <param name="metadata">メタデータのバイト列。</param>
/// <param name="reference">読み取った宣言。成功した場合だけ有効。</param>
/// <returns>Ok、InvalidMetadata、UnsupportedMetadata のどれか。</returns>
Status readMetadata(std::string_view name, std::string_view metadata, Reference& reference);

} // namespace yca
