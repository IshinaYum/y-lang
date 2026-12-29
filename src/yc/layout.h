// layout.h : 構造体とオブジェクトのメモリ上の配置
#pragma once
#include <cstdint>
#include <map>
#include <unordered_map>
#include <utility>

#include "yca.h"

namespace yc {

/// <summary>配列の先頭から、要素数までのバイト数。</summary>
constexpr uint64_t arrayLengthOffset = 8;

/// <summary>配列の先頭から、最初の要素までのバイト数。</summary>
constexpr uint64_t arrayHeaderSize = 16;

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

	/// <summary>Class または ReferenceClass の、オブジェクトの配置を返す。大きすぎる場合は FatalError を投げる。</summary>
	TypeLayout ofObject(const yca::INode& declaration);

	/// <summary>インタフェースの表へのポインタの、オブジェクトの先頭からの位置を返す。</summary>
	/// <param name="declaration">Class または ReferenceClass。</param>
	/// <param name="target">declaration またはその基底クラスが実装したインタフェース。</param>
	uint64_t interfaceOffset(const yca::INode& declaration, const yca::INode& target);

	/// <summary>値を保持するインスタンスのプロパティの、オブジェクトの先頭からの位置を返す。</summary>
	/// <param name="declaration">プロパティを持つクラス。プロパティを宣言したクラスの派生クラスでもよい。</param>
	/// <param name="property">Property または ReferenceProperty のノード。</param>
	uint64_t propertyOffset(const yca::INode& declaration, const yca::INode& property);

private:
	/// <summary>使っている構造体の配置が決まっている状態で、構造体 1 つの配置を計算する。</summary>
	TypeLayout calculate(const yca::INode& structure);

	std::unordered_map<const yca::INode*, TypeLayout> structures_; // 構造体と、ソースで定義しているクラスのオブジェクト
	std::unordered_map<const yca::INode*, uint64_t> offsets_;
	std::map<std::pair<const yca::INode*, const yca::INode*>, uint64_t> interfaceOffsets_; // キーは、インタフェースを新しく実装した、ソースのクラスとインタフェース
};

} // namespace yc
