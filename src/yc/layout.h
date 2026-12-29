// layout.h : 構造体のメモリ上の配置
#pragma once
#include <cstdint>
#include <unordered_map>

#include "yca.h"

namespace yc {

/// <summary>型のサイズとアラインメント（バイト数）。</summary>
struct TypeLayout {
	/// <summary>サイズ。</summary>
	uint64_t size = 0;
	/// <summary>アラインメント。</summary>
	uint64_t alignment = 1;
};

/// <summary>構造体の配置の計算。Windows x64 の C 言語の構造体と同じ配置にする。</summary>
/// <remarks>継承元は、先頭のフィールドとして埋め込んだ場合と同じ配置にする。</remarks>
class Layouts {
public:
	/// <summary>式・変数・型のノードが表す型の配置を返す。大きすぎる場合は FatalError を投げる。</summary>
	TypeLayout of(const yca::INode& node);

	/// <summary>フィールドの、構造体の先頭からの位置を返す。</summary>
	/// <param name="structure">フィールドを持つ構造体の宣言。継承した構造体でもよい。</param>
	/// <param name="field">Field のノード。</param>
	uint64_t offsetOf(const yca::INode& structure, const yca::INode& field);

	/// <summary>Struct または ReferenceStruct の配置を返す。</summary>
	const TypeLayout& ofStructure(const yca::INode& structure);

private:
	/// <summary>使っている構造体の配置が決まっている状態で、構造体 1 つの配置を計算する。</summary>
	TypeLayout calculate(const yca::INode& structure);

	std::unordered_map<const yca::INode*, TypeLayout> structures_;
	std::unordered_map<const yca::INode*, uint64_t> offsets_;
};

} // namespace yc
