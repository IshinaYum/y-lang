// metadata.h : EXE / DLL に埋め込む宣言情報（形式は docs/implementation/meta-data.md）
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "yca.h"

namespace yc {

/// <summary>パッケージと関数の宣言情報をバイト列にする。形式の上限を超える場合は FatalError を投げる。</summary>
/// <remarks>結果はソースの順序によらない。</remarks>
/// <param name="sources">ソースごとの構文木の根。意味解析でエラーが無いもの。</param>
std::string createMetadata(const std::vector<const yca::INode*>& sources);

/// <summary>メタデータを YLANG_METADATA という名前の RCDATA として持つ、リソースファイル（.res）の内容を作る。</summary>
std::string createMetadataResource(std::string_view metadata);

} // namespace yc
