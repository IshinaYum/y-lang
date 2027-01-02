// program.h : コード生成の対象になる、コンパイル単位全体の情報
#pragma once
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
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

/// <summary>インタフェースの宣言かどうかを返す。</summary>
bool isInterface(const yca::INode& node);

/// <summary>COM インタフェースの宣言かどうかを返す。通常のインタフェースの場合は false。</summary>
bool isComInterface(const yca::INode& node);

/// <summary>参照する DLL の定義、またはそのメンバーかどうかを返す。</summary>
bool isReferenced(const yca::INode& declaration);

/// <summary>オブジェクトを指す型（クラス・インタフェース・配列・COM インタフェース）かどうかを返す。</summary>
bool isObject(yca::ValueType type);

/// <summary>文字列型かどうかを返す。</summary>
bool isString(yca::ValueType type);

/// <summary>所有権の対象になる型（オブジェクトを指す型と文字列型）かどうかを返す。</summary>
bool isOwnable(yca::ValueType type);

/// <summary>クラスまたはインタフェースの型かどうかを返す。</summary>
bool isClassOrInterface(yca::ValueType type);

/// <summary>配列の要素の型を表すノードを返す。</summary>
/// <param name="node">型が配列のノード。</param>
const yca::INode& elementOf(const yca::INode& node);

/// <summary>クラスの継承元のクラスを書いた、型のノードを返す。無い場合は nullptr。</summary>
const yca::INode* baseTypeOf(const yca::INode& declaration);

/// <summary>クラスの継承元のクラスの宣言を返す。無い場合は nullptr。</summary>
const yca::INode* baseClassOf(const yca::INode& declaration);

/// <summary>宣言に書いたインタフェースと、その継承元のすべてを、重複を除いて返す。基底クラスのものは含まない。</summary>
/// <param name="declaration">クラスまたはインタフェース。</param>
std::vector<const yca::INode*> interfacesOf(const yca::INode& declaration);

/// <summary>クラスが、基底クラスでは実装していない、新しく実装するインタフェースを返す。</summary>
std::vector<const yca::INode*> newInterfacesOf(const yca::INode& declaration);

/// <summary>プロパティの宣言かどうかを返す。</summary>
bool isProperty(const yca::INode& node);

/// <summary>オブジェクトの中に領域を持つプロパティの宣言かどうかを返す。</summary>
bool isStoredProperty(const yca::INode& node);

/// <summary>代入できるプロパティの宣言かどうかを返す。アクセス修飾子は調べない。</summary>
bool isSettable(const yca::INode& property);

/// <summary>別のコンパイル単位から参照できることがある、クラスのメンバーのアクセス修飾子かどうかを返す。</summary>
bool isVisibleOutside(yca::Access access);

/// <summary>プリミティブ型の、エイリアスではない名前を返す。それ以外の型の場合は FatalError を投げる。</summary>
std::string_view primitiveTypeName(yca::ValueType type);

/// <summary>COM インタフェースの IID を、Windows の GUID と同じ配置の 16 バイトで返す。</summary>
/// <param name="declaration">COM インタフェースの宣言。</param>
std::string iidOf(const yca::INode& declaration);

/// <summary>小文字の 8-4-4-4-12 桁の表記の UUID を、Windows の GUID と同じ配置の 16 バイトで返す。</summary>
std::string guidBytes(std::string_view text);

/// <summary>DLL がエクスポートする、ABI ID を表す変数の名前を返す。</summary>
/// <param name="id">小文字の UUID。</param>
std::string abiSymbolOf(std::string_view id);

/// <summary>Windows の構造化例外処理で、関数ごとの処理を選ぶ関数の名前。kernel32.dll にある。</summary>
constexpr const char* exceptionHandlerName = "__C_specific_handler";

/// <summary>組み込みの例外クラス。値は、DLL の間で同じクラスかどうかを判定する識別子なので、変えてはならない。</summary>
enum class BuiltinException : uint32_t {
	Exception = 1,
	Argument = 2,
	IndexOutOfRange = 3,
	DivideByZero = 4,
	Overflow = 5,
	OutOfMemory = 6,
	Io = 7,     // system.io.IoException（標準ライブラリ）
	Format = 8, // system.text.FormatException（標準ライブラリ）
};

