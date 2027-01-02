// metadata.h : 参照する DLL のメタデータの読み取り（形式は docs/implementation/meta-data.md）
#pragma once
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "ast.h"
#include "yca.h"

namespace yca {

/// <summary>宣言の中で使われている、さらに別の DLL の構造体・列挙・クラス。</summary>
struct ExternalType {
	/// <summary>この型を表す Type のノード。意味解析で型を決める。</summary>
	Node* node = nullptr;
	/// <summary>型を定義している DLL のファイル名。組み込みクラスの場合は空。</summary>
	std::string library;
	/// <summary>型のパッケージ名。</summary>
	std::string package;
	/// <summary>型の名前。</summary>
	std::string name;
	/// <summary>所有者を表す箇所または継承元に使われていて、クラスまたはインタフェースでなければならないかどうか。</summary>
	bool isOwner = false;
	/// <summary>「$」の付かない、配列の要素の型かどうか。</summary>
	bool isElement = false;
	/// <summary>「$」の付いた、配列の要素の型かどうか。</summary>
	bool isOwnedElement = false;
};

/// <summary>参照する DLL を作ったときに使った、さらに別の DLL の ABI ID。</summary>
struct UsedAbi {
	/// <summary>使った DLL のファイル名。</summary>
	std::string library;
	/// <summary>小文字の UUID で表した ABI ID。</summary>
	std::string id;
};

/// <summary>参照する DLL 1 つの宣言。</summary>
struct Reference {
	/// <summary>public な関数・構造体・列挙・クラスの宣言。根は NodeKind::Reference。</summary>
	Ast ast;
	/// <summary>パッケージごとの、internal な定義の名前。参照できないことを報告するために使う。</summary>
	std::map<std::string, std::set<std::string, std::less<>>, std::less<>> internals;
	/// <summary>別の DLL の型を使っている箇所。</summary>
	std::vector<ExternalType> externalTypes;
	/// <summary>この DLL が使う DLL の ABI ID。この DLL 自身の ABI ID は、根の detail にある。</summary>
	std::vector<UsedAbi> usedAbis;
};

/// <summary>DLL のファイル名が同じかどうかを返す。ASCII の大文字と小文字は区別しない。</summary>
bool isSameLibrary(std::string_view left, std::string_view right);

/// <summary>メタデータを検証し、宣言のノードを作る。</summary>
/// <param name="name">DLL のファイル名。</param>
/// <param name="metadata">メタデータのバイト列。</param>
/// <param name="reference">読み取った宣言。成功した場合だけ有効。</param>
/// <returns>Ok、InvalidMetadata、UnsupportedMetadata のどれか。</returns>
Status readMetadata(std::string_view name, std::string_view metadata, Reference& reference);

} // namespace yca
