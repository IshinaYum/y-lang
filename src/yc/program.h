// program.h : コード生成の対象になる、コンパイル単位全体の情報
#pragma once
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "yca.h"

namespace yc {

/// <summary>INode::getText の内容を返す。</summary>
std::string_view textOf(const yca::INode& node);

/// <summary>INode::getDetail の内容を返す。</summary>
std::string_view detailOf(const yca::INode& node);

/// <summary>宣言に、指定した修飾（yca::NodeFlag）があるかどうかを返す。</summary>
bool hasFlag(const yca::INode& node, yca::NodeFlag flag);

/// <summary>クラスの宣言かどうかを返す。</summary>
bool isClass(const yca::INode& node);

/// <summary>クラスの継承元のクラスを書いた、型のノードを返す。無い場合は nullptr。</summary>
const yca::INode* baseTypeOf(const yca::INode& declaration);

/// <summary>クラスの継承元のクラスの宣言を返す。無い場合は nullptr。</summary>
const yca::INode* baseClassOf(const yca::INode& declaration);

/// <summary>プロパティの宣言かどうかを返す。</summary>
bool isProperty(const yca::INode& node);

/// <summary>オブジェクトの中に領域を持つプロパティの宣言かどうかを返す。</summary>
bool isStoredProperty(const yca::INode& node);

/// <summary>別のコンパイル単位から参照できることがある、クラスのメンバーのアクセス修飾子かどうかを返す。</summary>
bool isVisibleOutside(yca::Access access);

/// <summary>プリミティブ型の、エイリアスではない名前を返す。それ以外の型の場合は FatalError を投げる。</summary>
std::string_view primitiveTypeName(yca::ValueType type);

/// <summary>構造体・列挙・クラスを定義している場所。</summary>
struct TypeOwner {
	/// <summary>DLL のファイル名。ソースで定義している場合は空。</summary>
	std::string_view library;
	/// <summary>パッケージ名。</summary>
	std::string_view package;
};

/// <summary>1 つの DLL からインポートするものの、DLL 内の名前。値は、関数ではなく変数の場合に true。</summary>
using ImportedNames = std::map<std::string, bool>;

/// <summary>すべてのソースの構文木と、関数のシンボル名。</summary>
class Program {
public:
	/// <summary>関数のシンボル名を決め、インポートする DLL を集める。DLL の指定が扱えない場合は FatalError を投げる。</summary>
	/// <param name="sources">ソースごとの構文木の根。意味解析でエラーが無いもの。</param>
	/// <param name="references">参照する DLL ごとの宣言の根。</param>
	Program(std::vector<const yca::INode*> sources, const std::vector<const yca::INode*>& references);

	/// <summary>ソースごとの構文木の根を返す。</summary>
	const std::vector<const yca::INode*>& sources() const noexcept
	{
		return sources_;
	}

	/// <summary>関数・メソッド・コンストラクタと、値を保持する静的プロパティのシンボル名を返す。</summary>
	/// <remarks>
	/// アクセサ付きプロパティの場合は get、Setter の場合は set の名前を返す。
	/// クラスの場合は、コンストラクタを省略したときに yc が作るコンストラクタの名前を返す。
	/// 継承元として使う、参照する DLL のクラスの場合は、オブジェクトの内容を破棄する関数の名前を返す。
	/// </remarks>
	const std::string& symbolOf(const yca::INode& declaration) const
	{
		return symbols_.at(&declaration);
	}

	/// <summary>式や宣言のノードが表す型の名前を返す。構造体・列挙・クラスの場合は「パッケージ名.型名」。</summary>
	std::string typeNameOf(const yca::INode& node) const;

	/// <summary>構造体・列挙・クラスの宣言の、「パッケージ名.型名」の形の名前を返す。</summary>
	std::string declaredNameOf(const yca::INode& declaration) const;

	/// <summary>クラスを使うことがあるかどうかを返す。</summary>
	bool usesClasses() const noexcept
	{
		return usesClasses_;
	}

	/// <summary>構造体・列挙・クラスの宣言から、定義している場所を返す。</summary>
	const TypeOwner& ownerOf(const yca::INode& type) const
	{
		return typeOwners_.at(&type);
	}

	/// <summary>entrypoint 関数を返す。無い場合は nullptr。</summary>
	const yca::INode* entrypoint() const noexcept
	{
		return entrypoint_;
	}

	/// <summary>インポートする DLL の名前（ASCII の大文字は小文字にしたもの）と、使うものを返す。</summary>
	const std::map<std::string, ImportedNames>& imports() const noexcept
	{
		return imports_;
	}

	/// <summary>別の DLL にある関数のシンボル名を返す。</summary>
	static std::string importSymbol(std::string_view library, std::string_view name);

private:
	/// <summary>import 宣言 1 つの関数を登録する。</summary>
	void addImport(const yca::INode& declaration);

	/// <summary>参照する DLL 1 つの型を登録する。</summary>
	void addReferencedTypes(const yca::INode& reference);

	/// <summary>参照する DLL 1 つの関数とクラスのメンバーを登録する。型をすべて登録した後に呼ぶ。</summary>
	void addReference(const yca::INode& reference);

	/// <summary>クラス 1 つのメンバーのシンボル名を決める。型をすべて登録した後に呼ぶ。</summary>
	/// <param name="library">クラスのある DLL の名前（小文字にしたもの）。ソースで定義している場合は空。</param>
	void addClass(const yca::INode& declaration, const std::string& library);

	std::vector<const yca::INode*> sources_;
	std::unordered_map<const yca::INode*, std::string> symbols_;
	std::unordered_map<const yca::INode*, TypeOwner> typeOwners_;
	std::map<std::string, ImportedNames> imports_;
	const yca::INode* entrypoint_ = nullptr;
	bool usesClasses_ = false;
};

} // namespace yc