/// <summary>クラスまたはインタフェースのメンバーを使う関数の種類。</summary>
enum class MemberFunction {
	Method, // メソッドまたはクラスの関数
	Getter, // プロパティの get
	Setter, // プロパティの set
};

/// <summary>実行時に呼び出し先が決まるメンバーの、関数のある場所。</summary>
struct Dispatch {
	/// <summary>表へのポインタを持つクラス。インタフェースのメンバーの場合は nullptr。</summary>
	const yca::INode* owner = nullptr;
	/// <summary>表の種類になるインタフェース。</summary>
	const yca::INode* target = nullptr;
	/// <summary>表の中での番号。プロパティの場合は get の番号で、次の番号が set。</summary>
	uint32_t index = 0;
};

/// <summary>インタフェースの表に入れる関数。</summary>
struct TableFunction {
	/// <summary>実装。プロパティに set が無い場合は nullptr。</summary>
	const yca::INode* member = nullptr;
	/// <summary>関数の種類。</summary>
	MemberFunction kind = MemberFunction::Method;
	/// <summary>シンボル名。</summary>
	std::string symbol;
	/// <summary>別の DLL にあるかどうか。</summary>
	bool isImported = false;
};

/// <summary>基底クラスから継承したメンバーによる、インタフェースの実装。</summary>
struct InheritedImplementation {
	/// <summary>基底クラスのメンバー。</summary>
	const yca::INode* member = nullptr;
	/// <summary>プロパティの set を、インタフェースが要求しているかどうか。</summary>
	bool hasSetter = false;
};

/// <summary>構造体・列挙・クラス・インタフェースを定義している場所。</summary>
struct TypeOwner {
	/// <summary>DLL のファイル名。ソースで定義している場合は空。</summary>
	std::string_view library;
	/// <summary>パッケージ名。</summary>
	std::string_view package;
};

/// <summary>1 つの DLL からインポートするものの、DLL 内の名前。値は、関数ではなく変数の場合に true。</summary>
using ImportedNames = std::map<std::string, bool>;

/// <summary>参照する DLL の ABI ID。</summary>
struct ReferencedAbi {
	/// <summary>DLL のファイル名。</summary>
	std::string library;
	/// <summary>小文字の UUID で表した ABI ID。</summary>
	std::string id;
};

/// <summary>すべてのソースの構文木と、関数のシンボル名。</summary>
class Program {
public:
	/// <summary>関数のシンボル名を決め、インポートする DLL を集める。DLL の指定が扱えない場合は FatalError を投げる。</summary>
	/// <param name="sources">ソースごとの構文木の根。意味解析でエラーが無いもの。</param>
	/// <param name="references">参照する DLL ごとの宣言の根。</param>
	/// <param name="hasSpecifiedReferences">利用者が指定した DLL があるかどうか。自動参照した y-std.dll だけの場合は false。</param>
	/// <param name="builtin">組み込みの例外クラスの構文木の根。</param>
	/// <param name="libraries">標準ライブラリのソースごとの構文木の根。</param>
	Program(std::vector<const yca::INode*> sources, const std::vector<const yca::INode*>& references, bool hasSpecifiedReferences, const yca::INode& builtin, std::vector<const yca::INode*> libraries);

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

	/// <summary>式や宣言のノードが表す型の名前を返す。構造体・列挙・クラス・インタフェースの場合は「パッケージ名.型名」、配列の場合は「array&lt;const 要素の型の名前&gt;」の形。null を許す型の場合は、後ろに「?」を付ける。</summary>
	std::string typeNameOf(const yca::INode& node) const;

	/// <summary>式や宣言のノードが表す型の、一番外側の「?」を除いた名前を返す。それ以外は typeNameOf と同じ。</summary>
	std::string nonNullTypeNameOf(const yca::INode& node) const;

	/// <summary>構造体・列挙・クラス・インタフェースの宣言の、「パッケージ名.型名」の形の名前を返す。</summary>
	std::string declaredNameOf(const yca::INode& declaration) const;

	/// <summary>クラスまたはインタフェースが宣言したメンバーから、その宣言を返す。</summary>
	const yca::INode& memberOwnerOf(const yca::INode& member) const
	{
		return *memberOwners_.at(&member);
	}

