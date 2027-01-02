// metadata.h : EXE / DLL に埋め込む宣言情報（形式は docs/implementation/meta-data.md）
#pragma once
#include <set>
#include <string>
#include <string_view>

#include "program.h"

namespace yc {

/// <summary>パッケージ・構造体・列挙・関数の宣言情報をバイト列にする。形式の上限を超える場合は FatalError を投げる。</summary>
/// <remarks>結果はソースの順序によらない。</remarks>
/// <param name="program">コンパイル単位全体の情報。</param>
/// <param name="abiId">作る DLL の ABI ID。小文字の UUID。無い場合は空。</param>
/// <param name="usedAbis">使う DLL のうち、ABI ID のあるものの名前（Program::abis のキー）。</param>
std::string createMetadata(const Program& program, std::string_view abiId, std::set<std::string> usedAbis);

/// <summary>メタデータを YLANG_METADATA という名前の RCDATA として持つ、リソースファイル（.res）の内容を作る。</summary>
std::string createMetadataResource(std::string_view metadata);

} // namespace yc
