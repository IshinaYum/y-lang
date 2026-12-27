// ast.h : 構文木（yca の内部だけで使う。公開 API には出さない）
#pragma once
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.h"
#include "types.h"

namespace yca {

/// <summary>
/// ノードの種類。コメントは「text の内容 [子ノードの並び]」を表す。
/// 「?」の付いた子ノードは省略可能で、省略した場合は nullptr が入る（子ノードの番号は変わらない）。
/// </summary>
enum class NodeKind {
	CompilationUnit,     // [宣言...]
	PackageDeclaration,  // パッケージ名
	UsingDeclaration,    // パッケージ名
	ImportDeclaration,   // DLL のパス [ExternFunction...]
	ExternFunction,      // 関数名 [ParameterList, 戻り値の型?]。detail は DLL 内の名前
	Function,            // 関数名 [ParameterList, 戻り値の型?, Block]
	ParameterList,       // [Parameter...]
	Parameter,           // 引数名 [型]
	Type,                // 型名 [型引数?]
	Block,               // [文...]。末尾が式そのもの（ExpressionStatement でない）の場合は、それがブロックの値
	Variable,            // 変数名 [型?, 初期値]
	ExpressionStatement, // [式]。セミコロンで終わる式
	IfStatement,         // [条件式, 本体, else の本体?]
	IfExpression,        // [条件式, 値, else の値?]
	While,               // [条件式, 本体]
	Loop,                // [本体, 後置の条件式?]
	For,                 // [初期化?, 条件式?, 更新式?, 本体]
	Break,
	Continue,
	Return,              // [式?]
	IntegerLiteral,      // 接尾辞を含む文字列
	FloatLiteral,        // 接尾辞を含む文字列
	BoolLiteral,         // true / false
	StringLiteral,       // 内容。detail は接尾辞
	Name,                // 名前
	Parenthesized,       // [式]
	Prefix,              // 演算子 [式]
	Postfix,             // 演算子 [式]
	Binary,              // 演算子 [左, 右]
	Assignment,          // 演算子 [左, 右]
	Call,                // [呼び出す式, 引数...]
	Index,               // [式, 添え字]
	Member,              // メンバー名 [式]
	Cast,                // [型, 式]
	Error,               // 解析できなかった部分
};

/// <summary>関数のアクセス修飾子。</summary>
enum class Access {
	None,
	Public,
	Internal,
};

/// <summary>構文木のノード。Ast が所有する。</summary>
struct Node {
	/// <summary>種類。</summary>
	NodeKind kind = NodeKind::Error;
	/// <summary>開始位置。</summary>
	SourcePosition position;
	/// <summary>名前または演算子の位置。Block の場合は、閉じかっこの位置。</summary>
	SourcePosition namePosition;
	/// <summary>公開するトークンの一覧での、名前の番号。名前が無い場合は UINT32_MAX。</summary>
	uint32_t nameToken = UINT32_MAX;
	/// <summary>名前・演算子・リテラルなど。意味は NodeKind を参照。</summary>
	std::string text;
	/// <summary>追加の文字列。意味は NodeKind を参照。</summary>
	std::string detail;
	/// <summary>関数のアクセス修飾子。</summary>
	Access access = Access::None;
	/// <summary>const の変数または引数かどうか。</summary>
	bool isConst = false;
	/// <summary>意味解析で決めた型。型の無いノードと、意味解析をしていない場合は None。</summary>
	ValueType type = ValueType::None;
	/// <summary>子ノード。</summary>
	std::vector<Node*> children;
};

/// <summary>1 つのソースの構文木。すべてのノードを所有する。</summary>
class Ast {
public:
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