	/// <summary>メンバーの呼び出し先が実行時に決まる場合に、関数のある場所を返す。決まらない場合は空。</summary>
	/// <param name="member">クラスまたはインタフェースの、メソッドまたはプロパティ。</param>
	std::optional<Dispatch> dispatchOf(const yca::INode& member) const;

	/// <summary>COM メソッドの、vtable の中での番号を返す。COM メソッドではない場合は空。</summary>
	/// <param name="member">クラスまたはインタフェースの、メソッドまたはプロパティ。</param>
	std::optional<uint32_t> comSlotOf(const yca::INode& member) const;

	/// <summary>クラスのメンバーが、インタフェースを実装したものかどうかを返す。</summary>
	bool isImplementation(const yca::INode& member) const
	{
		return implementations_.contains(&member);
	}

	/// <summary>クラスが使う、インタフェースの表の関数を、番号の順に返す。</summary>
	/// <param name="declaration">クラス。</param>
	/// <param name="target">クラスまたは基底クラスが実装したインタフェース。</param>
	std::vector<TableFunction> tableOf(const yca::INode& declaration, const yca::INode& target) const;

	/// <summary>クラスが新しく実装するインタフェースのうち、基底クラスから継承したメンバーで実装するものを返す。</summary>
	std::vector<InheritedImplementation> inheritedImplementationsOf(const yca::INode& declaration) const;

	/// <summary>クラスのメンバーを使う関数のシンボル名を返す。</summary>
	/// <param name="owner">関数を持つクラス。</param>
	/// <param name="member">メンバー。</param>
	/// <param name="kind">関数の種類。</param>
	std::string functionNameOf(const yca::INode& owner, const yca::INode& member, MemberFunction kind) const;

	/// <summary>例外が発生するか、別の DLL から伝わることがあるかどうかを返す。false の場合は、オブジェクトも配列も使わない。</summary>
	bool usesExceptions() const noexcept
	{
		return usesExceptions_;
	}

	/// <summary>組み込みの例外クラスの構文木の根を返す。</summary>
	const yca::INode& builtin() const noexcept
	{
		return builtin_;
	}

	/// <summary>標準ライブラリのソースごとの構文木の根を返す。</summary>
	const std::vector<const yca::INode*>& libraries() const noexcept
	{
		return libraries_;
	}

	/// <summary>標準ライブラリの宣言を、利用者のソースから直接または間接に使うかどうかを返す。使わないものは出力しない。</summary>
	/// <param name="declaration">関数、クラスの関数、静的プロパティ、例外クラスの宣言。</param>
	bool usesLibrary(const yca::INode& declaration) const
	{
		return usedLibrary_.contains(&declaration);
	}

	/// <summary>標準ライブラリのクラスかどうかを返す。</summary>
	bool isLibraryClass(const yca::INode& declaration) const
	{
		return libraryDeclarations_.contains(&declaration);
	}

	/// <summary>組み込みの例外クラスの宣言を返す。</summary>
	const yca::INode& builtinClassOf(BuiltinException kind) const
	{
		return *builtinClasses_.at(static_cast<size_t>(kind) - 1);
	}

	/// <summary>組み込みの例外クラスの識別子を返す。それ以外のクラスの場合は 0。</summary>
	uint32_t builtinIdentifierOf(const yca::INode& declaration) const;

	/// <summary>別の DLL のクラスの、型の情報のシンボル名を返す。</summary>
	std::string importedTypeSymbolOf(const yca::INode& declaration) const;

	/// <summary>配列を使うかどうかを返す。</summary>
	bool usesArrays() const noexcept
	{
		return usesArrays_;
	}

	/// <summary>構造体・列挙・クラス・インタフェースの宣言から、定義している場所を返す。</summary>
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

	/// <summary>参照する DLL のうち、ABI ID のあるものを返す。キーは imports と同じ。</summary>
	const std::map<std::string, ReferencedAbi>& abis() const noexcept
	{
		return abis_;
	}

	/// <summary>別の DLL にある関数のシンボル名を返す。</summary>
	static std::string importSymbol(std::string_view library, std::string_view name);

private:
	/// <summary>標準ライブラリのソース 1 つの宣言を登録する。</summary>
	/// <param name="classes">クラスの追加先。</param>
	void addLibrary(const yca::INode& source, std::vector<const yca::INode*>& classes);

