// ast.h : 構文木。外からは INode を通して読む
#pragma once
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.h"
#include "types.h"
#include "yca.h"

namespace yca {

/// <summary>構文木のノード。Ast が所有する。</summary>
struct Node final : INode {
	/// <summary>種類。</summary>
	NodeKind kind = NodeKind::Error;
	/// <summary>開始位置。</summary>
	SourcePosition position;
	/// <summary>名前または演算子の位置。Block の場合は、閉じかっこの位置。</summary>
	SourcePosition namePosition;
	/// <summary>追加の文字列の位置。COM インタフェースの IID だけに使う。</summary>
	SourcePosition detailPosition;
	/// <summary>公開するトークンの一覧での、名前の番号。名前が無い場合は UINT32_MAX。</summary>
	uint32_t nameToken = UINT32_MAX;
	/// <summary>名前・演算子・リテラルなど。意味は NodeKind を参照。</summary>
	std::string text;
	/// <summary>追加の文字列。意味は NodeKind を参照。</summary>
	std::string detail;
	/// <summary>関数・型・クラスのメンバーのアクセス修飾子。</summary>
	Access access = Access::None;
	/// <summary>宣言の修飾（NodeFlag の組み合わせ）。</summary>
	uint32_t flags = NodeFlagNone;
	/// <summary>const の変数または引数かどうか。</summary>
	bool isConst = false;
	/// <summary>意味解析で決めた型。型の無いノードと、意味解析をしていない場合は None。</summary>
	Type type;
	/// <summary>暗黙変換した後の型。変換しない場合は None。</summary>
	Type convertedType;
	/// <summary>名前が指す宣言。</summary>
	const Node* declaration = nullptr;
	/// <summary>整数リテラルまたは列挙のメンバーの値。</summary>
	uint64_t integerValue = 0;
	/// <summary>浮動小数リテラルの値。</summary>
	double floatValue = 0;
	/// <summary>子ノード。</summary>
	std::vector<Node*> children;

	/// <summary>指定した修飾があるかどうかを返す。</summary>
	bool has(NodeFlag flag) const noexcept
	{
		return (flags & flag) != 0;
	}

	/// <summary>INode::getKind の実装。</summary>
	NodeKind getKind() const noexcept override;
	/// <summary>INode::getType の実装。</summary>
	ValueType getType() const noexcept override;
	/// <summary>INode::getConvertedType の実装。</summary>
	ValueType getConvertedType() const noexcept override;
	/// <summary>INode::getLocation の実装。</summary>
	Location getLocation() const noexcept override;
	/// <summary>INode::getAccess の実装。</summary>
	Access getAccess() const noexcept override;
	/// <summary>INode::isConstant の実装。</summary>
	bool isConstant() const noexcept override;
	/// <summary>INode::getText の実装。</summary>
	const char* getText(uint32_t* length) const noexcept override;
	/// <summary>INode::getDetail の実装。</summary>
	const char* getDetail(uint32_t* length) const noexcept override;
	/// <summary>INode::getIntegerValue の実装。</summary>
	uint64_t getIntegerValue() const noexcept override;
	/// <summary>INode::getFloatValue の実装。</summary>
	double getFloatValue() const noexcept override;
	/// <summary>INode::getDeclaration の実装。</summary>
	const INode* getDeclaration() const noexcept override;
	/// <summary>INode::getChildCount の実装。</summary>
	uint32_t getChildCount() const noexcept override;
	/// <summary>INode::getChild の実装。</summary>
	const INode* getChild(uint32_t index) const noexcept override;
	/// <summary>INode::getEndLocation の実装。</summary>
	Location getEndLocation() const noexcept override;
	/// <summary>INode::getTypeDeclaration の実装。</summary>
	const INode* getTypeDeclaration() const noexcept override;
	/// <summary>INode::getFlags の実装。</summary>
	uint32_t getFlags() const noexcept override;
	/// <summary>INode::getConvertedTypeDeclaration の実装。</summary>
	const INode* getConvertedTypeDeclaration() const noexcept override;
};

/// <summary>1 つのソース、または参照する DLL 1 つの構文木。すべてのノードを所有する。</summary>
class Ast {
public:
	/// <summary>空の構文木を作る。</summary>
	Ast() = default;
	/// <summary>移動する。ノードのアドレスは変わらない。</summary>
	Ast(Ast&&) = default;
	/// <summary>移動する。ノードのアドレスは変わらない。</summary>
	Ast& operator=(Ast&&) = default;

	// コピーすると、root がコピー元のノードを指してしまう
	Ast(const Ast&) = delete;
	Ast& operator=(const Ast&) = delete;

	/// <summary>ノードを作る。</summary>
	Node* create(NodeKind kind, const SourcePosition& position, std::string_view text = {}, std::initializer_list<Node*> children = {});

	/// <summary>文字列にする。</summary>
	std::string dump() const;

	/// <summary>根のノード。解析していない場合は nullptr。</summary>
	Node* root = nullptr;

private:
	std::deque<Node> nodes_;
};

} // namespace yca
