// program.h : コード生成の対象になる、コンパイル単位全体の情報
#pragma once
#include <map>
#include <set>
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

/// <summary>構造体または列挙を定義している場所。</summary>
struct TypeOwner {
	/// <summary>DLL のファイル名。ソースで定義している場合は空。</summary>
	std::string_view library;
	/// <summary>パッケージ名。</summary>
	std::string_view package;
};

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

	/// <summary>Function・ExternFunction・ReferenceFunction のシンボル名を返す。</summary>
	const std::string& symbolOf(const yca::INode& function) const
	{
		return symbols_.at(&function);
	}

	/// <summary>構造体または列挙の宣言から、定義している場所を返す。</summary>
	const TypeOwner& ownerOf(const yca::INode& type) const
	{
		return typeOwners_.at(&type);
	}

	/// <summary>entrypoint 関数を返す。無い場合は nullptr。</summary>
	const yca::INode* entrypoint() const noexcept
	{
		return entrypoint_;
	}

	/// <summary>インポートする DLL の名前（ASCII の大文字は小文字にしたもの）と、使う関数の DLL 内の名前を返す。</summary>
	const std::map<std::string, std::set<std::string>>& imports() const noexcept
	{
		return imports_;
	}

	/// <summary>別の DLL にある関数のシンボル名を返す。</summary>
	static std::string importSymbol(std::string_view library, std::string_view name);

private:
	/// <summary>import 宣言 1 つの関数を登録する。</summary>
	void addImport(const yca::INode& declaration);

	/// <summary>参照する DLL 1 つの定義を登録する。</summary>
	void addReference(const yca::INode& reference);

	std::vector<const yca::INode*> sources_;
	std::unordered_map<const yca::INode*, std::string> symbols_;
	std::unordered_map<const yca::INode*, TypeOwner> typeOwners_;
	std::map<std::string, std::set<std::string>> imports_;
	const yca::INode* entrypoint_ = nullptr;
};

} // namespace yc