	/// <summary>標準ライブラリの宣言を使うことを記録する。</summary>
	/// <returns>初めて使う場合に、続けて調べるノード。無い場合は nullptr。</returns>
	const yca::INode* useLibrary(const yca::INode& declaration);

	/// <summary>配列と例外と標準ライブラリ、参照する DLL を使うかどうかを調べ、catch に書いた別の DLL のクラスの、型の情報をインポートする。</summary>
	void scanSources();

	/// <summary>別の DLL のクラスの、型の情報をインポートする。</summary>
	void importTypeOf(const yca::INode& declaration);

	/// <summary>シンボル名に使う、引数の型の名前を返す。</summary>
	std::string symbolTypeNameOf(const yca::INode& parameter) const;

	/// <summary>import 宣言 1 つの関数を登録する。</summary>
	void addImport(const yca::INode& declaration);

	/// <summary>参照する DLL 1 つの型を登録する。</summary>
	void addReferencedTypes(const yca::INode& reference);

	/// <summary>参照する DLL 1 つの関数とクラスのメンバーを登録する。型をすべて登録した後に呼ぶ。</summary>
	void addReference(const yca::INode& reference);

	/// <summary>クラス 1 つのメンバーのシンボル名を決める。型をすべて登録した後に呼ぶ。</summary>
	/// <param name="library">クラスのある DLL の名前（小文字にしたもの）。ソースで定義している場合は空。</param>
	void addClass(const yca::INode& declaration, const std::string& library);

	/// <summary>インタフェース 1 つのメンバーの、表の中での番号を決める。</summary>
	void addInterface(const yca::INode& declaration);

	/// <summary>COM インタフェース 1 つのメソッドの、vtable の中での番号を決める。</summary>
	void addComInterface(const yca::INode& declaration);

	/// <summary>クラス 1 つのメンバーを、名前から探せるようにする。</summary>
	void addMembers(const yca::INode& declaration);

	/// <summary>クラスまたはインタフェースが宣言したメンバーを、名前で探す。コンストラクタとデストラクタは除く。無い場合は nullptr。</summary>
	const yca::INode* findDeclared(const yca::INode& declaration, std::string_view name) const;

	/// <summary>クラスのメンバーを、基底クラスも含めて名前で探す。無い場合は nullptr。</summary>
	/// <param name="declaration">最初に探すクラス。nullptr でもよい。</param>
	const yca::INode* findMember(const yca::INode* declaration, std::string_view name) const;

	std::vector<const yca::INode*> sources_;
	std::unordered_map<const yca::INode*, std::string> symbols_;
	std::unordered_map<const yca::INode*, TypeOwner> typeOwners_;
	std::unordered_map<const yca::INode*, const yca::INode*> memberOwners_;
	std::unordered_map<const yca::INode*, std::unordered_map<std::string_view, const yca::INode*>> members_; // クラスとインタフェースの、名前の付いたメンバー
	std::unordered_map<const yca::INode*, uint32_t> tableIndexes_; // インタフェースのメンバーの、表の中での番号。COM メソッドの場合は、vtable の中での番号
	std::unordered_set<const yca::INode*> implementations_; // インタフェースを実装した、クラスのメンバー
	std::map<std::string, ImportedNames> imports_;
	std::map<std::string, ReferencedAbi> abis_;
	const yca::INode* entrypoint_ = nullptr;
	const yca::INode& builtin_;
	std::vector<const yca::INode*> libraries_;
	std::unordered_set<const yca::INode*> libraryDeclarations_; // 標準ライブラリの関数・外部関数・クラスと、クラスのメンバー
	std::unordered_set<const yca::INode*> usedLibrary_; // libraryDeclarations_ のうち、使うもの
	std::unordered_map<const yca::INode*, std::pair<std::string, std::string>> libraryImports_; // 標準ライブラリの外部関数の、DLL の名前と DLL 内の名前
	std::vector<const yca::INode*> builtinClasses_; // BuiltinException の値の順
	bool usesExceptions_ = false;
	bool usesReferences_ = false; // 参照する DLL の定義を使うかどうか
	bool usesArrays_ = false;
};

} // namespace yc
