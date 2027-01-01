// semantic.cpp : 意味解析
//
// 1 段階目ですべてのソースから宣言を集め、2 段階目で宣言の中の型を決め、3 段階目で関数の本体を調べる。
#include "pch.h"
#include "semantic.h"

#include <algorithm>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "builtin.h"
#include "types.h"

namespace yca {
namespace {

// 式と文の再帰の深さの上限。a()()() のような式は構文解析の上限にかからないため、ここでも調べる
constexpr int maxDepth = 512;

constexpr std::string_view entrypointName = "entrypoint";

// 参照する DLL どうしの宣言が合っていないために使えない場合に、必要な DLL のファイル名の代わりに使う
constexpr std::string_view unknownLibrary = "?";

/// <summary>整数リテラルを基数と接尾辞に分けて解釈する。</summary>
std::from_chars_result parseInteger(std::string_view text, uint64_t& value)
{
	size_t suffix = text.size();
	for (size_t i = 0; i < text.size(); ++i) {
		if (text[i] == 'i' || text[i] == 'u') {
			suffix = i;
			break;
		}
	}
	const char* begin = text.data();
	int base = 10;
	if (text.starts_with("0x")) {
		begin += 2;
		base = 16;
	} else if (text.starts_with("0b")) {
		begin += 2;
		base = 2;
	}
	return std::from_chars(begin, text.data() + suffix, value, base);
}

/// <summary>関数・構造体・列挙・クラス・インタフェース・COM インタフェース・関数ポインタ型の定義。外部関数、クラスのメソッド・関数・コンストラクタと、参照する DLL の定義を含む。</summary>
struct Definition {
	/// <summary>構文木のノード。</summary>
	Node* node = nullptr;
	/// <summary>宣言のあるソースの番号。参照する DLL の定義の場合は使わない。</summary>
	size_t sourceIndex = 0;
	/// <summary>関数または関数ポインタ型の、引数の型。</summary>
	std::vector<Type> parameters;
	/// <summary>関数または関数ポインタ型の、戻り値の型。値を返さない場合は None。</summary>
	Type returnType;
	/// <summary>使うために必要なのに、参照していない DLL のファイル名。無い場合は空。</summary>
	std::string_view missingLibrary;
};

/// <summary>クラスまたはインタフェースのメンバー。</summary>
struct ClassInfo {
	/// <summary>プロパティ・メソッド・関数。同じ名前がある場合は、最初の宣言だけを入れる。</summary>
	std::unordered_map<std::string_view, const Node*> members;
	/// <summary>コンストラクタ。省略している場合は空。</summary>
	std::vector<const Definition*> constructors;
};

/// <summary>パッケージの中の定義。同じ名前がある場合は、最初の宣言だけを入れる。</summary>
using Package = std::unordered_map<std::string_view, const Definition*>;

/// <summary>参照する DLL の public な定義。</summary>
struct ReferencedDefinition {
	/// <summary>宣言。複数の DLL にある場合は、最初の DLL のもの。</summary>
	const Definition* definition = nullptr;
	/// <summary>宣言のある DLL のファイル名。</summary>
	std::string_view library;
	/// <summary>同じパッケージの同じ名前の定義が、複数の DLL にあるかどうか。</summary>
	bool isAmbiguous = false;
};

/// <summary>名前から探した定義。</summary>
struct DefinitionMatch {
	/// <summary>見つかった定義。無い場合は nullptr。</summary>
	const Definition* definition = nullptr;
	/// <summary>候補が複数あり、どれを指すか決められないかどうか。</summary>
	bool isAmbiguous = false;
};

/// <summary>変数または引数。</summary>
struct Local {
	/// <summary>宣言のノード。</summary>
	const Node* declaration = nullptr;
	/// <summary>型。</summary>
	Type type = ValueType::Unknown;
	/// <summary>const かどうか。</summary>
	bool isConst = false;
	/// <summary>引数かどうか。</summary>
	bool isParameter = false;
	/// <summary>宣言した有効範囲の番号。関数の引数の場合は 0。</summary>
	size_t scope = 0;
};

/// <summary>変数の有効範囲。</summary>
struct Scope {
	/// <summary>宣言済みの変数と引数。</summary>
	std::unordered_map<std::string_view, Local> locals;
	/// <summary>この範囲で宣言される変数（まだ宣言されていないものを含む）。</summary>
	std::unordered_set<std::string_view> all;
};

/// <summary>名前が指すもの。どれにも当たらない場合は、エラーを報告済み。</summary>
struct Resolved {
	/// <summary>変数または引数。</summary>
	const Local* local = nullptr;
	/// <summary>関数・構造体・列挙・クラスと、クラスのメソッド・関数。</summary>
	const Definition* definition = nullptr;
	/// <summary>フィールド・プロパティ・列挙のメンバーの型。それ以外は None。</summary>
	Type memberType;
	/// <summary>文字列の substring かどうか。呼び出す場合だけ使える。</summary>
	bool isSubstring = false;
};

/// <summary>調べている本体の種類。使える名前が変わる。</summary>
enum class BodyKind {
	Function,          // クラスの外の関数
	ClassFunction,     // クラスの関数
	Method,            // メソッドと、インスタンスのプロパティのアクセサ
	Constructor,
	Destructor,
	StaticAccessor,    // 静的プロパティのアクセサ
	Initializer,       // プロパティの初期値
	StaticInitializer, // 静的プロパティの初期値
	BaseInitializer,   // base(...) の引数
};

/// <summary>今は使えない変数またはプロパティの情報。</summary>
struct Unusable {
	/// <summary>所有権を移した位置。初期化していないプロパティの場合は使わない。</summary>
	SourcePosition position;
	/// <summary>変数を宣言した有効範囲の番号。プロパティの場合は 0。</summary>
	size_t scope = 0;
};

/// <summary>プログラムのある位置で、使えない変数とプロパティと、null でないことを確認した変数。</summary>
/// <remarks>所有権を移した変数・プロパティと、コンストラクタで初期化していないプロパティを、同じ方法で扱う。</remarks>
struct FlowState {
	/// <summary>この位置に到達することがあるかどうか。</summary>
	bool isReachable = true;
	/// <summary>使えないものの宣言と、その情報。</summary>
	std::map<const Node*, Unusable> items;
	/// <summary>null でないことを確認した変数と引数の宣言と、宣言した有効範囲の番号。</summary>
	std::map<const Node*, size_t> confirmed = {};
};

/// <summary>条件が成り立つ場合と、成り立たない場合の状態。</summary>
struct Branches {
	/// <summary>成り立つ場合。</summary>
	FlowState whenTrue;
	/// <summary>成り立たない場合。</summary>
	FlowState whenFalse;
};

/// <summary>関数の中で代入または交換をしている変数の名前と、出てくる順番。</summary>
struct Assignments {
	/// <summary>名前ごとの、関数の中での順番。小さい順に並べる。</summary>
	std::unordered_map<std::string_view, std::vector<size_t>> names;
	/// <summary>繰り返しの文・Try・Catch・Finally ごとの、その中にある順番の範囲。終わりの値は範囲に含まない。Try の場合は、try ブロックの範囲。</summary>
	std::unordered_map<const Node*, std::pair<size_t, size_t>> ranges;
};

/// <summary>2 つの経路が合わさった後の状態を返す。どちらかで使えないものは、使えない。null でないことは、両方で確認したものだけを残す。</summary>
FlowState join(FlowState left, FlowState right)
{
	if (!left.isReachable) return right;
	if (!right.isReachable) return left;
	left.items.merge(right.items);
	std::erase_if(left.confirmed, [&](const auto& item) { return !right.confirmed.contains(item.first); });
	return left;
}

/// <summary>調べている途中の繰り返し。</summary>
struct Loop {
	/// <summary>この繰り返しを終了する break があるかどうか。</summary>
	bool hasBreak = false;
	/// <summary>繰り返しの本体の、有効範囲の番号。</summary>
	size_t scope = 0;
	/// <summary>break で抜けた後の状態。</summary>
	FlowState breakState{ false, {} };
	/// <summary>continue で進んだ後の状態。</summary>
	FlowState continueState{ false, {} };
};

/// <summary>調べている途中の、finally のある try 文。外に出る経路の状態を、finally を調べ終わるまで保留する。</summary>
struct PendingExits {
	/// <summary>try 文を囲む繰り返しの数。</summary>
	size_t loopDepth = 0;
	/// <summary>外側の繰り返しへの break の状態。</summary>
	FlowState breakState{ false, {} };
	/// <summary>外側の繰り返しへの continue の状態。</summary>
	FlowState continueState{ false, {} };
	/// <summary>return の状態。コンストラクタの場合だけ使う。</summary>
	FlowState returnState{ false, {} };
};

/// <summary>オブジェクトを受け取る側。</summary>
enum class Receiver {
	OwnerVariable,    // 所有権を持つ変数・プロパティ
	OwnerArgument,    // 所有権を要求する引数
	OwnerReturn,      // 所有権付きの戻り値
	BorrowerVariable, // 所有権を持たない変数
	BorrowerReturn,   // 所有権を渡さない戻り値
	Use,              // 所有権を持たない引数や、メンバーの参照など、式の中だけで使うもの
	None,             // 受け取らない
};

/// <summary>代入や ++・-- の対象。</summary>
struct Target {
	/// <summary>型。誤りがある場合は Unknown。</summary>
	Type type = ValueType::Unknown;
	/// <summary>対象の全体を表す、変数またはプロパティの宣言。構造体のフィールドと配列の要素の場合は nullptr。</summary>
	const Node* declaration = nullptr;
	/// <summary>対象の式の先頭にある、変数または自分のプロパティの宣言。無い場合は nullptr。</summary>
	const Node* root = nullptr;
};

/// <summary>文やブロックがどのように終わるか。</summary>
enum class FlowKind {
	None,     // 値を返さずに次へ進む
	Value,    // 値を返す
	Break,    // break で終わる
	Continue, // continue で終わる
	Return,   // return で終わる
	Endless,  // break の無い loop か、すべての経路が途中で抜ける try で終わる
	Throw,    // throw で終わる
};

/// <summary>文やブロックの結果。</summary>
struct Flow {
	/// <summary>終わり方。</summary>
	FlowKind kind = FlowKind::None;
	/// <summary>Value の場合の型。</summary>
	Type type = ValueType::None;
	/// <summary>if で、すべての分岐が同じ種類の文で終わる場合の種類。それ以外は None。</summary>
	FlowKind uniformExit = FlowKind::None;
};

/// <summary>break・continue・return・throw で終わるかどうかを返す。</summary>
bool isExit(FlowKind kind)
{
	return kind == FlowKind::Break || kind == FlowKind::Continue || kind == FlowKind::Return || kind == FlowKind::Throw;
}

/// <summary>次の文に進まずに終わるかどうかを返す。</summary>
bool endsPath(FlowKind kind)
{
	return isExit(kind) || kind == FlowKind::Endless;
}

/// <summary>右側の式を評価しないことがある演算子かどうかを返す。</summary>
bool isShortCircuit(std::string_view op)
{
	return op == "&&" || op == "||";
}

/// <summary>if 文または if 式かどうかを返す。</summary>
bool isIf(const Node& node)
{
	return node.kind == NodeKind::IfStatement || node.kind == NodeKind::IfExpression;
}

/// <summary>関数・メソッドの定義かどうかを返す。</summary>
bool isFunction(const Definition& definition)
{
	return declaredType(*definition.node) == ValueType::None;
}

/// <summary>プロパティの宣言かどうかを返す。</summary>
bool isProperty(const Node& node)
{
	return node.kind == NodeKind::Property || node.kind == NodeKind::InterfaceProperty || node.kind == NodeKind::ReferenceProperty;
}

/// <summary>クラスのメンバーが、インスタンスに属するかどうかを返す。</summary>
bool isInstanceMember(const Node& member)
{
	return member.kind != NodeKind::ClassFunction && !member.has(NodeFlagStatic);
}

/// <summary>クラスのメンバーで、インタフェースのメンバーを実装できるか、または基底クラスの実装を置き換えられるかどうかを調べる。</summary>
/// <param name="member">クラスのメンバー。</param>
/// <param name="required">インタフェースのメンバー、または基底クラスのメンバー。</param>
/// <param name="isOverride">基底クラスの実装を置き換えるかどうか。</param>
/// <returns>合わないことを表すエラー。合う場合と、宣言の誤りのために分からない場合は空。</returns>
std::optional<ErrorCode> mismatchOf(const Node& member, const Node& required, bool isOverride)
{
	if (member.access == Access::None) return std::nullopt; // アクセス修飾子が無いことは報告済み
	const auto isSameType = [](const Node* left, const Node* right) {
		if (!left || !right) return left == right;
		return left->type == right->type || left->type == ValueType::Unknown || right->type == ValueType::Unknown;
	};
	const bool isSameOwner = member.has(NodeFlagOwner) == required.has(NodeFlagOwner);
	if (isProperty(required)) {
		const bool isMatched = isProperty(member) && !member.has(NodeFlagStatic) && member.access == required.access
			&& isSameType(member.children[0], required.children[0]) && (isSameOwner || !isOverride);
		if (!isMatched) return ErrorCode::InterfacePropertyMismatch;
		const Access setter = setterAccessOf(required);
		// インタフェースを通した代入では、所有権のない文字列を渡せてしまう
		if (setter != Access::None && isString(member.children[0]->type) && !isSameOwner) return ErrorCode::InterfacePropertyMismatch;
		if (setter == Access::None || setterAccessOf(member) == setter) return std::nullopt;
		return setterAccessOf(member) == Access::None ? ErrorCode::InterfacePropertyMismatch : ErrorCode::InterfaceSetterAccess;
	}
	if (isProperty(member) || !isInstanceMember(member) || !isSameOwner || !isSameType(member.children[1], required.children[1])) return ErrorCode::InterfaceMethodMismatch;
	const std::vector<Node*>& parameters = member.children[0]->children;
	const std::vector<Node*>& others = required.children[0]->children;
	const bool isMatched = std::equal(parameters.begin(), parameters.end(), others.begin(), others.end(), [&](const Node* left, const Node* right) {
		return left->has(NodeFlagOwner) == right->has(NodeFlagOwner) && isSameType(left->children[0], right->children[0]);
	});
	if (!isMatched) return ErrorCode::InterfaceMethodMismatch;
	return member.access == required.access ? std::nullopt : std::optional(ErrorCode::InterfaceMethodAccess);
}

/// <summary>継承元に、誤りのために決まらない型があるかどうかを返す。基底クラスの継承元も調べる。</summary>
bool hasUnknownBase(const Node& declaration)
{
	for (const Node* current = &declaration; current; current = baseClassOf(*current)) {
		const Node* const bases = current->children[0];
		if (bases && std::any_of(bases->children.begin(), bases->children.end(), [](const Node* type) { return type->type == ValueType::Unknown; })) return true;
	}
	return false;
}

/// <summary>メンバーを参照できる範囲を、ビットの組み合わせで返す。</summary>
/// <remarks>syntax.md の「7.1 参照できる範囲」の表の 1 行を、左の列を上位のビットにして表す。</remarks>
uint32_t accessRange(Access access)
{
	switch (access) {
	case Access::None: break;
	case Access::Public: return 0b11111111;
	case Access::Publicted: return 0b11111110;
	case Access::Internal: return 0b11111000;
	case Access::Protected: return 0b11110110;
	case Access::Intected: return 0b11110000;
	case Access::Instance: return 0b10100100;
	case Access::Inside: return 0b10100000;
	case Access::Private: return 0b11000000;
	case Access::Owner: return 0b10000000;
	}
	return 0;
}

/// <summary>型の宣言の使用箇所に付ける、トークンの種類を返す。</summary>
TokenKind typeTokenKind(const Node& declaration)
{
	return isStruct(declaration) ? TokenKind::Struct : isEnum(declaration) ? TokenKind::Enum : isInterface(declaration) || isComInterface(declaration) ? TokenKind::Interface : TokenKind::Class;
}

/// <summary>DLL の名前が同じかどうかを返す。ASCII の大文字と小文字は区別しない。</summary>
bool isSameLibrary(std::string_view left, std::string_view right)
{
	const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
	return std::equal(left.begin(), left.end(), right.begin(), right.end(), [&](char a, char b) { return lower(a) == lower(b); });
}

/// <summary>参照する DLL のクラスのプロパティとインタフェースの表が、継承元のオブジェクトの後ろにあるかどうかを返す。</summary>
/// <remarks>継承元のある DLL だけを作り直した場合は、重なることがある。</remarks>
bool isLaidOutAfter(const Node& declaration, const Node& base)
{
	const uint64_t size = base.kind == NodeKind::Class ? builtinObjectSize : base.integerValue;
	const std::vector<Node*>& types = declaration.children[0]->children;
	const bool areTablesAfter = std::all_of(types.begin(), types.end(), [&](const Node* type) {
		return type->type.kind != ValueType::Interface || type->integerValue >= size;
	});
	return areTablesAfter && declaration.integerValue >= size && std::all_of(declaration.children.begin() + 1, declaration.children.end(), [&](const Node* member) {
		return !isProperty(*member) || member->has(NodeFlagAccessor) || member->has(NodeFlagStatic) || member->integerValue >= size;
	});
}

/// <summary>クラスが自分で宣言したメンバーを名前で探す。無い場合は nullptr。</summary>
const Node* findDeclared(const Node& declaration, std::string_view name)
{
	const auto found = std::find_if(declaration.children.begin() + 1, declaration.children.end(), [&](const Node* member) {
		return member->text == name && member->kind != NodeKind::ReferenceConstructor;
	});
	return found == declaration.children.end() ? nullptr : *found;
}

/// <summary>参照する DLL のクラスの、インタフェースの実装とオーバーライドが、継承元の宣言に合っているかどうかを返す。</summary>
/// <remarks>継承元のある DLL だけを作り直した場合は、合わないことがある。</remarks>
bool isImplementedCorrectly(const Node& declaration)
{
	const Node* const base = baseClassOf(declaration);
	const std::vector<const Node*> interfaces = newInterfacesOf(declaration);
	std::unordered_set<const Node*> listed;
	size_t count = 0;
	for (const Node* type : declaration.children[0]->children) {
		if (type->type.kind != ValueType::Interface) continue;
		listed.insert(type->type.declaration);
		++count;
	}
	// 表の位置が、新しく実装するインタフェースの 1 つずつに決まっていること
	if (listed.size() != count || interfaces.size() != count) return false;
	for (const Node* item : interfaces) {
		if (!listed.contains(item)) return false;
		for (size_t i = 1; i < item->children.size(); ++i) {
			const Node& required = *item->children[i];
			const Node* member = nullptr;
			for (const Node* current = &declaration; current && !member; current = baseClassOf(*current)) member = findDeclared(*current, required.text);
			if (!member || mismatchOf(*member, required, false)) return false;
		}
	}
	for (size_t i = 1; i < declaration.children.size(); ++i) {
		const Node& member = *declaration.children[i];
		if (!member.has(NodeFlagOverride)) continue;
		const Node* replaced = nullptr;
		const Node* owner = nullptr;
		for (const Node* current = base; current && !replaced; current = baseClassOf(*current)) {
			replaced = findDeclared(*current, member.text);
			owner = current;
		}
		if (!replaced || !isImplementation(*replaced, *owner) || mismatchOf(member, *replaced, true)) return false;
	}
	return true;
}

/// <summary>式を囲むかっこを外す。</summary>
Node& withoutParentheses(Node& node)
{
	Node* inner = &node;
	while (inner->kind == NodeKind::Parenthesized) {
		inner = inner->children[0];
	}
	return *inner;
}

/// <summary>メッセージに書く型の名前を返す。</summary>
std::string quoted(Type type)
{
	return "'" + typeName(type) + "'";
}

/// <summary>メッセージに書く、クラスまたはインタフェースの種類と名前を返す。</summary>
std::string quotedObject(Type type)
{
	return (type.kind == ValueType::Interface ? "インタフェース " : type.kind == ValueType::ComInterface ? "COM インタフェース " : type.kind == ValueType::Array ? "配列 " : "クラス ") + quoted(type);
}

/// <summary>IID の表記を調べ、小文字にして返す。8-4-4-4-12 桁の 16 進数ではない場合は空。</summary>
std::optional<std::string> normalizeIid(std::string_view text)
{
	constexpr std::string_view shape = "00000000-0000-0000-0000-000000000000";
	if (text.size() != shape.size()) return std::nullopt;
	std::string result(text);
	for (size_t i = 0; i < shape.size(); ++i) {
		char& c = result[i];
		if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
		const bool isDigit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
		if (shape[i] == '-' ? c != '-' : !isDigit) return std::nullopt;
	}
	return result;
}

/// <summary>意味解析器。</summary>
class Analyzer {
public:
	/// <summary>解析の対象を指定して作る。</summary>
	Analyzer(std::vector<SemanticSource>& sources, const std::vector<Reference>& references, const Options& options)
		: sources_(sources), references_(references), options_(options)
	{
	}

	/// <summary>解析する。</summary>
	void run()
	{
		// 同じ名前の定義を、利用者のソースの誤りとして報告するために、組み込みクラスと標準ライブラリを先に登録する
		visiblePackages_.resize(sources_.size());
		sourceIndex_ = sources_.size() - 1;
		collectDeclarations();
		exception_ = packages_.at(builtinPackage).at(exceptionClassName)->node;
		const auto isBuiltin = [](const SemanticSource& source) { return source.isBuiltin; };
		const auto userCount = static_cast<size_t>(std::find_if(sources_.begin(), sources_.end(), isBuiltin) - sources_.begin());
		for (sourceIndex_ = userCount; sourceIndex_ + 1 < sources_.size(); ++sourceIndex_) {
			collectDeclarations();
		}
		collectReferences();
		for (sourceIndex_ = 0; sourceIndex_ < userCount; ++sourceIndex_) {
			collectDeclarations();
		}
		resolveEnums();
		resolveStructures();
		resolveBaseClasses();
		checkInterfaceIdentifiers();
		for (Definition& definition : definitions_) {
			if (definition.node->kind == NodeKind::ComInterface) resolveComInterface(definition);
			if (definition.node->kind == NodeKind::Class || definition.node->kind == NodeKind::Interface) resolveClass(definition);
			if (definition.node->kind == NodeKind::Function || definition.node->kind == NodeKind::ExternFunction || definition.node->kind == NodeKind::FunctionPointer) {
				resolveSignature(definition, definition.node->access == Access::Public);
			}
		}
		for (const Definition& definition : definitions_) {
			if (definition.node->kind == NodeKind::Class) checkImplementations(definition);
		}
		checkEntrypoints();
		for (const Definition& definition : definitions_) {
			if (definition.node->kind == NodeKind::Function) {
				checkFunction(definition, *definition.node->children[2], definition.node->children[0]->children, BodyKind::Function);
			} else if (definition.node->kind == NodeKind::Class) {
				checkClass(definition);
			}
		}
	}

private:
	// ---- 共通の処理 ----

	/// <summary>再帰の深さを数える。</summary>
	class DepthGuard {
	public:
		/// <summary>深さを 1 増やす。上限を超えた場合は例外を投げる。</summary>
		explicit DepthGuard(int& depth) : depth_(depth)
		{
			if (depth_ >= maxDepth) throw NestingTooDeepError{};
			++depth_;
		}

		/// <summary>深さを元に戻す。</summary>
		~DepthGuard()
		{
			--depth_;
		}

		DepthGuard(const DepthGuard&) = delete;
		DepthGuard& operator=(const DepthGuard&) = delete;

	private:
		int& depth_;
	};

	/// <summary>現在のソースのエラーまたは警告を記録する。</summary>
	void report(ErrorCode code, const SourcePosition& position, std::string message)
	{
		sources_[sourceIndex_].errors.push_back({ code, position, std::move(message) });
	}

	/// <summary>名前のトークンに種類を付ける。</summary>
	void classify(const Node& node, TokenKind kind, uint32_t modifiers = TokenModifierNone)
	{
		std::vector<Token>& tokens = sources_[sourceIndex_].tokens;
		if (node.nameToken >= tokens.size() || tokens[node.nameToken].kind != TokenKind::Identifier) return;
		tokens[node.nameToken].kind = kind;
		tokens[node.nameToken].modifiers = modifiers;
	}

	// ---- 宣言 ----

	/// <summary>参照する DLL の宣言を集める。</summary>
	void collectReferences()
	{
		missingTypes_ = resolveExternalTypes();
		for (const Reference& reference : references_) {
			for (const Node* package : reference.ast.root->children) {
				auto& definitions = referencedPackages_[package->text];
				for (Node* node : package->children) {
					Definition& definition = definitions_.emplace_back();
					definition.node = node;
					definition.missingLibrary = missingLibraryOf(*node);
					if (isFunction(definition) || isFunctionPointer(*node)) readSignature(definition);
					if (isFunctionPointer(*node)) {
						functionPointers_.emplace(node, &definition);
						if (!isCallableSignature(definition)) definition.missingLibrary = unknownLibrary;
					}
					if (isClass(*node) || isInterface(*node) || isComInterface(*node)) collectReferencedMembers(*node);
					const auto [existing, inserted] = definitions.emplace(node->text, ReferencedDefinition{ &definition, reference.ast.root->text });
					if (!inserted) existing->second.isAmbiguous = true;
				}
			}
		}
	}

	/// <summary>参照する DLL の関数ポインタ型の引数と戻り値が、関数ポインタ型に使える型かどうかを返す。別の DLL の型は、作り直されて種類が変わることがある。</summary>
	static bool isCallableSignature(const Definition& pointer)
	{
		return std::none_of(pointer.parameters.begin(), pointer.parameters.end(), [](Type type) { return isObject(type); })
			&& !isObject(pointer.returnType) && !isNonNullableFunctionPointer(pointer.returnType);
	}

	/// <summary>使うために必要なのに、参照していない DLL のファイル名を返す。無い場合は空。</summary>
	/// <param name="node">参照する DLL の、型の宣言または型のノード。</param>
	std::string_view missingLibraryOf(const Node& node) const
	{
		const auto missing = missingTypes_.find(&usedDeclarationOf(node));
		return missing == missingTypes_.end() ? std::string_view() : missing->second;
	}

	/// <summary>型のノードが使う型の宣言を返す。配列の場合は、要素の型の宣言を返す。宣言の無い型の場合は、型を書いたノードを返す。</summary>
	/// <param name="node">型のノード。型の宣言の場合は、そのまま返す。</param>
	static const Node& usedDeclarationOf(const Node& node)
	{
		const Node& type = node.type.kind == ValueType::Array ? elementOf(node.type) : node;
		return type.type.declaration ? *type.type.declaration : type;
	}

	/// <summary>参照する DLL の関数・メソッド・コンストラクタの、引数と戻り値の型を設定する。</summary>
	void readSignature(Definition& function)
	{
		Node& node = *function.node;
		const auto addType = [&](const Node& type) {
			if (const std::string_view missing = missingLibraryOf(type); !missing.empty()) function.missingLibrary = missing;
		};
		for (Node* parameter : node.children[0]->children) {
			parameter->type = parameter->children[0]->type;
			function.parameters.push_back(parameter->type);
			addType(*parameter->children[0]);
		}
		if (node.kind != NodeKind::ReferenceConstructor && node.children[1]) {
			function.returnType = node.children[1]->type;
			addType(*node.children[1]);
		}
	}

	/// <summary>参照する DLL のクラスまたはインタフェースのメンバーを集める。</summary>
	void collectReferencedMembers(const Node& node)
	{
		ClassInfo& info = classes_[&node];
		for (size_t i = 1; i < node.children.size(); ++i) {
			Node& member = *node.children[i];
			memberClasses_.emplace(&member, &node);
			if (member.kind == NodeKind::ReferenceProperty) {
				member.type = member.children[0]->type;
				if (member.children[3]) member.children[3]->children[0]->type = member.type;
				info.members.emplace(member.text, &member);
				continue;
			}
			Definition& definition = memberDefinitions_.emplace_back();
			definition.node = &member;
			readSignature(definition);
			if (member.kind == NodeKind::ReferenceConstructor) {
				info.constructors.push_back(&definition);
			} else {
				info.members.emplace(member.text, &member);
				methods_.emplace(&member, &definition);
			}
		}
	}

	/// <summary>参照する DLL の宣言が使う、別の DLL の型を決める。</summary>
	/// <returns>決められなかった型のノードと、それを含む構造体・継承するクラスとインタフェースの宣言。値は、必要な DLL のファイル名。</returns>
	std::unordered_map<const Node*, std::string_view> resolveExternalTypes()
	{
		std::unordered_map<const Node*, std::string_view> missing;
		std::vector<const Node*> structures;
		std::vector<const Node*> classes;
		std::vector<const Node*> interfaces;
		for (const Reference& reference : references_) {
			for (const ExternalType& external : reference.externalTypes) {
				external.node->type = findExternalType(external);
				const bool isNullable = external.node->has(NodeFlagNullable);
				if (isNullable && !canBeNullable(external.node->type)) external.node->type = ValueType::Unknown;
				external.node->type.isNullable = isNullable && external.node->type != ValueType::Unknown;
				if (external.isOwner ? !isObject(external.node->type) : external.isElement && (isObject(external.node->type) || isNonNullableFunctionPointer(external.node->type))) external.node->type = ValueType::Unknown;
				// 配列の要素には使えない、COM インタフェースに変わったもの
				if (external.isOwnedElement && external.node->type.kind == ValueType::ComInterface) external.node->type = ValueType::Unknown;
				if (external.node->type == ValueType::Unknown) missing.emplace(external.node, external.library);
			}
			for (const Node* package : reference.ast.root->children) {
				std::copy_if(package->children.begin(), package->children.end(), std::back_inserter(structures), [](const Node* node) { return isStruct(*node); });
				std::copy_if(package->children.begin(), package->children.end(), std::back_inserter(classes), [](const Node* node) { return isClass(*node); });
				std::copy_if(package->children.begin(), package->children.end(), std::back_inserter(interfaces), [](const Node* node) { return isInterface(*node); });
			}
		}
		// 別々に作り直した DLL の間では、循環や、構造体ではない継承元があり得る。使えないものとして扱う
		const auto removeCycle = [&](const Node&, Node& type) {
			type.type = ValueType::Unknown;
			missing.emplace(&type, unknownLibrary);
		};
		// 継承元の種類が、メタデータを作ったときと違うもの。クラスの継承元のうち、位置が 0 のものは基底クラス
		const auto removeOtherKinds = [&](const std::vector<const Node*>& declarations) {
			for (const Node* declaration : declarations) {
				if (!declaration->children[0]) continue;
				for (Node* type : declaration->children[0]->children) {
					const ValueType expected = isClass(*declaration) && type->integerValue == 0 ? ValueType::Class : ValueType::Interface;
					if (type->type.kind != expected && type->type != ValueType::Unknown) removeCycle(*declaration, *type);
				}
			}
		};
		removeOtherKinds(classes);
		removeOtherKinds(interfaces);
		structures = orderStructures(structures, removeCycle);
		for (const Node* structure : structures) {
			if (const Node* const base = structure->children[0]; base && base->type.kind == ValueType::Enum) missing.emplace(structure, unknownLibrary);
			for (Node* child : structure->children) {
				if (!child) continue;
				const Node& type = child->kind == NodeKind::Field ? *child->children[0] : *child;
				child->type = type.type;
				if (isObject(type.type) || isNonNullableFunctionPointer(type.type)) missing.emplace(structure, unknownLibrary);
				const auto found = missing.find(&usedDeclarationOf(type));
				if (found != missing.end()) missing.emplace(structure, std::string_view(found->second));
			}
		}
		const auto findMissing = [&](const Node* type) {
			return type ? missing.find(&usedDeclarationOf(*type)) : missing.end();
		};
		for (const Node* declaration : orderInterfaces(interfaces, removeCycle)) {
			// メンバーの型が分からないインタフェースは、実装が合っているかどうかを調べられない
			const auto add = [&](const Node* type) {
				if (const auto found = findMissing(type); found != missing.end()) missing.emplace(declaration, std::string_view(found->second));
			};
			if (declaration->children[0]) std::for_each(declaration->children[0]->children.begin(), declaration->children[0]->children.end(), add);
			for (size_t i = 1; i < declaration->children.size(); ++i) {
				const Node& member = *declaration->children[i];
				if (isProperty(member)) {
					add(member.children[0]);
					continue;
				}
				for (const Node* parameter : member.children[0]->children) add(parameter->children[0]);
				add(member.children[1]);
			}
		}
		for (const Node* declaration : orderClasses(classes, removeCycle)) {
			if (!declaration->children[0]) continue;
			for (const Node* type : declaration->children[0]->children) {
				if (const auto found = findMissing(type); found != missing.end()) missing.emplace(declaration, std::string_view(found->second));
			}
			if (missing.contains(declaration)) continue;
			const Node* const base = baseClassOf(*declaration);
			if ((base && !isLaidOutAfter(*declaration, *base)) || !isImplementedCorrectly(*declaration)) missing.emplace(declaration, unknownLibrary);
		}
		return missing;
	}

	/// <summary>別の DLL の型を、参照する DLL または組み込みクラスから探す。無い場合は Unknown を返す。</summary>
	Type findExternalType(const ExternalType& external) const
	{
		// 利用者のソースは、まだ登録していない
		if (external.library.empty()) return Type(ValueType::Class, *packages_.at(external.package).at(external.name)->node);
		for (const Reference& reference : references_) {
			if (!isSameLibrary(reference.ast.root->text, external.library)) continue;
			for (const Node* package : reference.ast.root->children) {
				if (package->text != external.package) continue;
				for (const Node* node : package->children) {
					if (node->text != external.name) continue;
					if (const Type type = declaredType(*node); type != ValueType::None) return type;
				}
			}
		}
		return ValueType::Unknown;
	}

	/// <summary>現在のソースの宣言を集める。</summary>
	void collectDeclarations()
	{
		Node& root = *sources_[sourceIndex_].ast.root;
		std::string_view packageName;
		std::vector<std::string_view> visible;
		for (const Node* child : root.children) {
			if (child->kind == NodeKind::PackageDeclaration && packageName.empty()) packageName = child->text;
		}
		visible.push_back(packageName);
		for (const Node* child : root.children) {
			// 存在しないパッケージの扱いは未確定なので、エラーにしない
			if (child->kind == NodeKind::UsingDeclaration
				&& std::find(visible.begin(), visible.end(), child->text) == visible.end()) {
				visible.push_back(child->text);
			}
		}
		visiblePackages_[sourceIndex_] = std::move(visible);

		Package& package = packages_[packageName];
		for (Node* child : root.children) {
			if (child->kind == NodeKind::Function || child->kind == NodeKind::Struct || child->kind == NodeKind::Enum || child->kind == NodeKind::Class
				|| child->kind == NodeKind::Interface || child->kind == NodeKind::ComInterface || child->kind == NodeKind::FunctionPointer) {
				declare(packageName, package, *child);
			} else if (child->kind == NodeKind::ImportDeclaration) {
				for (Node* function : child->children) {
					if (function->kind == NodeKind::ExternFunction) declare(packageName, package, *function);
				}
			}
		}
	}

	/// <summary>関数・構造体・列挙・クラス・インタフェース・関数ポインタ型を 1 つ登録する。</summary>
	void declare(std::string_view packageName, Package& package, Node& node)
	{
		Definition& definition = definitions_.emplace_back();
		definition.node = &node;
		definition.sourceIndex = sourceIndex_;
		if (isFunctionPointer(node)) functionPointers_.emplace(&node, &definition);

		// entrypoint の重複は checkEntrypoints で報告する
		const bool isEntrypoint = node.kind == NodeKind::Function && node.text == entrypointName;
		if (isEntrypoint) entrypoints_.push_back(&definition);
		const auto [existing, inserted] = package.emplace(node.text, &definition);
		if (!inserted && !(isEntrypoint && existing->second->node->kind == NodeKind::Function)) {
			report(ErrorCode::DuplicateDefinition, node.namePosition,
				"'" + node.text + "' は、同じパッケージ内で既に定義されています");
		}
		if (const ReferencedDefinition* referenced = inserted ? findReferenced(packageName, node.text) : nullptr) {
			report(ErrorCode::DuplicateDefinition, node.namePosition,
				"'" + node.text + "' は、参照する DLL '" + std::string(referenced->library) + "' の同じパッケージ内で既に定義されています");
		}
	}

	/// <summary>関数・メソッド・コンストラクタ・関数ポインタ型の、引数と戻り値の型を決める。</summary>
	/// <param name="function">対象の定義。</param>
	/// <param name="isExposed">別のコンパイル単位から参照できるかどうか。</param>
	void resolveSignature(Definition& function, bool isExposed)
	{
		sourceIndex_ = function.sourceIndex;
		const Node& node = *function.node;
		// 外部のコードとの間で受け渡すので、使える型が限られる
		const bool isExtern = node.kind == NodeKind::ExternFunction || node.kind == NodeKind::FunctionPointer;
		const std::string kindName = node.kind == NodeKind::FunctionPointer ? "関数ポインタ型" : "外部関数";
		const auto resolve = [&](Node& typeNode) {
			const Type type = resolveType(typeNode);
			checkExposure(isExposed, node, typeNode);
			if (isExtern && isObject(type)) {
				report(ErrorCode::ExternClassType, typeNode.position, kindName + "の引数と戻り値の型に、" + quotedObject(type) + " は使えません");
			}
			return type;
		};
		for (Node* parameter : node.children[0]->children) {
			parameter->type = resolve(*parameter->children[0]);
			function.parameters.push_back(parameter->type);
			checkOwnerType(*parameter, parameter->type);
		}
		Node* const result = node.kind == NodeKind::Constructor ? nullptr : node.children[1];
		if (result) function.returnType = resolve(*result);
		checkOwnerType(node, function.returnType);
		if (isExtern && isString(function.returnType)) {
			// DLL が返す文字列には、y-lang の文字列が前に持つ長さが無い
			report(ErrorCode::ExternReturnsString, result->position,
				kindName + "の戻り値の型に " + quoted(function.returnType) + " は使えません。handle で受け取ってください");
		}
		if (isExtern && result) checkNullableFunctionPointer(*result, kindName + "の戻り値");
		checkParameterNames(node);
	}

	/// <summary>「?」の付かない関数ポインタ型かどうかを返す。</summary>
	static bool isNonNullableFunctionPointer(Type type)
	{
		return isFunctionPointer(type) && !type.isNullable;
	}

	/// <summary>値が 0 になることのある場所の型が、「?」の付かない関数ポインタ型ではないことを調べる。</summary>
	/// <param name="type">型のノード。誤りがある場合は、後のエラーを抑えるために、型を Unknown にする。</param>
	/// <param name="place">メッセージに書く、場所の説明。</param>
	void checkNullableFunctionPointer(Node& type, const std::string& place)
	{
		if (!isNonNullableFunctionPointer(type.type)) return;
		report(ErrorCode::NonNullableFunctionPointer, type.position, place + "は null のことがあるので、関数ポインタ型は '" + typeName(type.type) + "?' と書きます");
		type.type = ValueType::Unknown;
	}

	/// <summary>名前に $ を付けた宣言の型が、所有権の対象になる型であることを調べる。</summary>
	/// <param name="declaration">変数・引数・プロパティ・関数・メソッド。</param>
	/// <param name="type">変数などの型。関数とメソッドの場合は、戻り値の型。</param>
	void checkOwnerType(const Node& declaration, Type type)
	{
		if (!declaration.has(NodeFlagOwner) || type == ValueType::Unknown || isOwnable(type)) return;
		report(ErrorCode::OwnerOfNonClass, declaration.namePosition, type == ValueType::None
			? "戻り値の無い '" + declaration.text + "' の名前に '$' は付けられません"
			: "'" + declaration.text + "' の型 " + quoted(type) + " はオブジェクトでも文字列でもないので、名前に '$' は付けられません");
	}

	/// <summary>別のコンパイル単位から参照できる宣言が、internal な型を使っていないことを調べる。</summary>
	/// <param name="isExposed">別のコンパイル単位から参照できるかどうか。</param>
	/// <param name="declaration">関数・型・クラスのメンバー。</param>
	/// <param name="type">declaration が使う型のノード。</param>
	void checkExposure(bool isExposed, const Node& declaration, const Node& type)
	{
		const Type used = withoutArray(type.type);
		if (!isExposed || !used.declaration || used.declaration->access != Access::Internal) return;
		report(ErrorCode::InternalTypeExposed, type.position,
			std::string(accessNameOf(declaration)) + " な '" + declaration.text + "' の宣言に、internal な型 " + quoted(used) + " は使えません");
	}

	/// <summary>別のコンパイル単位から参照できる宣言の、アクセス修飾子の名前を返す。</summary>
	static std::string_view accessNameOf(const Node& declaration)
	{
		switch (declaration.access) {
		case Access::Publicted: return "publicted";
		case Access::Protected: return "protected";
		case Access::Instance: return "instance";
		default: return "public";
		}
	}

	/// <summary>すべてのクラスとインタフェースの継承元を決める。</summary>
	void resolveBaseClasses()
	{
		std::vector<const Node*> classes;
		std::vector<const Node*> interfaces;
		std::unordered_map<const Node*, size_t> sourceIndexes;
		for (const Definition& definition : definitions_) {
			const Node& node = *definition.node;
			if ((node.kind != NodeKind::Class && node.kind != NodeKind::Interface) || !node.children[0]) continue;
			sourceIndex_ = definition.sourceIndex;
			(node.kind == NodeKind::Class ? classes : interfaces).push_back(&node);
			sourceIndexes.emplace(&node, sourceIndex_);
			resolveBaseClass(node);
		}
		const auto reportCycle = [&](const Node& declaration, Node& type) {
			sourceIndex_ = sourceIndexes.at(&declaration);
			report(ErrorCode::RecursiveStruct, type.position, quotedObject(declaredType(declaration)) + " が自分自身を継承しています");
			type.type = ValueType::Unknown;
		};
		orderInterfaces(interfaces, reportCycle);
		orderClasses(classes, reportCycle);
	}

	/// <summary>クラスまたはインタフェース 1 つの継承元を決める。</summary>
	void resolveBaseClass(const Node& node)
	{
		const bool isInterfaceNode = node.kind == NodeKind::Interface;
		const std::vector<Node*>& bases = node.children[0]->children;
		for (Node* base : bases) {
			const Type type = resolveType(*base);
			if (type == ValueType::Unknown) continue;
			if (type.isNullable) {
				report(ErrorCode::InvalidNullableType, base->position, "継承元に '?' は付けられません");
			} else if (type.kind == ValueType::ComInterface) {
				report(ErrorCode::InvalidComInheritance, base->position, quotedObject(type) + " は、クラスと通常のインタフェースの継承元には使えません");
			} else if (!isClassOrInterface(type) || (isInterfaceNode && type.kind == ValueType::Class)) {
				report(ErrorCode::TypeNotFound, base->position, "継承元の " + quoted(type) + (isInterfaceNode ? " はインタフェースではありません" : " はクラスまたはインタフェースではありません"));
			} else if (type.kind == ValueType::Class && base != bases.front()) {
				report(ErrorCode::InvalidBaseClass, base->position, "継承元のクラス " + quoted(type) + " は、1 つだけを先頭に書きます");
			} else {
				checkExposure(node.access == Access::Public, node, *base);
				continue;
			}
			base->type = ValueType::Unknown;
		}
	}

	/// <summary>クラスのメンバーと基底クラスのメンバーの関係と、インタフェースの実装を調べる。</summary>
	void checkImplementations(const Definition& definition)
	{
		const Node& node = *definition.node;
		sourceIndex_ = definition.sourceIndex;
		class_ = &node;
		if (!node.children[0]) {
			for (size_t i = 1; i < node.children.size(); ++i) checkOverride(*node.children[i], nullptr, true);
			return;
		}
		const bool isBaseKnown = !hasUnknownBase(node);
		const auto& members = classes_.at(&node).members;
		for (size_t i = 1; i < node.children.size(); ++i) {
			const Node& member = *node.children[i];
			if (member.kind == NodeKind::Constructor || member.kind == NodeKind::Destructor || members.at(member.text) != &member) continue;
			const Node* inherited = nullptr;
			for (const Node* base = baseClassOf(node); base && !inherited; base = baseClassOf(*base)) {
				const auto& candidates = classes_.at(base).members;
				if (const auto found = candidates.find(member.text); found != candidates.end() && canAccess(*found->second, *base, nullptr, true)) inherited = found->second;
			}
			checkOverride(member, inherited, isBaseKnown);
		}

		std::unordered_set<std::string_view> reported;
		for (const Node* item : newInterfacesOf(node)) {
			for (size_t i = 1; i < item->children.size(); ++i) {
				const Node& required = *item->children[i];
				const Node* member = findMember(node, required.text);
				if (member && !canAccess(*member, *memberClasses_.at(member), nullptr, true)) member = nullptr;
				if (!member) {
					if (isBaseKnown && reported.insert(required.text).second) {
						report(isProperty(required) ? ErrorCode::InterfacePropertyMismatch : ErrorCode::InterfaceMethodMismatch, node.namePosition,
							"クラス '" + node.text + "' に、インタフェース '" + item->text + "' の" + (isProperty(required) ? "プロパティ '" : "メソッド '") + required.text + "' の実装がありません");
					}
				} else if (const auto error = mismatchOf(*member, required, false); error && reported.insert(required.text).second) {
					reportMismatch(*error, memberClasses_.at(member) == &node ? *member : node, required, "インタフェース '" + item->text + "'");
				}
			}
		}
	}

	/// <summary>クラスのメンバーが、基底クラスのメンバーを正しく置き換えているか、または同じ名前ではないことを調べる。</summary>
	/// <param name="member">クラスのメンバー。</param>
	/// <param name="inherited">参照できる基底クラスの、同じ名前のメンバー。無い場合は nullptr。</param>
	/// <param name="isBaseKnown">すべての継承元が分かっているかどうか。</param>
	void checkOverride(const Node& member, const Node* inherited, bool isBaseKnown)
	{
		const bool isOverride = member.has(NodeFlagOverride);
		if (!inherited) {
			if (isOverride && isBaseKnown) report(ErrorCode::InvalidOverride, member.namePosition, "基底クラスに、override で置き換える '" + member.text + "' がありません");
			return;
		}
		const Node& owner = *memberClasses_.at(inherited);
		if (!isImplementation(*inherited, owner)) {
			if (!isOverride) {
				report(ErrorCode::InheritedMemberName, member.namePosition, "'" + member.text + "' は、基底クラス '" + owner.text + "' のメンバーと同じ名前です");
			} else if (isBaseKnown) {
				report(ErrorCode::OverrideOfNonImplementation, member.namePosition,
					"基底クラス '" + owner.text + "' の '" + member.text + "' は、インタフェースの実装ではないので、override で置き換えられません");
			}
		} else if (!isOverride) {
			report(ErrorCode::InvalidOverride, member.namePosition, "基底クラス '" + owner.text + "' の実装 '" + member.text + "' を置き換えるには、override が必要です");
		} else if (const auto error = mismatchOf(member, *inherited, true)) {
			reportMismatch(*error, member, *inherited, "基底クラス '" + owner.text + "'");
		}
	}

	/// <summary>インタフェースの実装またはオーバーライドが、元の宣言に合わないことを報告する。</summary>
	/// <param name="code">mismatchOf の結果。</param>
	/// <param name="node">報告する位置のメンバーまたはクラス。</param>
	/// <param name="required">元の宣言。</param>
	/// <param name="owner">元の宣言のある、クラスまたはインタフェースの名前。</param>
	void reportMismatch(ErrorCode code, const Node& node, const Node& required, const std::string& owner)
	{
		const std::string_view reason = code == ErrorCode::InterfaceMethodMismatch ? " の引数または戻り値の型が、"
			: code == ErrorCode::InterfacePropertyMismatch ? " の型、アクセス修飾子、または set の有無が、"
			: code == ErrorCode::InterfaceSetterAccess ? " の set のアクセス修飾子が、" : " のアクセス修飾子が、";
		report(code, node.namePosition, "'" + required.text + "'" + std::string(reason) + owner + " の宣言と一致しません");
	}

	/// <summary>クラスまたはインタフェースのメンバーの、型と名前を調べる。</summary>
	void resolveClass(const Definition& definition)
	{
		sourceIndex_ = definition.sourceIndex;
		const Node& node = *definition.node;
		ClassInfo& info = classes_[&node];
		bool hasDestructor = false;
		for (size_t i = 1; i < node.children.size(); ++i) {
			Node& member = *node.children[i];
			const bool isExposed = node.access == Access::Public && isVisibleOutside(member.access);
			memberClasses_.emplace(&member, &node);
			switch (member.kind) {
			case NodeKind::Property:
			case NodeKind::InterfaceProperty:
				addMember(info, member);
				resolveProperty(member, isExposed);
				break;
			case NodeKind::Method:
			case NodeKind::ClassFunction:
			case NodeKind::InterfaceMethod:
				addMember(info, member);
				methods_.emplace(&member, &addMemberDefinition(definition, member, isExposed));
				break;
			case NodeKind::Constructor:
				checkConstructorName(member);
				addConstructor(info, addMemberDefinition(definition, member, isExposed));
				break;
			case NodeKind::Destructor:
				checkConstructorName(member);
				if (hasDestructor) report(ErrorCode::DuplicateClassMember, member.namePosition, "クラス '" + node.text + "' にデストラクタが複数あります");
				hasDestructor = true;
				break;
			default:
				break;
			}
		}
	}

	/// <summary>すべての COM インタフェースの、IID の表記と重複を調べる。参照する DLL どうしの重複は、直せないので報告しない。</summary>
	void checkInterfaceIdentifiers()
	{
		std::unordered_map<std::string_view, const Node*> identifiers;
		for (const Definition& definition : definitions_) {
			Node& node = *definition.node;
			if (node.kind == NodeKind::ComInterface) {
				sourceIndex_ = definition.sourceIndex;
				const std::optional<std::string> iid = normalizeIid(node.detail);
				if (!iid) {
					report(ErrorCode::InvalidComIid, node.detailPosition, "IID '" + node.detail + "' は、波かっこのない 8-4-4-4-12 桁の 16 進数の表記ではありません");
					continue;
				}
				node.detail = *iid;
			}
			if (!isComInterface(node)) continue;
			const auto [existing, inserted] = identifiers.emplace(node.detail, &node);
			if (!inserted && node.kind == NodeKind::ComInterface) {
				report(ErrorCode::DuplicateComIid, node.detailPosition, "IID '" + node.detail + "' は、COM インタフェース '" + existing->second->text + "' で既に使われています");
			}
		}
	}

	/// <summary>COM インタフェースのメソッドの、名前と型を調べる。</summary>
	void resolveComInterface(const Definition& definition)
	{
		sourceIndex_ = definition.sourceIndex;
		const Node& node = *definition.node;
		ClassInfo& info = classes_[&node];
		for (size_t i = 1; i < node.children.size(); ++i) {
			Node& member = *node.children[i];
			if (member.kind != NodeKind::InterfaceMethod) continue;
			memberClasses_.emplace(&member, &node);
			if (isUnknownMethodName(member.text)) {
				report(ErrorCode::InvalidComMember, member.namePosition, "IUnknown のメソッド '" + member.text + "' は、com interface に宣言できません。vtable の先頭に必ずあります");
			} else if (!info.members.emplace(member.text, &member).second) {
				report(ErrorCode::InvalidComMember, member.namePosition, "メソッド '" + member.text + "' は、同じ com interface の中で既に宣言されています。オーバーロードはできません");
			}
			Definition& method = memberDefinitions_.emplace_back();
			method.node = &member;
			method.sourceIndex = definition.sourceIndex;
			methods_.emplace(&member, &method);
			resolveComMethod(method, node.access == Access::Public && member.access == Access::Public);
		}
	}

	/// <summary>COM メソッドの引数と戻り値の型を決める。</summary>
	/// <param name="method">対象の定義。</param>
	/// <param name="isExposed">別のコンパイル単位から参照できるかどうか。</param>
	void resolveComMethod(Definition& method, bool isExposed)
	{
		const Node& node = *method.node;
		const auto resolve = [&](Node& typeNode) {
			const Type type = resolveType(typeNode);
			checkExposure(isExposed, node, typeNode);
			if (!isComAbiType(type)) {
				report(ErrorCode::InvalidComMethodType, typeNode.position, "COM メソッドの引数と戻り値の型に " + quoted(type)
					+ " は使えません。使えるのは、整数、浮動小数、handle と、それらだけをフィールドに持つ構造体です");
			}
			return type;
		};
		for (Node* parameter : node.children[0]->children) {
			parameter->type = resolve(*parameter->children[0]);
			method.parameters.push_back(parameter->type);
			if (parameter->has(NodeFlagOwner)) {
				report(ErrorCode::InvalidComMember, parameter->namePosition, "COM メソッドの引数 '" + parameter->text + "' の名前に '$' は付けられません");
			}
		}
		if (node.children[1]) method.returnType = resolve(*node.children[1]);
		checkParameterNames(node);
	}

	/// <summary>プロパティ・メソッド・関数の名前を登録する。</summary>
	void addMember(ClassInfo& info, const Node& member)
	{
		if (info.members.emplace(member.text, &member).second) return;
		report(ErrorCode::DuplicateClassMember, member.namePosition, "'" + member.text + "' は、同じクラスまたはインタフェースの中で既に使われています");
	}

	/// <summary>メソッド・関数・コンストラクタの定義を作り、引数と戻り値の型を決める。</summary>
	Definition& addMemberDefinition(const Definition& owner, Node& member, bool isExposed)
	{
		Definition& definition = memberDefinitions_.emplace_back();
		definition.node = &member;
		definition.sourceIndex = owner.sourceIndex;
		resolveSignature(definition, isExposed);
		return definition;
	}

	/// <summary>コンストラクタを登録する。</summary>
	void addConstructor(ClassInfo& info, const Definition& constructor)
	{
		const bool isDuplicate = std::any_of(info.constructors.begin(), info.constructors.end(), [&](const Definition* other) {
			return std::equal(other->parameters.begin(), other->parameters.end(), constructor.parameters.begin(), constructor.parameters.end(),
				[](Type left, Type right) { return withoutNull(left) == withoutNull(right); });
		});
		const bool isKnown = std::find(constructor.parameters.begin(), constructor.parameters.end(), Type(ValueType::Unknown)) == constructor.parameters.end();
		if (isDuplicate && isKnown) {
			report(ErrorCode::DuplicateConstructor, constructor.node->namePosition, "同じ引数のコンストラクタが既に定義されています");
		}
		info.constructors.push_back(&constructor);
	}

	/// <summary>コンストラクタまたはデストラクタの名前が、クラス名と同じことを調べる。</summary>
	void checkConstructorName(const Node& node)
	{
		if (node.detail.empty()) return;
		report(ErrorCode::ConstructorName, node.namePosition, "'" + node.detail + "' がクラス名 '" + node.text + "' と異なります");
	}

	/// <summary>プロパティの型と修飾を調べる。</summary>
	void resolveProperty(Node& node, bool isExposed)
	{
		if (node.text == "get" || node.text == "set" || node.text == "value") {
			report(ErrorCode::InvalidPropertyName, node.namePosition, "'" + node.text + "' はプロパティの名前に使えません");
		}
		node.type = resolveType(*node.children[0]);
		checkExposure(isExposed, node, *node.children[0]);
		checkOwnerType(node, node.type);
		if (!node.has(NodeFlagAccessor)) {
			if (isObject(node.type) && !node.has(NodeFlagOwner)) {
				report(ErrorCode::PropertyWithoutOwner, node.namePosition,
					quotedObject(node.type) + " の値を保持するプロパティ '" + node.text + "' の名前には '$' が必要です");
			}
			return;
		}
		Node* const setter = node.children[3];
		if (!setter) return;
		setter->children[0]->type = node.type;
		if ((accessRange(setter->access) & ~accessRange(node.access)) != 0) {
			report(ErrorCode::SetterAccessTooWide, setter->position, "set を参照できる範囲が、プロパティ '" + node.text + "' より広くなっています");
		}
	}

	/// <summary>すべての列挙の、メンバーの値を決める。</summary>
	void resolveEnums()
	{
		for (const Definition& definition : definitions_) {
			if (definition.node->kind != NodeKind::Enum) continue;
			sourceIndex_ = definition.sourceIndex;
			std::unordered_set<std::string_view> names;
			// 自動採番に使う次の値。誤りのために決まらない場合は空
			std::optional<uint64_t> next = 0;
			for (Node* member : definition.node->children) {
				member->type = Type(ValueType::Enum, *definition.node);
				if (!names.insert(member->text).second) reportDuplicateMember(*member);
				if (member->children[0]) {
					next = enumValue(*member->children[0]);
				} else if (next && *next > UINT32_MAX) {
					report(ErrorCode::EnumValueOutOfRange, member->namePosition, "'" + member->text + "' の自動採番の値が uint32 の範囲を超えます");
					next.reset();
				}
				if (!next) continue;
				member->integerValue = *next;
				++*next;
			}
		}
	}

	/// <summary>列挙のメンバーに指定した値を返す。誤りがある場合は報告し、空を返す。</summary>
	std::optional<uint64_t> enumValue(Node& node)
	{
		if (node.kind == NodeKind::Prefix) {
			report(ErrorCode::NegativeEnumValue, node.position, "列挙の値に負の値は指定できません");
			return std::nullopt;
		}
		uint64_t value = 0;
		const auto result = parseInteger(node.text, value);
		if (result.ec != std::errc{} || value > UINT32_MAX) {
			report(ErrorCode::EnumValueOutOfRange, node.position, "列挙の値 '" + node.text + "' が uint32 の範囲を超えます");
			return std::nullopt;
		}
		node.type = integerLiteralType(node, false);
		return value;
	}

	/// <summary>構造体のフィールドまたは列挙のメンバーの、名前の重複を報告する。</summary>
	void reportDuplicateMember(const Node& node)
	{
		report(ErrorCode::DuplicateMember, node.namePosition, "'" + node.text + "' は、同じ宣言の中で既に使われています");
	}

	/// <summary>すべての構造体の、継承元とフィールドの型を決める。</summary>
	void resolveStructures()
	{
		std::vector<const Node*> structures;
		std::unordered_map<const Node*, size_t> sourceIndexes;
		for (const Definition& definition : definitions_) {
			if (definition.node->kind != NodeKind::Struct) continue;
			sourceIndex_ = definition.sourceIndex;
			structures.push_back(definition.node);
			sourceIndexes.emplace(definition.node, sourceIndex_);
			resolveStructure(*definition.node);
		}
		orderStructures(structures, [&](const Node& structure, Node& type) {
			sourceIndex_ = sourceIndexes.at(&structure);
			report(ErrorCode::RecursiveStruct, type.position, "構造体 '" + structure.text + "' が自分自身を含んでいます");
			type.type = ValueType::Unknown;
		});
		for (const Node* structure : structures) {
			sourceIndex_ = sourceIndexes.at(structure);
			const Node* const base = baseOf(*structure);
			for (size_t i = 1; i < structure->children.size(); ++i) {
				Node& field = *structure->children[i];
				field.type = field.children[0]->type;
				if (findField(base, field.text)) {
					report(ErrorCode::InheritedFieldName, field.namePosition, "'" + field.text + "' は、継承元の構造体のフィールドと同じ名前です");
				}
			}
		}
	}

	/// <summary>構造体 1 つの、継承元とフィールドの型を決める。</summary>
	void resolveStructure(Node& node)
	{
		if (Node* const base = node.children[0]) {
			const Type type = resolveType(*base);
			if (type != ValueType::Unknown && type.kind != ValueType::Struct) {
				report(ErrorCode::TypeNotFound, base->position, "継承元の " + quoted(type) + " は構造体ではありません");
				base->type = ValueType::Unknown;
			}
			checkExposure(node.access == Access::Public, node, *base);
		} else if (node.children.size() == 1) {
			report(ErrorCode::EmptyStruct, node.namePosition, "構造体 '" + node.text + "' にフィールドがありません");
		}
		std::unordered_set<std::string_view> names;
		for (size_t i = 1; i < node.children.size(); ++i) {
			const Node& field = *node.children[i];
			Node& type = *field.children[0];
			if (!names.insert(field.text).second) reportDuplicateMember(field);
			if (type.text == "array") {
				report(ErrorCode::InvalidFieldType, type.position, "構造体のフィールドの型に、配列は使えません");
				type.type = ValueType::Unknown;
				continue;
			}
			if (isObject(resolveType(type))) {
				report(ErrorCode::InvalidFieldType, type.position, "構造体のフィールドの型に、" + quotedObject(type.type) + " は使えません");
				type.type = ValueType::Unknown;
			}
			checkExposure(node.access == Access::Public, node, type);
			checkNullableFunctionPointer(type, "構造体のフィールド");
		}
	}

	/// <summary>同じ名前の引数が無いことを確認する。</summary>
	void checkParameterNames(const Node& function)
	{
		std::unordered_set<std::string_view> names;
		for (const Node* parameter : function.children[0]->children) {
			if (!names.insert(parameter->text).second) reportDuplicateVariable(*parameter);
		}
	}

	/// <summary>変数や引数の名前の重複を報告する。</summary>
	void reportDuplicateVariable(const Node& node)
	{
		report(ErrorCode::DuplicateVariable, node.namePosition, "'" + node.text + "' は、有効範囲が重なる場所で既に宣言されています");
	}

	/// <summary>型のノードが表す型を返す。</summary>
	Type resolveType(Node& node)
	{
		const Type type = node.text == "array" ? resolveArrayType(node) : resolveNamedType(node);
		if (!node.has(NodeFlagNullable) || type == ValueType::Unknown) return type;
		if (canBeNullable(type)) {
			node.type.isNullable = true;
		} else {
			report(ErrorCode::InvalidNullableType, node.position, "'?' を付けられるのは、クラス・インタフェース・配列・関数ポインタ型だけです。" + quoted(type) + " には付けられません");
			node.type = ValueType::Unknown;
		}
		return node.type;
	}

	/// <summary>配列ではない型のノードが表す、「?」を除いた型を返す。</summary>
	Type resolveNamedType(Node& node)
	{
		node.type = ValueType::Unknown;
		std::optional<Type> type = findType(resolveAlias(node.text));
		if (!type) {
			// パッケージ名の付いた名前は、例外の型だけに書ける
			const size_t dot = node.text.rfind('.');
			const bool isQualified = dot != std::string::npos;
			const std::string_view packageName = std::string_view(node.text).substr(0, isQualified ? dot : 0);
			const std::string_view name = std::string_view(node.text).substr(isQualified ? dot + 1 : 0);
			const DefinitionMatch match = isQualified ? findDefinition(packageName, name) : findVisible(name);
			if (match.isAmbiguous) {
				reportAmbiguous(node, node.text);
				return node.type;
			}
			if (match.definition && !isFunction(*match.definition)) {
				if (reportMissingLibrary(node, *match.definition)) return node.type;
				const Node& declaration = *match.definition->node;
				classify(node, typeTokenKind(declaration));
				type = declaredType(declaration);
			} else if (!match.definition && (isQualified ? isInternalOfReference(packageName, name) : isInternalOfVisible(name))) {
				reportInaccessible(node, node.text);
				return node.type;
			}
		}
		if (!type || node.children[0]) {
			report(ErrorCode::TypeNotFound, node.position,
				type ? "型 '" + node.text + "' に型引数は指定できません" : "型 '" + node.text + "' が見つかりません");
			return node.type;
		}
		node.type = *type;
		return node.type;
	}

	/// <summary>配列の型のノードが表す、「?」を除いた型を返す。</summary>
	Type resolveArrayType(Node& node)
	{
		node.type = ValueType::Unknown;
		Node& element = *node.children[0];
		if (element.text == "array") {
			report(ErrorCode::NestedArray, element.position, "配列の要素の型に、配列は使えません");
			return node.type;
		}
		const Type type = resolveType(element);
		if (type == ValueType::Unknown) return node.type;
		const bool isOwner = element.has(NodeFlagOwner);
		if (type.kind == ValueType::ComInterface) {
			report(ErrorCode::ComInterfaceElement, element.position, "配列の要素の型に、" + quotedObject(type) + " は使えません");
			return node.type;
		}
		if (isNonNullableFunctionPointer(type)) {
			checkNullableFunctionPointer(element, "配列の要素");
			return node.type;
		}
		if (isObject(type) && !isOwner) {
			report(ErrorCode::ElementWithoutOwner, element.position, "配列の要素の型が" + quotedObject(type) + " の場合は、array<$" + typeName(type) + "> のように '$' が必要です");
		} else if (isOwner && !isOwnable(type)) {
			report(ErrorCode::OwnerOfNonClass, element.position, "配列の要素の型 " + quoted(type) + " はオブジェクトでも文字列でもないので、'$' は付けられません");
		} else {
			node.type = Type(ValueType::Array, node);
		}
		return node.type;
	}

	/// <summary>エイリアスの場合は、オプションに従って実際の型の名前を返す。</summary>
	std::string resolveAlias(std::string_view name) const
	{
		if (name == "int") return typeName(intType());
		if (name == "uint") return options_.intType == IntType::Int64 ? "uint64" : "uint32";
		if (name == "string") return typeName(stringType());
		if (name == "char") {
			switch (options_.charType) {
			case CharType::Char8: return "char8";
			case CharType::Char16: return "char16";
			case CharType::Char32: return "char32";
			}
		}
		return std::string(name);
	}

	/// <summary>int のエイリアス先を返す。</summary>
	Type intType() const
	{
		return options_.intType == IntType::Int64 ? ValueType::Int64 : ValueType::Int32;
	}

	/// <summary>string のエイリアス先を返す。</summary>
	Type stringType() const
	{
		switch (options_.stringType) {
		case StringType::String8: return ValueType::String8;
		case StringType::String32: return ValueType::String32;
		case StringType::String16: break;
		}
		return ValueType::String16;
	}

	/// <summary>entrypoint の数と宣言を調べる。</summary>
	void checkEntrypoints()
	{
		if (entrypoints_.empty() && options_.requireEntrypoint != 0 && !sources_.front().isBuiltin) {
			// 対応する位置が無いので、最初のソースの先頭とする
			sourceIndex_ = 0;
			report(ErrorCode::MissingEntrypoint, {}, "entrypoint 関数がありません");
		}
		for (size_t i = 0; i < entrypoints_.size(); ++i) {
			const Definition& function = *entrypoints_[i];
			const Node& node = *function.node;
			sourceIndex_ = function.sourceIndex;
			if (i != 0) {
				report(ErrorCode::DuplicateEntrypoint, node.namePosition, "entrypoint 関数が複数あります");
			}
			if (!function.parameters.empty()) {
				report(ErrorCode::EntrypointParameter, node.children[0]->children[0]->position, "entrypoint 関数に引数は指定できません");
			}
			if (function.returnType != ValueType::Int32 && function.returnType != ValueType::Unknown) {
				report(ErrorCode::EntrypointReturnType, node.children[1] ? node.children[1]->position : node.namePosition,
					"entrypoint 関数の戻り値の型は int32 でなければなりません");
			}
		}
	}

	// ---- 関数の本体と文 ----

	/// <summary>本体または初期値を調べる前の状態にする。</summary>
	void beginBody(size_t sourceIndex, const Node* owner, BodyKind kind)
	{
		sourceIndex_ = sourceIndex;
		class_ = owner;
		body_ = kind;
		scopes_.clear();
		scopes_.emplace_back();
		loops_.clear();
		pendingExits_.clear();
		finallyLoops_.clear();
		catches_.clear();
		moves_.clear();
		tryDepth_ = 0;
		assignments_ = {};
		state_ = {};
		exitState_ = { false, {} };
		depth_ = 0;
	}

	/// <summary>関数・メソッド・アクセサなどの本体を調べる。</summary>
	/// <param name="function">対象の定義。</param>
	/// <param name="block">本体。</param>
	/// <param name="parameters">引数。</param>
	/// <param name="kind">本体の種類。</param>
	/// <param name="owner">本体を持つクラス。クラスの外の関数の場合は nullptr。</param>
	void checkFunction(const Definition& function, Node& block, const std::vector<Node*>& parameters, BodyKind kind, const Node* owner = nullptr)
	{
		beginBody(function.sourceIndex, owner, kind);
		function_ = &function;
		collectAssignments(block);
		for (const Node* parameter : parameters) {
			// 重複は宣言を集めるときに報告している
			scopes_.back().locals.insert_or_assign(parameter->text, Local{ parameter, parameter->type, parameter->isConst, true });
		}
		if (kind == BodyKind::Constructor) {
			forEachUninitialized(*owner, [&](const Node& property) { state_.items.emplace(&property, Unusable{}); });
			Node& constructor = *function.node;
			body_ = BodyKind::BaseInitializer;
			checkBaseConstructor(*owner, constructor.children[1], constructor.namePosition);
			body_ = kind;
		}

		const Flow flow = checkBlock(block, function.returnType);
		if (flow.kind == FlowKind::Value) {
			checkReturnValue(*block.children.back(), flow.type);
		} else if (function.returnType != ValueType::None && !endsPath(flow.kind)) {
			// 最後の文の位置とする。文が無い場合は閉じかっこの位置
			const SourcePosition& position = block.children.empty() ? block.namePosition : block.children.back()->position;
			report(ErrorCode::MissingReturnValue, position, "戻り値の型がある関数の末尾に、値がありません");
		}

		if (kind != BodyKind::Constructor) return;
		const FlowState end = join(exitState_, state_);
		forEachUninitialized(*owner, [&](const Node& property) {
			if (!end.isReachable || !end.items.contains(&property)) return;
			report(ErrorCode::PropertyNotInitialized, function.node->namePosition, "プロパティ '" + property.text + "' を初期化しないまま、コンストラクタが終わることがあります");
		});
	}

	/// <summary>コンストラクタで初期化しなければならないプロパティを、宣言の順に処理する。</summary>
	template <typename Function>
	static void forEachUninitialized(const Node& owner, Function&& function)
	{
		for (size_t i = 1; i < owner.children.size(); ++i) {
			const Node& member = *owner.children[i];
			if (member.kind == NodeKind::Property && !member.has(NodeFlagAccessor) && !member.has(NodeFlagStatic) && !member.children[1]) function(member);
		}
	}

	/// <summary>クラスのメンバーの本体と、プロパティの初期値を調べる。</summary>
	void checkClass(const Definition& definition)
	{
		const Node& node = *definition.node;
		const ClassInfo& info = classes_.at(&node);
		if (info.constructors.empty()) {
			beginBody(definition.sourceIndex, &node, BodyKind::Constructor);
			checkBaseConstructor(node, nullptr, node.namePosition);
			forEachUninitialized(node, [&](const Node& property) {
				report(ErrorCode::PropertyNotInitialized, property.namePosition, "プロパティ '" + property.text + "' が初期化されません。初期値を書くか、コンストラクタで初期化してください");
			});
		}
		for (const Definition* constructor : info.constructors) {
			checkFunction(*constructor, *constructor->node->children[2], constructor->node->children[0]->children, BodyKind::Constructor, &node);
		}
		for (size_t i = 1; i < node.children.size(); ++i) {
			Node& member = *node.children[i];
			switch (member.kind) {
			case NodeKind::Method:
			case NodeKind::ClassFunction:
				checkFunction(*methods_.at(&member), *member.children[2], member.children[0]->children,
					member.kind == NodeKind::Method ? BodyKind::Method : BodyKind::ClassFunction, &node);
				break;
			case NodeKind::Destructor:
				checkAccessor(definition, member, {}, *member.children[0], {}, BodyKind::Destructor);
				break;
			case NodeKind::Property:
				checkProperty(definition, member);
				break;
			default:
				break;
			}
		}
	}

	/// <summary>アクセサまたはデストラクタの本体を調べる。</summary>
	/// <param name="owner">本体を持つクラスの定義。</param>
	/// <param name="node">Property・Setter・Destructor。</param>
	/// <param name="returnType">戻り値の型。値を返さない場合は None。</param>
	/// <param name="block">本体。</param>
	/// <param name="parameters">引数。</param>
	/// <param name="kind">本体の種類。</param>
	void checkAccessor(const Definition& owner, Node& node, Type returnType, Node& block, const std::vector<Node*>& parameters, BodyKind kind)
	{
		Definition function;
		function.node = &node;
		function.sourceIndex = owner.sourceIndex;
		function.returnType = returnType;
		checkFunction(function, block, parameters, kind, owner.node);
		function_ = nullptr;
	}

	/// <summary>プロパティのアクセサと初期値を調べる。</summary>
	void checkProperty(const Definition& owner, Node& node)
	{
		const bool isStatic = node.has(NodeFlagStatic);
		const BodyKind kind = isStatic ? BodyKind::StaticAccessor : BodyKind::Method;
		if (node.children[2]) checkAccessor(owner, node, node.type, *node.children[2], {}, kind);
		if (Node* const setter = node.children[3]) checkAccessor(owner, *setter, {}, *setter->children[1], { setter->children[0] }, kind);
		Node* const value = node.children[1];
		if (!value) return;

		beginBody(owner.sourceIndex, owner.node, isStatic ? BodyKind::StaticInitializer : BodyKind::Initializer);
		if (node.has(NodeFlagReadonly) && !isStatic) {
			report(ErrorCode::ReadonlyInitialization, value->position, "readonly のプロパティ '" + node.text + "' は、コンストラクタの本体で初期化してください");
		}
		const Type type = checkValue(*value, node.type);
		// 所有権のないクラス型のプロパティは、宣言の誤りとして報告済み
		const bool isInvalid = isObject(node.type) && !node.has(NodeFlagOwner);
		if (checkAssignable(*value, type, node.type) && !isInvalid) checkReceiver(*value, node.has(NodeFlagOwner) ? Receiver::OwnerVariable : Receiver::BorrowerVariable);
		if (isStatic && type != ValueType::Unknown && !isStaticInitializer(*value)) {
			report(ErrorCode::InvalidStaticInitializer, value->position,
				"静的プロパティの初期値に使えるのは、リテラル、列挙のメンバー、sizeof と、それらの cast だけです。null は、文字列型と関数ポインタ型だけに使えます");
		}
	}

	/// <summary>静的プロパティの初期値に使える式かどうかを返す。</summary>
	static bool isStaticInitializer(Node& value)
	{
		const Node* node = &withoutParentheses(value);
		while (node->kind == NodeKind::Cast) node = &withoutParentheses(*node->children[1]);
		if (node->kind == NodeKind::Prefix && (node->text == "+" || node->text == "-")) {
			node = node->children[0];
			return node->kind == NodeKind::IntegerLiteral || node->kind == NodeKind::FloatLiteral;
		}
		switch (node->kind) {
		case NodeKind::IntegerLiteral:
		case NodeKind::FloatLiteral:
		case NodeKind::BoolLiteral:
		case NodeKind::StringLiteral:
		case NodeKind::CharacterLiteral:
		case NodeKind::SizeOf:
			return true;
		case NodeKind::Member:
			return node->declaration && node->declaration->kind == NodeKind::EnumMember;
		case NodeKind::NullLiteral:
			return isString(node->type) || isFunctionPointer(node->type);
		default:
			return false;
		}
	}

	/// <summary>関数が返す値の型を調べる。</summary>
	void checkReturnValue(Node& value, Type type)
	{
		if (type == ValueType::Unknown) return;
		const Type expected = function_->returnType;
		if (expected == ValueType::None) {
			report(ErrorCode::UnexpectedReturnValue, value.position, "戻り値の型を省略した関数で、値を返しています");
		} else if (!canConvert(type, expected)) {
			reportConversion(ErrorCode::ReturnTypeMismatch, value.position, "戻り値の型 ", type, expected);
		} else {
			value.convertedType = expected;
			checkReceiver(value, function_->node->has(NodeFlagOwner) ? Receiver::OwnerReturn : Receiver::BorrowerReturn);
		}
	}

	/// <summary>新しい有効範囲を始める。</summary>
	/// <param name="statements">有効範囲に直接含まれる文。nullptr を含んでもよい。</param>
	void beginScope(const std::vector<Node*>& statements)
	{
		Scope& scope = scopes_.emplace_back();
		for (const Node* statement : statements) {
			if (statement && statement->kind == NodeKind::Variable) scope.all.insert(statement->text);
		}
	}

	/// <summary>有効範囲を終える。</summary>
	void endScope()
	{
		scopes_.pop_back();
		leaveScope(state_, scopes_.size());
	}

	/// <summary>有効範囲から抜けた後の状態にする。抜けた範囲で宣言した変数を取り除く。</summary>
	/// <param name="state">状態。</param>
	/// <param name="scope">抜けた範囲のうち、最も外側の番号。</param>
	static void leaveScope(FlowState& state, size_t scope)
	{
		std::erase_if(state.items, [&](const auto& item) { return item.second.scope >= scope; });
		std::erase_if(state.confirmed, [&](const auto& item) { return item.second >= scope; });
	}

	/// <summary>ブロックを調べる。</summary>
	/// <param name="expected">ブロックの値を受け取る型。決まらない場合は None。</param>
	Flow checkBlock(Node& block, Type expected = {})
	{
		beginScope(block.children);
		Flow flow;
		for (Node* statement : block.children) {
			const bool isLast = statement == block.children.back();
			flow = checkStatement(*statement, isLast ? expected : Type());
			if (!isLast && flow.kind == FlowKind::Value) checkReceiver(*statement, Receiver::None);
		}
		endScope();
		return flow;
	}

	/// <summary>if や繰り返しの本体を調べる。</summary>
	/// <param name="expected">本体の値を受け取る型。決まらない場合は None。</param>
	Flow checkBody(Node& body, Type expected = {})
	{
		if (body.kind == NodeKind::Block) return checkBlock(body, expected);
		beginScope({ &body });
		const Flow flow = checkStatement(body, expected);
		endScope();
		return flow;
	}

	/// <summary>文を 1 つ調べる。</summary>
	/// <param name="expected">文の値を受け取る型。決まらない場合は None。</param>
	Flow checkStatement(Node& node, Type expected)
	{
		const DepthGuard guard(depth_);
		switch (node.kind) {
		case NodeKind::Variable:
			checkVariable(node);
			return {};
		case NodeKind::ExpressionStatement:
			checkDiscarded(*node.children[0]);
			return {};
		case NodeKind::IfStatement:
			return checkIf(node, true, expected);
		case NodeKind::While:
			checkWhile(node);
			return {};
		case NodeKind::Loop:
			return checkLoop(node);
		case NodeKind::For:
			checkFor(node);
			return {};
		case NodeKind::Break:
		case NodeKind::Continue:
			return checkJump(node);
		case NodeKind::Return:
			checkReturn(node);
			return { FlowKind::Return };
		case NodeKind::Throw:
			checkThrow(node);
			return { FlowKind::Throw };
		case NodeKind::Try:
			return checkTry(node, expected);
		case NodeKind::Error:
			return { FlowKind::Value, ValueType::Unknown };
		default:
			break;
		}
		// セミコロンの無い式。値を返さない関数の呼び出しの場合は、値がない
		const Type type = checkExpression(node, expected);
		if (type == ValueType::None) return {};
		return { FlowKind::Value, type };
	}

	/// <summary>変数宣言を調べる。</summary>
	void checkVariable(Node& node)
	{
		Node& value = *node.children[1];
		const Type declared = node.children[0] ? resolveType(*node.children[0]) : ValueType::None;
		const bool isNewWithoutType = declared == ValueType::None && withoutParentheses(value).kind == NodeKind::New;
		if (isNewWithoutType) {
			report(ErrorCode::NewTypeUnknown, node.namePosition, "new() で初期化する変数 '" + node.text + "' には、型の指定が必要です");
		}
		const Type initial = checkValue(value, isNewWithoutType ? ValueType::Unknown : declared);
		node.type = declared != ValueType::None ? declared : initial;
		if (declared == ValueType::None || checkAssignable(value, initial, declared)) {
			checkReceiver(value, node.has(NodeFlagOwner) ? Receiver::OwnerVariable : Receiver::BorrowerVariable);
		}
		checkOwnerType(node, node.type);

		if (findLocal(node.text)) reportDuplicateVariable(node);
		scopes_.back().locals.insert_or_assign(node.text, Local{ &node, node.type, node.isConst, false, scopes_.size() - 1 });
		updateConfirmed(node, initial);
	}

	/// <summary>代入または初期化した後の変数を、値の型によって、null でないことを確認した状態、または確認していない状態にする。</summary>
	/// <param name="declaration">変数・引数・プロパティの宣言。変数と引数以外の場合は何もしない。</param>
	/// <param name="value">代入した値の型。誤りがある場合は、後のエラーを抑えるために、確認した状態にする。</param>
	void updateConfirmed(const Node& declaration, Type value)
	{
		if (isProperty(declaration) || !declaration.type.isNullable) return;
		state_.confirmed.erase(&declaration);
		if (!value.isNullable) confirm(state_, declaration);
	}

	/// <summary>変数または引数を、null でないことを確認した状態にする。</summary>
	void confirm(FlowState& state, const Node& declaration) const
	{
		state.confirmed.emplace(&declaration, findLocal(declaration.text)->scope);
	}

	/// <summary>暗黙的に変換できないことを報告する。</summary>
	/// <param name="receiver">受け取る側の説明。変換先の型の前に付ける。</param>
	void reportConversion(ErrorCode code, const SourcePosition& position, std::string_view receiver, Type from, Type to)
	{
		std::string message = std::string(receiver) + quoted(to) + " へ、" + quoted(from) + " から暗黙的に変換できません";
		if (from.isNullable && canConvert(withoutNull(from), to)) message += "。変数で受け取り、null でないことを 'is not null' で確認してから渡してください";
		report(code, position, std::move(message));
	}

	/// <summary>値を使わない式を調べる。</summary>
	void checkDiscarded(Node& node)
	{
		checkExpression(node);
		checkReceiver(node, Receiver::None);
	}

	/// <summary>代入できる型かどうかを調べる。</summary>
	/// <returns>代入できる場合は true。</returns>
	bool checkAssignable(Node& value, Type from, Type to)
	{
		if (canConvert(from, to)) {
			value.convertedType = to;
			return true;
		}
		reportConversion(ErrorCode::AssignmentTypeMismatch, value.position, "受け取り先の型 ", from, to);
		return false;
	}

	/// <summary>条件式を調べる。調べた後の状態は、呼び出した側が戻り値から選んで決める。</summary>
	Branches checkCondition(Node& node)
	{
		Branches branches = checkBranches(node);
		const Type type = node.type;
		if (type != ValueType::Bool && type != ValueType::Unknown) {
			report(ErrorCode::ConditionNotBool, node.position, "条件式の型が " + quoted(type) + " です。bool が必要です");
		}
		return branches;
	}

	/// <summary>値を条件として使うことがある式を調べ、成り立つ場合と成り立たない場合の状態を返す。</summary>
	/// <remarks>null かどうかの判定と、それを ! ・ && ・ || とかっこで組み合わせたもの以外では、2 つの状態は同じになる。</remarks>
	Branches checkBranches(Node& node)
	{
		const DepthGuard guard(depth_);
		if (node.kind == NodeKind::Parenthesized) {
			Branches branches = checkBranches(*node.children[0]);
			node.type = node.children[0]->type;
			return branches;
		}
		if (node.kind == NodeKind::Prefix && node.text == "!") {
			Branches branches = checkBranches(*node.children[0]);
			node.type = checkedValueType(*node.children[0]);
			if (node.type != ValueType::Bool && node.type != ValueType::Unknown) {
				reportOperand(ErrorCode::LogicalOperand, node, "bool", node.type);
				node.type = ValueType::Unknown;
			}
			std::swap(branches.whenTrue, branches.whenFalse);
			return branches;
		}
		if (node.kind == NodeKind::Binary && isShortCircuit(node.text)) return checkBinaryChain(node);
		if (node.kind == NodeKind::NullTest) return checkNullTest(node);
		checkValue(node);
		return { state_, state_ };
	}

	/// <summary>checkBranches と同じ式を、条件以外の場所で調べる。成り立つ場合と成り立たない場合を合わせた状態にする。</summary>
	Type conditionalType(Node& node)
	{
		Branches branches = checkBranches(node);
		state_ = join(std::move(branches.whenTrue), std::move(branches.whenFalse));
		return node.type;
	}

	/// <summary>「is null」または「is not null」を調べる。</summary>
	Branches checkNullTest(Node& node)
	{
		Node& operand = *node.children[0];
		const Node& target = withoutParentheses(operand);
		// 確認した変数も、もう一度調べられる
		if (target.kind == NodeKind::Name) declaredTypeTarget_ = &target;
		const Type type = checkValue(operand);
		declaredTypeTarget_ = nullptr;
		checkReceiver(operand, Receiver::Use);
		node.type = ValueType::Bool;
		if (type != ValueType::Unknown && !acceptsNull(type)) {
			report(ErrorCode::NullTestOfNonNullable, operand.position, "型 " + quoted(type) + " の値は null にならないので、'" + node.text + "' で調べられません");
		}
		Branches branches{ state_, state_ };
		if (type.isNullable && target.kind == NodeKind::Name && !isProperty(*target.declaration)) {
			confirm(node.text == "is null" ? branches.whenFalse : branches.whenTrue, *target.declaration);
		}
		return branches;
	}

	/// <summary>関数の中で代入または交換をしている変数を集める。繰り返しや try を調べる前に、その中で変わる変数を知るために使う。</summary>
	/// <remarks>構文木が深い場合があるので、再帰を使わない。</remarks>
	void collectAssignments(Node& body)
	{
		enum class Step { Visit, Begin, End };
		size_t count = 0;
		std::vector<std::pair<Node*, Step>> stack{ { &body, Step::Visit } };
		while (!stack.empty()) {
			const auto [node, step] = stack.back();
			stack.pop_back();
			if (!node) continue;
			if (step == Step::Begin) {
				assignments_.ranges[node].first = count;
				continue;
			}
			if (step == Step::End) {
				assignments_.ranges[node].second = count;
				continue;
			}
			if (node->kind == NodeKind::Assignment || node->kind == NodeKind::Swap) {
				for (size_t i = 0; i < (node->kind == NodeKind::Swap ? 2u : 1u); ++i) {
					const Node& target = withoutParentheses(*node->children[i]);
					if (target.kind == NodeKind::Name) assignments_.names[target.text].push_back(count++);
				}
			}
			const bool isTry = node->kind == NodeKind::Try;
			const bool hasRange = isTry || node->kind == NodeKind::While || node->kind == NodeKind::Loop || node->kind == NodeKind::For
				|| node->kind == NodeKind::Catch || node->kind == NodeKind::Finally;
			if (hasRange && !isTry) stack.emplace_back(node, Step::End);
			for (size_t i = node->children.size(); i > 0; --i) {
				// for の初期化は 1 回だけなので、繰り返す範囲に含めない
				if (node->kind == NodeKind::For && i == 1) stack.emplace_back(node, Step::Begin);
				if (isTry && i == 1) stack.emplace_back(node, Step::End);
				stack.emplace_back(node->children[i - 1], Step::Visit);
			}
			if (hasRange && node->kind != NodeKind::For) stack.emplace_back(node, Step::Begin);
		}
	}

	/// <summary>繰り返しや try などの中で代入または交換をする変数を、null でないことを確認していない状態にする。</summary>
	/// <param name="state">変更する状態。</param>
	/// <param name="range">繰り返しの文・Try・Catch・Finally。Try の場合は、try ブロックだけを対象にする。</param>
	void forgetAssigned(FlowState& state, const Node& range) const
	{
		if (state.confirmed.empty()) return;
		const auto found = assignments_.ranges.find(&range);
		std::erase_if(state.confirmed, [&](const auto& item) {
			if (found == assignments_.ranges.end()) return true;
			const auto name = assignments_.names.find(item.first->text);
			if (name == assignments_.names.end()) return false;
			const auto [first, last] = found->second;
			const auto position = std::lower_bound(name->second.begin(), name->second.end(), first);
			return position != name->second.end() && *position < last;
		});
	}

	/// <summary>繰り返しの本体を調べる。調べた後の状態は、本体の終わりと continue を合わせたものになる。</summary>
	/// <returns>本体の中の break の情報。</returns>
	Loop checkLoopBody(Node& body)
	{
		loops_.push_back(Loop{ false, scopes_.size() });
		const Flow flow = checkBody(body);
		if (flow.kind == FlowKind::Value) checkReceiver(body, Receiver::None);
		Loop loop = std::move(loops_.back());
		loops_.pop_back();
		state_ = join(std::move(state_), std::move(loop.continueState));
		return loop;
	}

	/// <summary>繰り返しの中で所有権を移したまま、次の繰り返しに進まないことを調べ、繰り返しの後の状態にする。</summary>
	/// <param name="start">繰り返しの始まりの状態。</param>
	/// <param name="exit">条件が成り立たずに終わる場合の状態。</param>
	/// <param name="loop">本体の中の break の情報。</param>
	void finishLoop(const FlowState& start, FlowState exit, Loop loop)
	{
		for (const auto& [declaration, item] : state_.items) {
			if (!state_.isReachable || start.items.contains(declaration)) continue;
			report(ErrorCode::MoveInLoop, item.position, ownerName(*declaration) + " の所有権を移したまま、次の繰り返しに進むことがあります");
			// 同じ原因のエラーを、繰り返しの後で報告しない
			exit.items.erase(declaration);
			loop.breakState.items.erase(declaration);
		}
		state_ = join(std::move(exit), std::move(loop.breakState));
	}

	/// <summary>while 文を調べる。</summary>
	void checkWhile(Node& node)
	{
		forgetAssigned(state_, node);
		const FlowState start = state_;
		Branches branches = checkCondition(*node.children[0]);
		state_ = std::move(branches.whenTrue);
		Loop loop = checkLoopBody(*node.children[1]);
		finishLoop(start, std::move(branches.whenFalse), std::move(loop));
	}

	/// <summary>loop 文を調べる。</summary>
	Flow checkLoop(Node& node)
	{
		forgetAssigned(state_, node);
		const FlowState start = state_;
		Loop loop = checkLoopBody(*node.children[0]);
		const bool hasBreak = loop.hasBreak;
		FlowState exit{ false, {} };
		if (node.children[1]) {
			Branches branches = checkCondition(*node.children[1]);
			state_ = std::move(branches.whenTrue);
			exit = std::move(branches.whenFalse);
		}
		finishLoop(start, std::move(exit), std::move(loop));
		if (node.children[1]) return {};
		return { hasBreak ? FlowKind::None : FlowKind::Endless };
	}

	/// <summary>for 文を調べる。</summary>
	void checkFor(Node& node)
	{
		Node* initializer = node.children[0];
		beginScope({ initializer });
		if (initializer) {
			if (initializer->kind == NodeKind::Variable) {
				checkVariable(*initializer);
			} else {
				checkDiscarded(*initializer);
			}
		}
		forgetAssigned(state_, node);
		const FlowState start = state_;
		FlowState exit{ false, {} };
		if (node.children[1]) {
			Branches branches = checkCondition(*node.children[1]);
			state_ = std::move(branches.whenTrue);
			exit = std::move(branches.whenFalse);
		}
		Loop loop = checkLoopBody(*node.children[3]);
		if (node.children[2]) checkDiscarded(*node.children[2]);
		finishLoop(start, std::move(exit), std::move(loop));
		endScope();
	}

	/// <summary>break 文または continue 文を調べる。</summary>
	Flow checkJump(const Node& node)
	{
		const bool isBreak = node.kind == NodeKind::Break;
		if (loops_.empty()) {
			report(ErrorCode::JumpOutsideLoop, node.position, std::string(isBreak ? "break" : "continue") + " が繰り返しの中にありません");
		} else {
			loops_.back().hasBreak = loops_.back().hasBreak || isBreak;
			if (!finallyLoops_.empty() && finallyLoops_.back() == loops_.size()) {
				report(ErrorCode::JumpFromFinally, node.position, std::string("finally の外の繰り返しに対する ") + (isBreak ? "break" : "continue") + " は書けません");
			} else {
				addJump(isBreak, state_);
			}
		}
		state_.isReachable = false;
		return { isBreak ? FlowKind::Break : FlowKind::Continue };
	}

	/// <summary>break または continue で最も内側の繰り返しに進む状態を加える。途中に finally がある場合は、それを調べ終わるまで保留する。</summary>
	void addJump(bool isBreak, FlowState state)
	{
		Loop& loop = loops_.back();
		const bool isPending = !pendingExits_.empty() && pendingExits_.back().loopDepth == loops_.size();
		FlowState& target = isPending ? (isBreak ? pendingExits_.back().breakState : pendingExits_.back().continueState) : (isBreak ? loop.breakState : loop.continueState);
		leaveScope(state, loop.scope);
		target = join(std::move(target), std::move(state));
	}

	/// <summary>コンストラクタの return の状態を加える。途中に finally がある場合は、それを調べ終わるまで保留する。</summary>
	void addReturn(const FlowState& state)
	{
		if (body_ != BodyKind::Constructor) return;
		FlowState& target = pendingExits_.empty() ? exitState_ : pendingExits_.back().returnState;
		target = join(std::move(target), state);
	}

	/// <summary>return 文を調べる。</summary>
	void checkReturn(Node& node)
	{
		if (Node* value = node.children[0]) {
			checkReturnValue(*value, checkValue(*value, function_->returnType));
		} else if (function_->returnType != ValueType::None) {
			report(ErrorCode::MissingReturnValue, node.position, "戻り値の型がある関数の return に、値がありません");
		}
		if (!finallyLoops_.empty()) {
			report(ErrorCode::JumpFromFinally, node.position, "finally の中に return は書けません");
		} else {
			addReturn(state_);
		}
		state_.isReachable = false;
	}

	/// <summary>throw 文を調べる。</summary>
	void checkThrow(Node& node)
	{
		if (Node* const type = node.children[1]) resolveExceptionType(*type);
		if (Node* const value = node.children[0]) {
			checkThrownValue(*value, node.children[1]);
		} else if (catches_.empty() || !catches_.back()) {
			report(ErrorCode::RethrowOutsideCatch, node.position, "式のない throw は、catch ブロックの中だけで使えます");
		} else {
			// 捕捉した例外の所有権を移すものとして扱う
			const auto& [caught, scope] = *catches_.back();
			node.declaration = caught;
			if (state_.isReachable && state_.items.contains(caught)) {
				report(ErrorCode::UsedAfterMove, node.position, "捕捉した例外は、所有権を移した後なので、もう一度送出できません");
			}
			moveOwner(*caught, { node.position, scope });
		}
		state_.isReachable = false;
	}

	/// <summary>throw で送出する式を調べる。</summary>
	/// <param name="value">式。</param>
	/// <param name="type">throw に指定した型。省略した場合は nullptr。</param>
	void checkThrownValue(Node& value, const Node* type)
	{
		const bool isNewWithoutType = !type && withoutParentheses(value).kind == NodeKind::New;
		if (isNewWithoutType) {
			report(ErrorCode::NewTypeUnknown, value.position, "生成する例外クラスが決まりません。throw<型名> new(...) と書きます");
		}
		const Type thrown = checkValue(value, type ? type->type : isNewWithoutType ? Type(ValueType::Unknown) : Type());
		if (thrown == ValueType::Unknown) return;
		if (!isException(withoutNull(thrown))) {
			reportNotException(value.position, thrown);
			return;
		}
		if (thrown.isNullable) {
			Node& inner = withoutParentheses(value);
			reportPossiblyNull(value.position, inner.kind == NodeKind::Move ? *inner.children[0] : inner);
			return;
		}
		checkReceiver(value, Receiver::OwnerVariable);
	}

	/// <summary>throw または catch に指定した型を決める。例外クラスでない場合は報告し、Unknown にする。</summary>
	void resolveExceptionType(Node& node)
	{
		const Type type = resolveType(node);
		if (type == ValueType::Unknown || isException(type)) return;
		reportNotException(node.position, type);
		node.type = ValueType::Unknown;
	}

	/// <summary>Exception またはその派生クラスかどうかを返す。</summary>
	bool isException(Type type) const
	{
		return type.kind == ValueType::Class && isSameOrDerived(*type.declaration, *exception_);
	}

	/// <summary>例外クラスではない型を、例外として使っていることを報告する。</summary>
	void reportNotException(const SourcePosition& position, Type type)
	{
		report(ErrorCode::NotException, position, "型 " + quoted(type) + " は、system.Exception でもその派生クラスでもないので、例外として使えません");
	}

	/// <summary>try 文または try 式を調べる。</summary>
	/// <param name="node">Try のノード。</param>
	/// <param name="expected">try の値を受け取る型。決まらない場合は None。</param>
	Flow checkTry(Node& node, Type expected)
	{
		const DepthGuard guard(depth_);
		Node& block = *node.children[0];
		Node* const last = node.children.back();
		Node* const cleanup = last->kind == NodeKind::Finally ? last : nullptr;
		++tryDepth_;
		if (cleanup) pendingExits_.push_back(PendingExits{ loops_.size() });

		// catch の始まりの状態。try ブロックのどこで例外が発生してもよいように、始まりの状態に、途中で移した所有権を加える
		FlowState handler = state_;
		moves_.emplace_back();
		const Flow flow = checkBlock(block, expected);
		addMoves(handler);
		forgetAssigned(handler, node);
		FlowState cleanupState = handler;
		FlowState end = std::move(state_);

		const bool hasValue = flow.kind == FlowKind::Value;
		bool endsAllPaths = endsPath(flow.kind);
		std::vector<Type> caughtTypes;
		for (size_t i = 1; i < node.children.size(); ++i) {
			Node& clause = *node.children[i];
			if (clause.kind != NodeKind::Catch) continue;
			checkCaughtType(clause, caughtTypes);
			state_ = handler;
			moves_.emplace_back();
			const Flow caught = checkCatch(clause);
			addMoves(cleanupState);
			forgetAssigned(cleanupState, clause);
			endsAllPaths = endsAllPaths && endsPath(caught.kind);
			if (hasValue && flow.type != ValueType::Unknown && caught.kind == FlowKind::None) {
				report(ErrorCode::CatchWithoutExit, clause.position, "値を返す try の catch は、return・break・continue・throw などで終える必要があります");
			}
			end = join(std::move(end), std::move(state_));
		}

		state_ = std::move(end);
		if (cleanup) checkFinally(*cleanup, std::move(cleanupState));
		--tryDepth_;
		if (!hasValue) return { endsAllPaths ? FlowKind::Endless : FlowKind::None };
		node.type = flow.type;
		valueNode(block).convertedType = flow.type;
		return flow;
	}

	/// <summary>最も内側の try ブロックまたは catch の中で移した所有権を、状態に加える。外側の try にも引き継ぐ。</summary>
	/// <param name="state">catch または finally の始まりの状態。</param>
	void addMoves(FlowState& state)
	{
		std::map<const Node*, Unusable> moved = std::move(moves_.back());
		moves_.pop_back();
		// 中で宣言した変数は、もう使えない
		std::erase_if(moved, [&](const auto& item) { return item.second.scope >= scopes_.size(); });
		state.items.insert(moved.begin(), moved.end());
		if (!moves_.empty()) moves_.back().merge(moved);
	}

	/// <summary>catch の型を決め、前の catch で必ず捕捉されないことを調べる。</summary>
	/// <param name="node">Catch のノード。</param>
	/// <param name="caughtTypes">前の catch の型。この catch の型を加える。</param>
	void checkCaughtType(Node& node, std::vector<Type>& caughtTypes)
	{
		if (Node* const type = node.children[0]) {
			resolveExceptionType(*type);
			node.type = type->type;
		} else {
			node.type = Type(ValueType::Class, *exception_);
		}
		if (node.type == ValueType::Unknown) return;
		const auto found = std::find_if(caughtTypes.begin(), caughtTypes.end(), [&](Type type) { return isSameOrDerived(*node.type.declaration, *type.declaration); });
		if (found != caughtTypes.end()) {
			report(ErrorCode::UnreachableCatch, node.position, "前にある " + quoted(*found) + " の catch が必ず捕捉するので、この catch は実行されません");
		}
		caughtTypes.push_back(node.type);
	}

	/// <summary>catch の変数と本体を調べる。</summary>
	Flow checkCatch(Node& node)
	{
		beginScope({});
		const size_t scope = scopes_.size() - 1;
		if (!node.text.empty()) {
			if (findLocal(node.text)) reportDuplicateVariable(node);
			scopes_.back().locals.insert_or_assign(node.text, Local{ &node, node.type, true, false, scope });
		}
		catches_.push_back(std::pair<const Node*, size_t>(&node, scope));
		const Flow flow = checkBlock(*node.children[1]);
		catches_.pop_back();
		endScope();
		checkNoValue(*node.children[1], flow, "catch");
		return flow;
	}

	/// <summary>finally の本体を調べ、finally を通るすべての経路の状態に、本体による変化を加える。</summary>
	/// <param name="node">Finally のノード。</param>
	/// <param name="start">本体の始まりの状態。state_ は、正常に進む経路の状態。</param>
	void checkFinally(Node& node, FlowState start)
	{
		PendingExits exits = std::move(pendingExits_.back());
		pendingExits_.pop_back();
		FlowState normal = std::move(state_);
		const std::map<const Node*, Unusable> before = start.items;
		state_ = std::move(start);

		finallyLoops_.push_back(loops_.size());
		catches_.push_back(std::nullopt); // 外側の catch の例外は、送出できない
		moves_.emplace_back();
		const Flow flow = checkBlock(*node.children[0]);
		checkNoValue(*node.children[0], flow, "finally");
		const std::map<const Node*, Unusable> moved = moves_.back();
		FlowState ignored;
		addMoves(ignored);
		catches_.pop_back();
		finallyLoops_.pop_back();

		const FlowState end = std::move(state_);
		const auto apply = [&](FlowState state) {
			state.isReachable = state.isReachable && end.isReachable;
			// finally の中で、必ず代入または初期化したもの
			std::erase_if(state.items, [&](const auto& item) { return before.contains(item.first) && !end.items.contains(item.first); });
			for (const auto& item : end.items) {
				if (moved.contains(item.first)) state.items.insert(item);
			}
			forgetAssigned(state, node);
			state.confirmed.insert(end.confirmed.begin(), end.confirmed.end());
			return state;
		};
		state_ = apply(std::move(normal));
		if (!loops_.empty()) {
			addJump(true, apply(std::move(exits.breakState)));
			addJump(false, apply(std::move(exits.continueState)));
		}
		addReturn(apply(std::move(exits.returnState)));
	}

	/// <summary>catch または finally の本体が、値で終わっていないことを調べる。</summary>
	/// <param name="block">本体。</param>
	/// <param name="flow">本体の終わり方。</param>
	/// <param name="name">catch または finally。</param>
	void checkNoValue(const Node& block, const Flow& flow, const std::string& name)
	{
		if (flow.kind != FlowKind::Value || flow.type == ValueType::Unknown) return;
		report(ErrorCode::HandlerValue, block.children.back()->position, name + " は値を返せません。値を使わない場合は、式の後に ';' を付けます");
	}

	/// <summary>try 式の型を返す。</summary>
	Type tryExpressionType(Node& node, Type expected)
	{
		const Flow flow = checkTry(node, expected);
		if (flow.kind == FlowKind::Value) return flow.type;
		report(ErrorCode::TryWithoutValue, node.position, "値を返さない try を、式の中で値として使っています");
		return ValueType::Unknown;
	}

	/// <summary>if 文または if 式を調べる。</summary>
	/// <param name="node">対象のノード。</param>
	/// <param name="isHead">else if の続きではなく、先頭の if かどうか。</param>
	/// <param name="expected">if の値を受け取る型。決まらない場合は None。</param>
	Flow checkIf(Node& node, bool isHead, Type expected)
	{
		const DepthGuard guard(depth_);
		Branches branches = checkCondition(*node.children[0]);
		state_ = std::move(branches.whenTrue);
		FlowState other = std::move(branches.whenFalse);
		Flow thenFlow = checkBody(*node.children[1], expected);
		Node* elseBody = node.children[2];
		if (!elseBody) {
			state_ = join(std::move(state_), std::move(other));
			if (thenFlow.kind != FlowKind::Value) return {};
			if (thenFlow.type != ValueType::Unknown) {
				report(ErrorCode::IfWithoutElse, node.position, "値を返す if には else が必要です");
			}
			return unknownIfValue(node);
		}

		const bool isElseIf = isIf(*elseBody);
		std::swap(state_, other);
		Flow elseFlow = isElseIf ? checkIf(*elseBody, false, expected) : checkBody(*elseBody, expected);
		state_ = join(std::move(state_), std::move(other));
		const FlowKind elseExit = isElseIf ? elseFlow.uniformExit : elseFlow.kind;
		// 分岐ごとに違う例外を送出することがあるので、throw だけは揃っていてもよい
		if (isExit(thenFlow.kind) && thenFlow.kind != FlowKind::Throw && thenFlow.kind == elseExit) {
			if (!isHead) return { FlowKind::None, ValueType::None, elseExit };
			report(ErrorCode::UniformIfExit, node.position,
				"if のすべての分岐が同じ文で終わっています。if の後に 1 つだけ書いてください");
			return unknownIfValue(node);
		}

		const bool thenHasValue = thenFlow.kind == FlowKind::Value;
		const bool elseHasValue = elseFlow.kind == FlowKind::Value;
		if (!thenHasValue && !elseHasValue) return {};
		if (thenHasValue != elseHasValue) {
			const Flow& valued = thenHasValue ? thenFlow : elseFlow;
			const Flow& other = thenHasValue ? elseFlow : thenFlow;
			if (!isExit(other.kind)) {
				if (valued.type != ValueType::Unknown) {
					report(ErrorCode::IfValueMissing, node.children[thenHasValue ? 2 : 1]->position,
						"if と else の一方だけが値を返しています");
				}
				return unknownIfValue(node);
			}
			node.type = valued.type;
			return { FlowKind::Value, node.type };
		}

		const bool isThenNull = isNullValue(*node.children[1]);
		const bool isElseNull = isNullValue(*elseBody);
		if (isThenNull != isElseNull) {
			// null の型は、もう片方の型に ? を付けたものにする
			Flow& nullFlow = isThenNull ? thenFlow : elseFlow;
			Type other = isThenNull ? elseFlow.type : thenFlow.type;
			if (canBeNullable(other) && nullFlow.type != ValueType::Unknown) {
				other.isNullable = true;
				setNullType(isThenNull ? *node.children[1] : *elseBody, other);
				nullFlow.type = other;
			}
		}
		const std::optional<Type> type = commonType(thenFlow.type, elseFlow.type);
		if (!type) {
			report(ErrorCode::IfTypeMismatch, node.position,
				"if の値の型 " + quoted(thenFlow.type) + " と else の値の型 " + quoted(elseFlow.type) + " を揃えられません");
			return unknownIfValue(node);
		}
		if (withoutNull(thenFlow.type) != withoutNull(elseFlow.type) && *type != ValueType::Unknown) {
			report(ErrorCode::IfTypeConverted, node.position, "if の値の型 " + quoted(thenFlow.type) + " と else の値の型 "
				+ quoted(elseFlow.type) + " が異なるため、" + quoted(*type) + " に変換して揃えます");
		}
		node.type = *type;
		valueNode(*node.children[1]).convertedType = *type;
		valueNode(*elseBody).convertedType = *type;
		return { FlowKind::Value, node.type };
	}

	/// <summary>値を返す if の本体または try ブロックで、値になるノードを返す。</summary>
	static Node& valueNode(Node& body)
	{
		return body.kind == NodeKind::Block ? *body.children.back() : body;
	}

	/// <summary>値が必ず null になる本体や式かどうかを返す。</summary>
	static bool isNullValue(Node& value)
	{
		Node& node = withoutParentheses(value);
		if (node.kind == NodeKind::Block) return !node.children.empty() && isNullValue(*node.children.back());
		if (isIf(node)) return node.children[2] && isNullValue(*node.children[1]) && isNullValue(*node.children[2]);
		if (node.kind == NodeKind::Try) return isNullValue(*node.children[0]);
		return node.kind == NodeKind::NullLiteral;
	}

	/// <summary>isNullValue が true を返した本体や式の、null の型を決め直す。</summary>
	static void setNullType(Node& value, Type type)
	{
		if (value.kind == NodeKind::Block) {
			setNullType(*value.children.back(), type);
			return;
		}
		value.type = type;
		value.convertedType = {};
		if (value.kind == NodeKind::Parenthesized) {
			setNullType(*value.children[0], type);
		} else if (isIf(value)) {
			setNullType(*value.children[1], type);
			setNullType(*value.children[2], type);
		} else if (value.kind == NodeKind::Try) {
			setNullType(*value.children[0], type);
		}
	}

	/// <summary>エラーのある if の結果を返す。後のエラーを抑えるため、型の分からない値とする。</summary>
	static Flow unknownIfValue(Node& node)
	{
		node.type = ValueType::Unknown;
		return { FlowKind::Value, ValueType::Unknown };
	}

	// ---- 所有権 ----

	/// <summary>オブジェクトまたは文字列の値と、それを受け取る側の組み合わせを調べる。ほかの型の値の場合は何もしない。</summary>
	void checkReceiver(Node& value, Receiver receiver)
	{
		std::vector<const Node*> blocks;
		checkReceiver(value, receiver, blocks);
	}

	/// <summary>オブジェクトまたは文字列の値と、それを受け取る側の組み合わせを調べる。</summary>
	/// <param name="value">値の式、または、値で終わるブロックや if。</param>
	/// <param name="receiver">受け取る側。</param>
	/// <param name="blocks">値が抜けるブロック。外側が先頭。</param>
	void checkReceiver(Node& value, Receiver receiver, std::vector<const Node*>& blocks)
	{
		Node& node = withoutParentheses(value);
		if (node.kind == NodeKind::Block) {
			if (node.children.empty()) return;
			blocks.push_back(&node);
			checkReceiver(*node.children.back(), receiver, blocks);
			blocks.pop_back();
			return;
		}
		if (!isOwnable(node.type)) return;
		const bool isOwnerReceiver = receiver == Receiver::OwnerVariable || receiver == Receiver::OwnerArgument || receiver == Receiver::OwnerReturn;
		switch (node.kind) {
		case NodeKind::Variable:
		case NodeKind::NullLiteral: // 所有権が無いので、どのようにも受け取れる
			return;
		case NodeKind::IfStatement:
		case NodeKind::IfExpression:
			// 途中の if は、else の無いブロックと同じように扱う
			blocks.push_back(nullptr);
			checkReceiver(*node.children[1], receiver, blocks);
			if (node.children[2]) checkReceiver(*node.children[2], receiver, blocks);
			blocks.pop_back();
			return;
		case NodeKind::Try:
			checkReceiver(*node.children[0], receiver, blocks);
			return;
		case NodeKind::New:
		case NodeKind::ArrayLiteral:
		case NodeKind::Move:
			if (!isOwnerReceiver) {
				report(ErrorCode::OwnershipNotReceived, node.position, isString(node.type) ? "文字列の所有権を、受け取る先がありません" : "オブジェクトの所有権を、受け取る先がありません");
			}
			return;
		case NodeKind::Binary:
			if (isOwnerReceiver) node.flags |= NodeFlagOwner;
			// 連結した文字列。ブロックの値にすると、受け取る側が使う前に破棄される
			if (receiver == Receiver::BorrowerVariable || receiver == Receiver::BorrowerReturn || (receiver == Receiver::Use && !blocks.empty())) {
				report(ErrorCode::OwnershipNotReceived, node.position, "連結した文字列の所有権を、受け取る先がありません");
			}
			return;
		case NodeKind::ComOperation:
			if (node.text == "adopt" || node.text == "addRef") {
				if (!isOwnerReceiver) {
					const bool isAdopt = node.text == "adopt";
					report(isAdopt ? ErrorCode::AdoptWithoutOwner : ErrorCode::OwnershipNotReceived, node.position,
						"'com." + node.text + "' の結果は COM 参照を所有するので、所有権付きの変数・引数・戻り値で受け取る必要があります");
				}
				return;
			}
			break;
		case NodeKind::Call:
		case NodeKind::Substring:
			if (const Node* const function = node.kind == NodeKind::Call ? withoutParentheses(*node.children[0]).declaration : nullptr; node.kind == NodeKind::Substring || (function && function->has(NodeFlagOwner))) {
				// ブロックの値にすると、受け取る側が使う前に破棄される
				if (isOwnerReceiver || receiver == Receiver::BorrowerVariable || receiver == Receiver::BorrowerReturn
					|| (receiver == Receiver::Use && !blocks.empty())) {
					report(ErrorCode::OwnedResultWithoutMove, node.position, "'" + (function ? function->text : node.text) + "' の戻り値の所有権を受け取るには、名前の直前に '$' が必要です");
				}
				return;
			}
			break;
		case NodeKind::Name:
		case NodeKind::Member:
			if (node.declaration->has(NodeFlagOwner)) {
				checkOwnerValue(node, receiver, blocks);
				return;
			}
			break;
		case NodeKind::Index:
			if (!isOwnerElement(node)) break;
			checkElementValue(node, receiver);
			return;
		case NodeKind::Cast:
			// 変換しても、同じオブジェクトを指す。オブジェクトを生成する式は castType で報告済み
			if (isOwnerReceiver) break;
			if (Node& operand = withoutParentheses(*node.children[1]); operand.kind != NodeKind::New && operand.kind != NodeKind::Move) {
				checkReceiver(operand, receiver, blocks);
			}
			return;
		default:
			break;
		}
		if (isOwnerReceiver) {
			report(ErrorCode::MoveFromBorrower, node.position, "所有権を持たない参照から、所有権を渡すことはできません");
		}
	}

	/// <summary>所有者を $ を付けずに書いた値と、それを受け取る側の組み合わせを調べる。</summary>
	void checkOwnerValue(const Node& node, Receiver receiver, const std::vector<const Node*>& blocks)
	{
		const std::string name = "'" + node.text + "'";
		switch (receiver) {
		case Receiver::OwnerVariable:
			report(ErrorCode::AssignmentWithoutMove, node.position, "所有者 " + name + " から別の所有者へ所有権を移すには、名前の直前に '$' が必要です");
			return;
		case Receiver::OwnerArgument:
			report(ErrorCode::ArgumentWithoutMove, node.position, "引数に所有者 " + name + " の所有権を渡すには、名前の直前に '$' が必要です");
			return;
		case Receiver::OwnerReturn:
			report(ErrorCode::ReturnWithoutMove, node.position, "所有者 " + name + " の所有権を返すには、名前の直前に '$' が必要です");
			return;
		case Receiver::None:
			return;
		case Receiver::BorrowerVariable:
		case Receiver::BorrowerReturn:
		case Receiver::Use:
			break;
		}
		const Node& declaration = *node.declaration;
		if (isProperty(declaration)) return;
		const bool leaves = receiver == Receiver::BorrowerReturn || std::any_of(blocks.begin(), blocks.end(), [&](const Node* block) {
			return block && std::find(block->children.begin(), block->children.end(), &declaration) != block->children.end();
		});
		if (leaves) {
			report(ErrorCode::OwnerLeavesScope, node.position, "所有者 " + name + (isString(node.type) ? " の文字列は" : " のオブジェクトは") + "、有効範囲を抜けるときに破棄されるので、値として返せません");
		}
	}

	/// <summary>配列の要素が、値を所有しているかどうかを返す。オブジェクトの場合は、必ず所有している。</summary>
	/// <param name="index">Index のノード。型は決まっていること。</param>
	static bool isOwnerElement(const Node& index)
	{
		const Type array = index.children[0]->type;
		return array.kind == ValueType::Array && elementOf(array).has(NodeFlagOwner);
	}

	/// <summary>オブジェクトまたは文字列を所有する配列の要素と、それを受け取る側の組み合わせを調べる。要素から所有権を移すことはできない。</summary>
	void checkElementValue(const Node& node, Receiver receiver)
	{
		const ErrorCode code = receiver == Receiver::OwnerVariable ? ErrorCode::AssignmentWithoutMove
			: receiver == Receiver::OwnerArgument ? ErrorCode::ArgumentWithoutMove : ErrorCode::ReturnWithoutMove;
		if (receiver == Receiver::OwnerVariable || receiver == Receiver::OwnerArgument || receiver == Receiver::OwnerReturn) {
			report(code, node.position, std::string(isString(node.type) ? "文字列" : "オブジェクト") + "は配列の要素が所有しているので、別の所有者へは渡せません");
		}
	}

	/// <summary>「$x」または「$f()」の型を返す。</summary>
	Type moveType(Node& node)
	{
		Node& operand = *node.children[0];
		if (operand.kind == NodeKind::ComOperation || isComOperationCall(operand)) {
			checkExpression(operand);
			report(ErrorCode::MoveFromBorrower, node.namePosition, "'com." + operand.text + "' の前に '$' は書けません。所有権を渡す操作の結果は、そのまま所有者で受け取れます");
			return ValueType::Unknown;
		}
		const bool isCall = operand.kind == NodeKind::Call;
		const Node& target = isCall ? withoutParentheses(*operand.children[0]) : operand;
		// 「o.$make()」の場合は、式の先頭と $ の位置が違う
		const bool isAtHead = node.position.offset == node.namePosition.offset;
		const bool isElement = operand.kind == NodeKind::Index;
		const bool isMisplaced = !isElement && target.kind != NodeKind::Name && (target.kind != NodeKind::Member || isAtHead);
		if (isMisplaced) {
			report(ErrorCode::OwnedResultWithoutMove, node.namePosition, "'$' は、所有権を移す変数や関数の、最後の名前の直前に書きます");
		}
		const Type type = isCall ? checkExpression(operand) : checkValue(operand);
		if (isElement && type != ValueType::Unknown) {
			const bool isOwner = isOwnerElement(operand);
			report(isOwner ? ErrorCode::MoveFromProperty : isOwnable(type) ? ErrorCode::MoveFromBorrower : ErrorCode::OwnerOfNonClass, node.namePosition,
				isOwner ? "配列の要素から所有権を移すことはできません" : isOwnable(type) ? "配列の要素は所有権を持っていません"
				: "要素の型 " + quoted(type) + " はオブジェクトでも文字列でもないので、'$' は付けられません");
			return ValueType::Unknown;
		}
		if (type == ValueType::Unknown || isMisplaced) return ValueType::Unknown;
		if (operand.kind == NodeKind::Substring) return type;
		if (!isCall && !isOwnable(type)) {
			report(ErrorCode::OwnerOfNonClass, node.namePosition, "'" + target.text + "' の型 " + quoted(type) + " はオブジェクトでも文字列でもないので、'$' は付けられません");
			return ValueType::Unknown;
		}
		const Node& declaration = *target.declaration;
		if (isCall) {
			if (declaration.has(NodeFlagOwner)) return type;
			report(ErrorCode::MoveFromBorrower, node.namePosition, "'" + declaration.text + "' は、所有権を渡す関数ではありません");
			return ValueType::Unknown;
		}
		if (!declaration.has(NodeFlagOwner)) {
			report(ErrorCode::MoveFromBorrower, node.namePosition, "'" + target.text + "' は所有権を持っていません");
			return type;
		}
		if (isProperty(declaration) && (body_ != BodyKind::Destructor || !isSelfAccess(target) || !isOwnMember(declaration) || declaration.has(NodeFlagStatic))) {
			report(ErrorCode::MoveFromProperty, node.namePosition, "プロパティ '" + target.text + "' の所有権を移せるのは、自分のクラスのデストラクタの中だけです");
			return type;
		}
		const Local* const local = isProperty(declaration) ? nullptr : findLocal(target.text);
		moveOwner(declaration, { node.namePosition, local ? local->scope : 0 });
		return type;
	}

	/// <summary>所有者を、所有権を移した状態にする。try の中では、移したことを catch と finally のために記録する。</summary>
	/// <param name="declaration">変数・引数・プロパティ・Catch。</param>
	/// <param name="item">移した位置と、変数の有効範囲。</param>
	void moveOwner(const Node& declaration, const Unusable& item)
	{
		state_.items.insert_or_assign(&declaration, item);
		if (!moves_.empty() && state_.isReachable) moves_.back().insert_or_assign(&declaration, item);
	}

	/// <summary>メッセージに書く、所有者の名前を返す。</summary>
	static std::string ownerName(const Node& declaration)
	{
		return declaration.text.empty() ? "捕捉した例外" : "'" + declaration.text + "'";
	}

	/// <summary>プロパティまたはメソッドの参照が、自己アクセスかどうかを返す。</summary>
	/// <param name="node">Name または Member のノード。</param>
	static bool isSelfAccess(const Node& node)
	{
		return node.kind == NodeKind::Name || withoutParentheses(*node.children[0]).kind == NodeKind::This;
	}

	/// <summary>調べている本体を持つクラスが宣言したメンバーかどうかを返す。基底クラスのメンバーの場合は false。</summary>
	bool isOwnMember(const Node& member) const
	{
		return memberClasses_.at(&member) == class_;
	}

	/// <summary>new() の型を返す。</summary>
	Type newType(Node& node, Type expected)
	{
		expected = withoutNull(expected);
		if (expected.kind == ValueType::Class) {
			selectConstructor(node, *expected.declaration);
			return expected;
		}
		if (expected.kind == ValueType::Array) {
			if (node.children.empty()) return expected; // 要素のない配列
			checkElementCount(node);
			selectElementConstructor(node, elementOf(expected).type);
			return expected;
		}
		if (isString(expected)) {
			checkStringSource(node, expected);
			return expected;
		}
		if (expected == ValueType::None) {
			report(ErrorCode::OwnershipNotReceived, node.position, "new() で生成したオブジェクトの所有権を、受け取る先がありません");
		} else if (expected != ValueType::Unknown) {
			report(ErrorCode::AssignmentTypeMismatch, node.position, "受け取り先の型 " + quoted(expected) + " はクラスでも配列でも文字列でもないので、new() で生成できません");
		}
		for (Node* argument : node.children) checkValue(*argument, ValueType::Unknown);
		return ValueType::Unknown;
	}

	/// <summary>文字列を作る new() の引数を調べる。</summary>
	/// <param name="node">New のノード。</param>
	/// <param name="expected">作る文字列の型。</param>
	void checkStringSource(Node& node, Type expected)
	{
		std::vector<Node*>& arguments = node.children;
		const auto check = [&](Node& argument) {
			// 受け取る型が決まらない式は使えない
			return checkValue(argument, withoutParentheses(argument).kind == NodeKind::NullLiteral ? ValueType::Unknown : ValueType::None);
		};
		const auto isNull = [](Node* argument) { return withoutParentheses(*argument).kind == NodeKind::NullLiteral; };
		bool isValid = (arguments.size() == 1 || arguments.size() == 2) && std::none_of(arguments.begin(), arguments.end(), isNull);
		for (size_t i = 0; i < arguments.size(); ++i) {
			Node& argument = *arguments[i];
			const Type type = check(argument);
			checkReceiver(argument, Receiver::Use);
			const Type target = i != 0 ? ValueType::Int64 : arguments.size() == 1 && isString(type) ? expected : ValueType::Handle;
			if (!canConvert(type, target)) isValid = false;
			argument.convertedType = target;
		}
		if (!isValid) {
			report(ErrorCode::ConstructorNotFound, node.position, "文字列を作る new() に指定できるのは、" + quoted(expected) + " の値 1 つか、handle と、int64 へ暗黙的に変換できる長さだけです。長さは省略できます");
		}
	}

	/// <summary>配列を作る new(要素数) の引数を調べる。</summary>
	void checkElementCount(Node& node)
	{
		const Type expected = node.children.size() == 1 ? ValueType::Int64 : ValueType::Unknown;
		bool isValid = node.children.size() == 1;
		for (Node* argument : node.children) {
			isValid = canConvert(checkValue(*argument, expected), ValueType::Int64) && isValid;
			argument->convertedType = ValueType::Int64;
		}
		if (!isValid) {
			report(ErrorCode::ConstructorNotFound, node.position, "配列を作る new() に指定できるのは、int64 へ暗黙的に変換できる要素数 1 つだけです");
		}
	}

	/// <summary>配列を作る new(要素数) が、要素ごとに呼び出すコンストラクタを決める。</summary>
	/// <param name="node">New のノード。</param>
	/// <param name="element">要素の型。</param>
	void selectElementConstructor(Node& node, Type element)
	{
		if (element.isNullable) return; // 要素は null
		if (element.kind == ValueType::Interface) {
			report(ErrorCode::ConstructorNotFound, node.position, "要素が" + quotedObject(element) + " の配列は、生成するクラスが決まらないので、new(要素数) では作れません");
			return;
		}
		if (element.kind != ValueType::Class) return;
		const std::vector<const Definition*>& constructors = classes_.at(element.declaration).constructors;
		if (constructors.empty()) return; // コンストラクタを省略したクラス
		const auto found = std::find_if(constructors.begin(), constructors.end(), [](const Definition* constructor) { return constructor->parameters.empty(); });
		if (found == constructors.end()) {
			report(ErrorCode::ConstructorNotFound, node.position, quotedObject(element) + " に引数なしのコンストラクタがないので、配列を new(要素数) では作れません");
		} else if (!canAccess(*(*found)->node, *element.declaration, element.declaration, false)) {
			reportInaccessibleMember(node.position, *(*found)->node);
		} else {
			node.declaration = (*found)->node;
		}
	}

	/// <summary>基底クラスのコンストラクタの呼び出しを調べる。</summary>
	/// <param name="owner">派生クラス。</param>
	/// <param name="initializer">BaseInitializer。省略している場合は nullptr。</param>
	/// <param name="position">省略している場合に、エラーを報告する位置。</param>
	void checkBaseConstructor(const Node& owner, Node* initializer, const SourcePosition& position)
	{
		const Node* const base = baseClassOf(owner);
		if (initializer && base) {
			selectConstructor(*initializer, *base, true);
			return;
		}
		if (initializer) {
			for (Node* argument : initializer->children) checkValue(*argument, ValueType::Unknown);
			// 継承元の誤りは報告済み
			if (!baseTypeOf(owner)) {
				report(ErrorCode::BaseConstructorNotFound, initializer->position, "クラス '" + owner.text + "' には基底クラスがないので、base(...) は使えません");
			}
			return;
		}
		if (!base) return;
		const std::vector<const Definition*>& constructors = classes_.at(base).constructors;
		if (constructors.empty()) return;
		const auto found = std::find_if(constructors.begin(), constructors.end(), [](const Definition* constructor) { return constructor->parameters.empty(); });
		if (found == constructors.end()) {
			report(ErrorCode::BaseConstructorNotFound, position, "基底クラス '" + base->text + "' に引数なしのコンストラクタがないので、base(...) で引数を渡してください");
		} else if (!canAccess(*(*found)->node, *base, nullptr, true)) {
			reportInaccessibleMember(position, *(*found)->node);
		}
	}

	/// <summary>new() または base(...) の引数を調べ、呼び出すコンストラクタを決める。</summary>
	/// <param name="node">New または BaseInitializer。</param>
	/// <param name="owner">コンストラクタを持つクラス。</param>
	/// <param name="isBase">base(...) かどうか。</param>
	void selectConstructor(Node& node, const Node& owner, bool isBase = false)
	{
		const size_t count = node.children.size();
		std::vector<const Definition*> candidates;
		const std::vector<const Definition*>& constructors = classes_.at(&owner).constructors;
		std::copy_if(constructors.begin(), constructors.end(), std::back_inserter(candidates),
			[&](const Definition* constructor) { return constructor->parameters.size() == count; });

		std::vector<Type> types;
		for (size_t i = 0; i < count; ++i) {
			Node& argument = *node.children[i];
			const Type expected = argumentTypeOf(argument, candidates, i);
			const Type type = checkValue(argument, expected);
			// 1 つに決まらないことを報告した addressof は、型が分からないものとして扱い、重ねて報告しない
			const bool isAmbiguous = expected == ValueType::Unknown && !candidates.empty() && withoutParentheses(argument).kind == NodeKind::AddressOf;
			types.push_back(isAmbiguous ? Type(ValueType::Unknown) : type);
		}
		if (constructors.empty() && count == 0) return; // コンストラクタを省略したクラス
		const bool isKnown = std::find(types.begin(), types.end(), Type(ValueType::Unknown)) == types.end();
		const auto exact = std::find_if(candidates.begin(), candidates.end(), [&](const Definition* constructor) { return constructor->parameters == types; });
		const Definition* selected = exact == candidates.end() ? nullptr : *exact;
		if (!selected) {
			std::erase_if(candidates, [&](const Definition* constructor) {
				return !std::equal(types.begin(), types.end(), constructor->parameters.begin(), canConvert);
			});
			if (candidates.size() != 1) {
				if (!isKnown) return;
				report(!candidates.empty() ? ErrorCode::AmbiguousConstructor : isBase ? ErrorCode::BaseConstructorNotFound : ErrorCode::ConstructorNotFound, node.position,
					"クラス '" + owner.text + (candidates.empty() ? "' に、この引数を受け付けるコンストラクタがありません" : "' の、この引数を受け付けるコンストラクタを 1 つに決められません"));
				return;
			}
			selected = candidates.front();
		}
		if (reportMissingLibrary(node, *selected)) return;
		if (!canAccess(*selected->node, owner, &owner, isBase)) {
			reportInaccessibleMember(node.position, *selected->node);
			return;
		}
		node.declaration = selected->node;
		for (size_t i = 0; i < count; ++i) checkArgument(*node.children[i], *selected, i);
	}

	/// <summary>コンストラクタの引数を受け取る型を返す。決まらない場合は None。</summary>
	Type argumentTypeOf(Node& argument, const std::vector<const Definition*>& candidates, size_t index)
	{
		const NodeKind kind = withoutParentheses(argument).kind;
		const bool isStructure = kind == NodeKind::StructInitializer;
		// 受け取る型が決まらないと、型が決まらない式かどうか
		const bool needsType = isStructure || kind == NodeKind::New || kind == NodeKind::ArrayLiteral || kind == NodeKind::NullLiteral || kind == NodeKind::AddressOf;
		const Definition* const addressed = kind == NodeKind::AddressOf ? findAddressedFunction(*withoutParentheses(argument).children[0]) : nullptr;
		if (candidates.empty()) return ValueType::Unknown;
		Type result = candidates.front()->parameters[index];
		if (candidates.size() == 1) return result;
		// 受け取る型によって意味が決まる式の場合は、使える型が 1 つだけのときに、それを使う
		result = {};
		for (const Definition* candidate : candidates) {
			const Type type = candidate->parameters[index];
			const bool isUsable = isStructure ? type.kind == ValueType::Struct
				: kind == NodeKind::NullLiteral ? acceptsNull(type)
				: kind == NodeKind::AddressOf ? addressed && isFunctionPointer(type) && hasSameSignature(*addressed, *functionPointers_.at(type.declaration))
				: (type.kind == ValueType::Array || (type.kind == ValueType::Class && kind != NodeKind::ArrayLiteral)
					|| (isString(type) && kind == NodeKind::New && candidate->node->children[0]->children[index]->has(NodeFlagOwner)));
			if (!isUsable || type == result) continue;
			if (result != ValueType::None) {
				if (!needsType) return {};
				report(ErrorCode::AmbiguousConstructor, argument.position, "引数の型が決まらないので、コンストラクタを 1 つに決められません");
				return ValueType::Unknown;
			}
			result = type;
		}
		return result;
	}

	/// <summary>型の合っている引数の、暗黙変換と所有権を調べる。</summary>
	void checkArgument(Node& argument, const Definition& function, size_t index)
	{
		argument.convertedType = function.parameters[index];
		const Node& parameter = *function.node->children[0]->children[index];
		checkReceiver(argument, parameter.has(NodeFlagOwner) ? Receiver::OwnerArgument : Receiver::Use);
	}

	// ---- クラスのメンバー ----

	/// <summary>クラスのメンバーを、派生クラスから順に、基底クラスも含めて名前で探す。インタフェースの場合は、継承元も含めて探す。無い場合は nullptr。</summary>
	const Node* findMember(const Node& owner, std::string_view name) const
	{
		if (isInterface(owner)) {
			std::vector<const Node*> interfaces = interfacesOf(owner);
			interfaces.insert(interfaces.begin(), &owner);
			for (const Node* item : interfaces) {
				const auto& members = classes_.at(item).members;
				if (const auto found = members.find(name); found != members.end()) return found->second;
			}
			return nullptr;
		}
		for (const Node* current = &owner; current; current = baseClassOf(*current)) {
			const auto& members = classes_.at(current).members;
			if (const auto found = members.find(name); found != members.end()) return found->second;
		}
		return nullptr;
	}

	/// <summary>調べている本体から、修飾なしで参照できるメンバーを探す。無い場合は nullptr。</summary>
	const Node* findOwnMember(std::string_view name) const
	{
		return class_ ? findMember(*class_, name) : nullptr;
	}

	/// <summary>メンバーを参照できるかどうかを返す（syntax.md の「7.1 参照できる範囲」）。</summary>
	/// <param name="member">メンバーまたは Setter。</param>
	/// <param name="owner">メンバーを宣言したクラスまたはインタフェース。</param>
	/// <param name="object">メンバーを参照する式の左側の、オブジェクトのクラスまたはクラス名のクラス。自己アクセスの場合は使わない。</param>
	/// <param name="isSelf">自己アクセスかどうか。</param>
	bool canAccess(const Node& member, const Node& owner, const Node* object, bool isSelf) const
	{
		const bool isSameUnit = owner.kind == NodeKind::Class || owner.kind == NodeKind::Interface || owner.kind == NodeKind::ComInterface;
		uint32_t column = isSameUnit ? 4 : 7;
		if (class_ == &owner) {
			column = isSelf ? 0 : 1;
		} else if (class_ && isSameOrDerived(*class_, owner) && (isSelf || (object && isSameOrDerived(*object, *class_)))) {
			column = (isSameUnit ? 2 : 5) + (isSelf ? 0 : 1);
		}
		return (accessRange(member.access) & 0x80U >> column) != 0;
	}

	/// <summary>メソッドなどのメンバーを、値を通して使える型かどうかを返す。</summary>
	static bool hasMembers(Type type)
	{
		return isClassOrInterface(type) || type.kind == ValueType::ComInterface;
	}

	/// <summary>メンバーを参照する式の左側の、オブジェクトのクラスまたはクラス名のクラスを返す。</summary>
	/// <param name="node">Name または Member のノード。左側は調べ終わっていること。</param>
	const Node* objectClassOf(const Node& node) const
	{
		if (node.kind == NodeKind::Name) return class_;
		const Node& object = withoutParentheses(*node.children[0]);
		return hasMembers(object.type) ? object.type.declaration : object.declaration;
	}

	/// <summary>参照できないメンバーを使っていることを報告する。</summary>
	void reportInaccessibleMember(const SourcePosition& position, const Node& member)
	{
		report(ErrorCode::InaccessibleName, position, "'" + member.text + "' は、アクセス修飾子によって、ここからは参照できません");
	}

	/// <summary>インスタンスのメンバーまたは this を使える本体かどうかを調べる。使えない場合は報告する。</summary>
	/// <returns>使える場合は true。</returns>
	bool requireInstance(const Node& node)
	{
		const bool isThis = node.kind == NodeKind::This;
		const std::string name = isThis ? "this" : "インスタンスのメンバー '" + node.text + "'";
		switch (body_) {
		case BodyKind::Method:
		case BodyKind::Constructor:
		case BodyKind::Destructor:
			return true;
		case BodyKind::Initializer:
			report(ErrorCode::InstanceInInitializer, node.position, "プロパティの初期値の中で、" + name + " は使えません");
			break;
		case BodyKind::BaseInitializer:
			report(ErrorCode::InstanceInInitializer, node.position, "base(...) の引数の中で、" + name + " は使えません");
			break;
		case BodyKind::StaticInitializer:
			report(ErrorCode::InvalidStaticInitializer, node.position, "静的プロパティの初期値の中で、" + name + " は使えません");
			break;
		case BodyKind::StaticAccessor:
			report(isThis ? ErrorCode::ThisOutsideMethod : ErrorCode::StaticAccessorUsesInstance, node.position, "静的プロパティの get と set の中で、" + name + " は使えません");
			break;
		case BodyKind::Function:
		case BodyKind::ClassFunction:
			report(ErrorCode::ThisOutsideMethod, node.position, "関数（func）の中で、" + name + " は使えません");
			break;
		}
		return false;
	}

	/// <summary>コンストラクタで、すべてのプロパティを初期化した後であることを調べる。</summary>
	void requireInitialized(const Node& node, const std::string& name)
	{
		if (body_ != BodyKind::Constructor || !state_.isReachable) return;
		if (std::none_of(state_.items.begin(), state_.items.end(), [](const auto& item) { return isProperty(*item.first); })) return;
		report(ErrorCode::UsedBeforeInitialization, node.position, "すべてのプロパティを初期化する前に、" + name + " は使えません");
	}

	/// <summary>クラスのメンバーの使用箇所を調べる。</summary>
	/// <param name="node">Name または Member のノード。</param>
	/// <param name="member">node が指すメンバー。</param>
	/// <param name="isSelf">自己アクセスかどうか。</param>
	/// <returns>メンバー。使えない場合は空。</returns>
	Resolved useMember(Node& node, const Node& member, bool isSelf)
	{
		const bool isInstance = isInstanceMember(member);
		const uint32_t modifiers = (isInstance ? TokenModifierNone : TokenModifierStatic) | (member.has(NodeFlagReadonly) ? TokenModifierReadonly : TokenModifierNone);
		classify(node, isProperty(member) ? TokenKind::Property : isInstance ? TokenKind::Method : TokenKind::Function,
			isProperty(member) ? modifiers : TokenModifierNone);
		if (!canAccess(member, *memberClasses_.at(&member), objectClassOf(node), isSelf)) {
			reportInaccessibleMember(node.namePosition, member);
			return {};
		}
		if (isSelf && isInstance && !requireInstance(node)) return {};
		node.declaration = &member;
		if (!isProperty(member)) {
			const Definition& definition = *methods_.at(&member);
			if (reportMissingLibrary(node, definition)) return {};
			if (isSelf && isInstance) requireInitialized(node, "メソッド '" + member.text + "'");
			return { nullptr, &definition, {} };
		}
		if (const std::string_view missing = member.kind == NodeKind::ReferenceProperty ? missingLibraryOf(*member.children[0]) : std::string_view(); !missing.empty()) {
			reportMissingLibrary(node, member.text, missing);
			return {};
		}
		if (isSelf && isInstance) checkPropertyState(node, member);
		return { nullptr, nullptr, member.type };
	}

	/// <summary>自分のプロパティが、初期化も所有権の移動も終わっていない状態で使われていないことを調べる。</summary>
	void checkPropertyState(const Node& node, const Node& property)
	{
		if (property.has(NodeFlagAccessor)) {
			requireInitialized(node, "アクセサ付きプロパティ '" + property.text + "'");
			return;
		}
		if (!state_.isReachable || !state_.items.contains(&property)) return;
		if (body_ != BodyKind::Constructor) {
			reportUsedAfterMove(node);
		} else if (&node != initializationTarget_) {
			report(ErrorCode::UsedBeforeInitialization, node.position, "プロパティ '" + property.text + "' を、初期化する前に使っています");
		}
	}

	/// <summary>所有権を移した後の変数を使っていることを報告する。</summary>
	void reportUsedAfterMove(const Node& node)
	{
		report(ErrorCode::UsedAfterMove, node.position, "'" + node.text + "' は、所有権を移した後なので使えません");
	}

	/// <summary>this の型を返す。使えない場合は報告し、Unknown を返す。</summary>
	Type thisType(Node& node)
	{
		return requireInstance(node) ? Type(ValueType::Class, *class_) : ValueType::Unknown;
	}

	// ---- 名前 ----

	/// <summary>宣言済みの変数または引数を、内側の有効範囲から順に探す。</summary>
	const Local* findLocal(std::string_view name) const
	{
		for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
			if (const auto found = scope->locals.find(name); found != scope->locals.end()) return &found->second;
		}
		return nullptr;
	}

	/// <summary>参照する DLL の、パッケージの中の public な定義を探す。</summary>
	const ReferencedDefinition* findReferenced(std::string_view packageName, std::string_view name) const
	{
		const auto package = referencedPackages_.find(packageName);
		if (package == referencedPackages_.end()) return nullptr;
		const auto definition = package->second.find(name);
		return definition == package->second.end() ? nullptr : &definition->second;
	}

	/// <summary>パッケージの中の定義を探す。</summary>
	DefinitionMatch findDefinition(std::string_view packageName, std::string_view name) const
	{
		// 標準ライブラリの意味は、利用者の定義によって変わらない
		const bool isLibrary = sources_[sourceIndex_].isBuiltin;
		if (const auto package = packages_.find(packageName); package != packages_.end()) {
			if (const auto definition = package->second.find(name); definition != package->second.end()) {
				const bool isBuiltin = sources_[definition->second->sourceIndex].isBuiltin;
				if (isLibrary && !isBuiltin) return {};
				// ソースと DLL の両方にある場合は、重複を報告済みなので、ソースの定義を使う。標準ライブラリと DLL の場合は、決められない
				return { definition->second, isBuiltin && !isLibrary && findReferenced(packageName, name) };
			}
		}
		if (isLibrary) return {};
		const ReferencedDefinition* const referenced = findReferenced(packageName, name);
		return referenced ? DefinitionMatch{ referenced->definition, referenced->isAmbiguous } : DefinitionMatch{};
	}

	/// <summary>参照する DLL の、パッケージの中に internal な定義があるかどうかを返す。</summary>
	bool isInternalOfReference(std::string_view packageName, std::string_view name) const
	{
		return std::any_of(references_.begin(), references_.end(), [&](const Reference& reference) {
			const auto package = reference.internals.find(packageName);
			return package != reference.internals.end() && package->second.contains(name);
		});
	}

	/// <summary>現在のソースから修飾なしで見える定義を探す。</summary>
	DefinitionMatch findVisible(std::string_view name) const
	{
		DefinitionMatch found;
		for (const std::string_view packageName : visiblePackages_[sourceIndex_]) {
			const DefinitionMatch match = findDefinition(packageName, name);
			if (!match.definition) continue;
			if (found.definition || match.isAmbiguous) return { match.definition, true };
			found = match;
		}
		return found;
	}

	/// <summary>現在のソースから見えるパッケージに、参照する DLL の internal な定義があるかどうかを返す。</summary>
	bool isInternalOfVisible(std::string_view name) const
	{
		const std::vector<std::string_view>& packages = visiblePackages_[sourceIndex_];
		return std::any_of(packages.begin(), packages.end(), [&](std::string_view packageName) { return isInternalOfReference(packageName, name); });
	}

	/// <summary>定義を使うために必要な DLL を参照していない場合に、報告する。</summary>
	/// <returns>報告した場合は true。</returns>
	bool reportMissingLibrary(const Node& node, const Definition& definition)
	{
		if (definition.missingLibrary.empty()) return false;
		reportMissingLibrary(node, definition.node->text, definition.missingLibrary);
		return true;
	}

	/// <summary>名前の指すものを使うために必要な DLL を、参照していないことを報告する。</summary>
	void reportMissingLibrary(const Node& node, const std::string& name, std::string_view library)
	{
		report(ErrorCode::MissingReference, node.position, "'" + name + "' が使う型を決められません。"
			+ (library == unknownLibrary ? "参照する DLL どうしの宣言が合っていません" : "DLL '" + std::string(library) + "' を -r で指定してください"));
	}

	/// <summary>定義の使用箇所のトークンに種類を付ける。</summary>
	void classifyDefinition(const Node& node, const Definition& definition)
	{
		classify(node, isFunction(definition) ? TokenKind::Function : typeTokenKind(*definition.node));
	}

	/// <summary>候補が複数あり、名前が指すものを決められないことを報告する。</summary>
	void reportAmbiguous(const Node& node, const std::string& name)
	{
		report(ErrorCode::AmbiguousName, node.position, "'" + name + "' の定義が複数のパッケージまたは DLL にあり、どれを指すか決められません");
	}

	/// <summary>参照する DLL の internal な定義を使っていることを報告する。</summary>
	void reportInaccessible(const Node& node, const std::string& name)
	{
		report(ErrorCode::InaccessibleName, node.position, "'" + name + "' は、参照する DLL の internal な定義なので使えません");
	}

	/// <summary>変数または引数の使用箇所のトークンに種類を付ける。</summary>
	void classifyLocal(const Node& node, const Local& local)
	{
		classify(node, local.isParameter ? TokenKind::Parameter : TokenKind::Variable,
			local.isConst ? TokenModifierReadonly : TokenModifierNone);
	}

	/// <summary>修飾の無い名前が指すものを探す。</summary>
	Resolved resolveName(Node& node)
	{
		if (const Local* local = findLocal(node.text)) {
			classifyLocal(node, *local);
			node.declaration = local->declaration;
			if (state_.isReachable && state_.items.contains(local->declaration)) reportUsedAfterMove(node);
			return { local, nullptr, {} };
		}
		if (const Node* const member = findOwnMember(node.text)) return useMember(node, *member, true);

		const DefinitionMatch match = findVisible(node.text);
		if (match.isAmbiguous) {
			reportAmbiguous(node, node.text);
			return {};
		}
		if (match.definition) {
			if (reportMissingLibrary(node, *match.definition)) return {};
			classifyDefinition(node, *match.definition);
			node.declaration = match.definition->node;
			return { nullptr, match.definition, {} };
		}

		const bool isDeclaredLater = std::any_of(scopes_.begin(), scopes_.end(),
			[&](const Scope& scope) { return scope.all.contains(node.text); });
		if (isDeclaredLater) {
			report(ErrorCode::UsedBeforeDeclaration, node.position, "変数 '" + node.text + "' を宣言より前で使っています");
		} else if (isInternalOfVisible(node.text)) {
			reportInaccessible(node, node.text);
		} else {
			report(ErrorCode::NameNotFound, node.position, "'" + node.text + "' が見つかりません");
		}
		return {};
	}

	/// <summary>「a.b.c」の形の名前が指すものを探す。</summary>
	Resolved resolveMember(Node& node)
	{
		std::vector<Node*> members;
		Node* base = &node;
		while (base->kind == NodeKind::Member) {
			members.push_back(base);
			base = base->children[0];
		}

		if (base->kind != NodeKind::Name || findLocal(base->text) || findOwnMember(base->text)) return resolveFields(*base, members);

		std::string packageName = base->text;
		std::string enumPackageName;
		// 「クラス名.メンバー」と「パッケージ名.クラス名.メンバー」。後ろに、メンバーの値のメンバーが続いてもよい
		DefinitionMatch classMatch = findVisible(base->text);
		if (classMatch.definition && !isClass(*classMatch.definition->node)) classMatch = {};
		size_t classMember = members.size() - 1; // members の中での、クラスのメンバーの番号
		for (size_t i = members.size() - 1; i > 0; --i) {
			if (i == 1) enumPackageName = packageName;
			if (const DefinitionMatch found = findDefinition(packageName, members[i]->text); found.definition && isClass(*found.definition->node)) {
				classMatch = { found.definition, found.isAmbiguous || classMatch.definition };
				classMember = i - 1;
			}
			packageName += '.';
			packageName += members[i]->text;
		}
		const DefinitionMatch match = findDefinition(packageName, node.text);
		// 「列挙名.メンバー」と「パッケージ名.列挙名.メンバー」
		Node& enumName = *node.children[0];
		const bool isQualifiedEnum = members.size() > 1;
		const DefinitionMatch enumMatch = isQualifiedEnum ? findDefinition(enumPackageName, enumName.text) : findVisible(enumName.text);
		const bool hasEnum = enumMatch.definition && (enumMatch.isAmbiguous || isEnum(*enumMatch.definition->node));
		const std::string name = packageName + "." + node.text;
		if (match.isAmbiguous || (hasEnum && (match.definition || enumMatch.isAmbiguous))
			|| (classMatch.definition && (match.definition || hasEnum || classMatch.isAmbiguous))) {
			reportAmbiguous(node, name);
			return {};
		}
		const auto classifyPackage = [&](size_t end) {
			classify(*base, TokenKind::Package);
			for (size_t i = members.size() - 1; i > end; --i) {
				classify(*members[i], TokenKind::Package);
			}
		};
		if (hasEnum) {
			if (reportMissingLibrary(node, *enumMatch.definition)) return {};
			if (isQualifiedEnum) classifyPackage(1);
			classify(enumName, TokenKind::Enum);
			const Node* const member = findEnumMember(*enumMatch.definition->node, node.text);
			if (!member) {
				report(ErrorCode::NameNotFound, node.namePosition, "列挙 '" + enumName.text + "' にメンバー '" + node.text + "' はありません");
				return {};
			}
			classify(node, TokenKind::EnumMember, TokenModifierReadonly);
			node.declaration = member;
			return { nullptr, nullptr, member->type };
		}
		if (classMatch.definition) {
			if (classMember + 1 < members.size()) classifyPackage(classMember + 1);
			return resolveClassMember(*classMatch.definition->node, members, classMember);
		}
		if (!match.definition) {
			if (isInternalOfReference(packageName, node.text)) {
				reportInaccessible(node, name);
			} else if (isQualifiedEnum ? isInternalOfReference(enumPackageName, enumName.text) : isInternalOfVisible(enumName.text)) {
				reportInaccessible(node, isQualifiedEnum ? packageName : enumName.text);
			} else {
				report(ErrorCode::NameNotFound, node.position, "'" + name + "' が見つかりません");
			}
			return {};
		}
		if (reportMissingLibrary(node, *match.definition)) return {};
		classifyPackage(0);
		classifyDefinition(node, *match.definition);
		node.declaration = match.definition->node;
		return { nullptr, match.definition, {} };
	}

	/// <summary>「クラス名.メンバー」の形の名前が指すものを探す。</summary>
	/// <param name="owner">クラス。</param>
	/// <param name="members">Member のノード。外側（最後の名前）が先頭。</param>
	/// <param name="index">members の中での、クラスのメンバーの番号。</param>
	Resolved resolveClassMember(const Node& owner, const std::vector<Node*>& members, size_t index)
	{
		Node& node = *members[index];
		classify(*node.children[0], TokenKind::Class);
		node.children[0]->declaration = &owner;
		const Node* const member = findMember(owner, node.text);
		if (!member || isInstanceMember(*member)) {
			report(ErrorCode::NameNotFound, node.namePosition, member ? "'" + node.text + "' はインスタンスのメンバーなので、オブジェクトを通して参照してください"
				: "クラス '" + owner.text + "' にメンバー '" + node.text + "' はありません");
			return {};
		}
		const Resolved resolved = useMember(node, *member, false);
		if (index == 0) return resolved;
		node.type = nameType(node, resolved);
		return resolveChain(node.type, false, members, index);
	}

	/// <summary>値のメンバーを順にたどる。</summary>
	/// <param name="base">最初の値の式。</param>
	/// <param name="members">Member のノード。外側（最後のメンバー）が先頭。</param>
	Resolved resolveFields(Node& base, const std::vector<Node*>& members)
	{
		Node& inner = withoutParentheses(base);
		if (inner.kind == NodeKind::This) {
			inner.type = thisType(inner);
			return resolveChain(inner.type, true, members, members.size());
		}
		const Type type = checkValue(base);
		checkReceiver(base, Receiver::Use);
		return resolveChain(type, false, members, members.size());
	}

	/// <summary>値のメンバーを順にたどる。</summary>
	/// <param name="type">最初の値の型。</param>
	/// <param name="isSelf">最初の値が this かどうか。</param>
	/// <param name="members">Member のノード。外側（最後のメンバー）が先頭。</param>
	/// <param name="count">たどる数。members の先頭から数える。</param>
	Resolved resolveChain(Type type, bool isSelf, const std::vector<Node*>& members, size_t count)
	{
		Resolved resolved;
		for (size_t i = count; i > 0; --i) {
			if (type == ValueType::Unknown) return {};
			Node& member = *members[i - 1];
			if (type.isNullable) {
				reportPossiblyNull(member.namePosition, *member.children[0]);
				return {};
			}
			if (type.kind == ValueType::Array && (member.text == "length" || member.text == "handle")) {
				const bool isHandle = member.text == "handle";
				if (isHandle && isObject(elementOf(type).type)) {
					report(ErrorCode::NameNotFound, member.namePosition, "要素がオブジェクトの配列に、メンバー 'handle' はありません");
					return {};
				}
				classify(member, TokenKind::Property, TokenModifierReadonly);
				const Type result = isHandle ? ValueType::Handle : ValueType::Int64;
				resolved = { nullptr, nullptr, result };
				isSelf = false;
				if (i > 1) member.type = type = result;
				continue;
			}
			if (isString(type) && (member.text == "length" || member.text == "handle")) {
				classify(member, TokenKind::Property, TokenModifierReadonly);
				const Type result = member.text == "handle" ? ValueType::Handle : ValueType::Int64;
				resolved = { nullptr, nullptr, result };
				isSelf = false;
				if (i > 1) member.type = type = result;
				continue;
			}
			if (isString(type) && member.text == "substring") {
				classify(member, TokenKind::Method);
				resolved = { nullptr, nullptr, {}, true };
				if (i > 1) member.type = type = nameType(member, resolved);
				continue;
			}
			const Node* const field = type.kind == ValueType::Struct ? findField(type.declaration, member.text)
				: hasMembers(type) ? findMember(*type.declaration, member.text) : nullptr;
			if (!field) {
				report(ErrorCode::NameNotFound, member.namePosition, quoted(type) + " にメンバー '" + member.text + "' はありません");
				return {};
			}
			if (type.kind == ValueType::Struct) {
				classify(member, TokenKind::Property);
				member.declaration = field;
				resolved = { nullptr, nullptr, field->type };
			} else if (!isInstanceMember(*field)) {
				report(isSelf ? ErrorCode::StaticThroughThis : ErrorCode::NameNotFound, member.namePosition,
					"'" + member.text + "' はインスタンスに属さないので、'" + type.declaration->text + "." + member.text + "' と書いて参照してください");
				return {};
			} else {
				resolved = useMember(member, *field, isSelf);
			}
			isSelf = false;
			if (i > 1) member.type = type = nameType(member, resolved);
		}
		return resolved;
	}

	/// <summary>null でないことを確認していない値の、メンバーまたは要素を使っていることを報告する。</summary>
	/// <param name="position">報告する位置。</param>
	/// <param name="value">値の式。</param>
	void reportPossiblyNull(const SourcePosition& position, Node& value)
	{
		const Node& node = withoutParentheses(value);
		const bool isVariable = node.kind == NodeKind::Name && node.declaration && !isProperty(*node.declaration);
		report(ErrorCode::PossiblyNull, position, isVariable ? "'" + node.text + "' は null のことがあります。'is not null' で確認してから使ってください"
			: "値が null のことがあります。変数で受け取り、'is not null' で確認してから使ってください");
	}

	// ---- 式 ----

	/// <summary>値が必要な場所の式を調べる。</summary>
	/// <param name="expected">値を受け取る型。決まらない場合は None、エラーのため分からない場合は Unknown。</param>
	Type checkValue(Node& node, Type expected = {})
	{
		checkExpression(node, expected);
		return checkedValueType(node);
	}

	/// <summary>調べた式の型を返す。値が無い場合は報告する。</summary>
	Type checkedValueType(Node& node)
	{
		if (node.type == ValueType::None) {
			report(ErrorCode::NoValue, node.position, withoutParentheses(node).kind == NodeKind::Swap ? "'$$' による交換は値を返さないので、値として使えません"
				: "値を返さない関数の呼び出しを、値として使っています");
			node.type = ValueType::Unknown;
		}
		return node.type;
	}

	/// <summary>式を調べ、型を決める。</summary>
	/// <returns>式の型。値を返さない関数の呼び出しの場合は None。</returns>
	/// <param name="expected">値を受け取る型。決まらない場合は None。</param>
	Type checkExpression(Node& node, Type expected = {})
	{
		const DepthGuard guard(depth_);
		node.type = expressionType(node, expected);
		return node.type;
	}

	/// <summary>式の種類ごとの処理を行い、型を返す。</summary>
	Type expressionType(Node& node, Type expected)
	{
		switch (node.kind) {
		case NodeKind::IntegerLiteral:
			return integerLiteralType(node, false);
		case NodeKind::FloatLiteral:
			return floatLiteralType(node);
		case NodeKind::BoolLiteral:
			return ValueType::Bool;
		case NodeKind::StringLiteral:
			if (node.detail.empty()) return stringType();
			return node.detail == "u8" ? ValueType::String8 : node.detail == "u16" ? ValueType::String16 : ValueType::String32;
		case NodeKind::CharacterLiteral:
			return characterLiteralType(node);
		case NodeKind::Name:
			return nameType(node, resolveName(node));
		case NodeKind::Member:
			return nameType(node, resolveMember(node));
		case NodeKind::Parenthesized:
			return checkExpression(*node.children[0], expected);
		case NodeKind::Prefix:
			return prefixType(node);
		case NodeKind::Postfix:
			return incrementType(node);
		case NodeKind::Binary:
			if (isShortCircuit(node.text)) return conditionalType(node);
			checkBinaryChain(node);
			return node.type;
		case NodeKind::NullTest:
			return conditionalType(node);
		case NodeKind::NullLiteral:
			return nullType(node, expected);
		case NodeKind::Assignment:
			return assignmentType(node);
		case NodeKind::Swap:
			return swapType(node);
		case NodeKind::Call:
			return callType(node);
		case NodeKind::ComOperation:
			return comOperationType(node);
		case NodeKind::Cast:
			return castType(node);
		case NodeKind::IfExpression:
			return ifExpressionType(node, expected);
		case NodeKind::Try:
			return tryExpressionType(node, expected);
		case NodeKind::StructInitializer:
			return structInitializerType(node, expected);
		case NodeKind::This:
			if (const Type type = thisType(node); type != ValueType::Unknown) {
				requireInitialized(node, "this");
				return type;
			}
			return ValueType::Unknown;
		case NodeKind::New:
			return newType(node, expected);
		case NodeKind::Move:
			return moveType(node);
		case NodeKind::SizeOf:
			if (const Type type = resolveType(*node.children[0]); isObject(type)) {
				report(ErrorCode::SizeOfClass, node.children[0]->position, "sizeof に" + quotedObject(type) + " は指定できません");
			}
			return ValueType::Int64;
		case NodeKind::AddressOf:
			return addressOfType(node, expected);
		case NodeKind::Index:
			return indexType(node);
		case NodeKind::ArrayLiteral:
			return arrayLiteralType(node, expected);
		default:
			return ValueType::Unknown;
		}
	}

	/// <summary>整数リテラルの型を返し、値の範囲を調べる。</summary>
	/// <param name="node">リテラルのノード。</param>
	/// <param name="isNegative">直前に単項の - があるかどうか。</param>
	Type integerLiteralType(Node& node, bool isNegative)
	{
		uint64_t value = 0;
		const char* end = node.text.data() + node.text.size();
		const auto [suffix, error] = parseInteger(node.text, value);
		Type type = intType();
		if (suffix != end) {
			// 接尾辞は i32 や u8 の形
			const std::string name = (*suffix == 'i' ? "int" : "uint") + std::string(suffix + 1, end);
			type = findType(name).value_or(ValueType::Unknown);
			if (type == ValueType::Unknown) return type;
		}

		node.integerValue = value;
		const uint32_t bits = integerBits(type);
		uint64_t limit = isSigned(type) ? (uint64_t{ 1 } << (bits - 1)) - 1 : UINT64_MAX >> (64 - bits);
		if (isNegative) limit = isSigned(type) ? limit + 1 : 0;
		if (error != std::errc{} || value > limit) {
			report(ErrorCode::IntegerOutOfRange, node.position,
				"整数リテラル '" + std::string(isNegative ? "-" : "") + node.text + "' の値が " + quoted(type) + " の範囲に収まりません");
		}
		return type;
	}

	/// <summary>文字リテラルの型を返し、型の 1 単位で表せることを調べる。</summary>
	Type characterLiteralType(Node& node)
	{
		const Type type = *findType(node.detail.empty() ? resolveAlias("char") : "char" + node.detail.substr(1));
		// 字句解析で、UTF-8 として正しい 1 文字であることは調べてある
		const auto byteAt = [&](size_t i) { return static_cast<uint8_t>(node.text[i]); };
		const size_t length = node.text.size();
		uint32_t codePoint = length == 1 ? byteAt(0) : byteAt(0) & (0xFFU >> (length + 1));
		for (size_t i = 1; i < length; ++i) codePoint = (codePoint << 6) | (byteAt(i) & 0x3FU);
		node.integerValue = codePoint;
		const uint32_t limit = type == ValueType::Char8 ? 0x7FU : type == ValueType::Char16 ? 0xFFFFU : 0x10FFFFU;
		if (codePoint > limit) {
			report(ErrorCode::CharacterOutOfRange, node.position, "文字リテラルの文字は、" + quoted(type) + " の 1 単位では表せません");
		}
		return type;
	}

	/// <summary>浮動小数リテラルの型を返し、値の範囲を調べる。</summary>
	Type floatLiteralType(Node& node)
	{
		// 小数点の文字がロケールで変わらないようにする
		static const _locale_t locale = _create_locale(LC_ALL, "C");
		const size_t suffix = node.text.find('f');
		const std::string digits = node.text.substr(0, suffix);
		const bool isFloat = suffix != std::string::npos && node.text.substr(suffix) == "f32";
		node.floatValue = isFloat ? _strtof_l(digits.c_str(), nullptr, locale) : _strtod_l(digits.c_str(), nullptr, locale);
		const Type type = isFloat ? ValueType::Float : ValueType::Double;
		if (std::isinf(node.floatValue)) {
			report(ErrorCode::FloatOutOfRange, node.position, "浮動小数リテラル '" + node.text + "' の値が " + quoted(type) + " の範囲に収まりません");
		}
		return type;
	}

	/// <summary>名前を値として使う式の型を返す。</summary>
	Type nameType(const Node& node, const Resolved& resolved)
	{
		if (resolved.local) {
			// 到達しない場所では、余分なエラーを出さないように、確認したものとする
			const bool isConfirmed = &node != declaredTypeTarget_ && (!state_.isReachable || state_.confirmed.contains(resolved.local->declaration));
			return isConfirmed ? withoutNull(resolved.local->type) : resolved.local->type;
		}
		if (resolved.definition) {
			report(ErrorCode::NameNotFound, node.position, "'" + node.text + "' は" + (isFunction(*resolved.definition) ? "関数" : "型")
				+ "なので、変数のように値として使えません");
			return ValueType::Unknown;
		}
		if (resolved.isSubstring) {
			report(ErrorCode::NameNotFound, node.namePosition, "'substring' はメソッドなので、値として使えません");
			return ValueType::Unknown;
		}
		return resolved.memberType == ValueType::None ? ValueType::Unknown : resolved.memberType;
	}

	/// <summary>null の型を返す。受け取る型から決まる。</summary>
	Type nullType(const Node& node, Type expected)
	{
		if (acceptsNull(expected)) return expected;
		if (expected == ValueType::None) {
			report(ErrorCode::NullTypeUnknown, node.position, "null を受け取る型が決まりません。値が null かどうかは 'is null'・'is not null' で調べます");
		} else if (expected != ValueType::Unknown) {
			report(ErrorCode::AssignmentTypeMismatch, node.position, "受け取り先の型 " + quoted(expected) + " では、null を使えません"
				+ (canBeNullable(expected) ? "。null を許す型は '" + typeName(expected) + "?' と書きます" : ""));
		}
		return ValueType::Unknown;
	}

	/// <summary>前置の単項演算の型を返す。</summary>
	Type prefixType(Node& node)
	{
		const std::string& op = node.text;
		Node& operand = *node.children[0];
		if (op == "++" || op == "--") return incrementType(node);
		if (op == "!") return conditionalType(node);
		if (op == "-" && operand.kind == NodeKind::IntegerLiteral) {
			operand.type = integerLiteralType(operand, true);
			return operand.type;
		}

		const Type type = checkValue(operand);
		if (type == ValueType::Unknown) return type;
		if (op == "~") {
			if (isInteger(type)) return type;
			reportOperand(ErrorCode::BitOperand, node, "整数", type);
		} else {
			if (isNumeric(type)) return type;
			reportOperand(ErrorCode::ArithmeticOperand, node, "整数と浮動小数", type);
		}
		return ValueType::Unknown;
	}

	/// <summary>演算子に使えない型の値を報告する。</summary>
	void reportOperand(ErrorCode code, const Node& node, std::string_view expected, Type actual)
	{
		report(code, node.namePosition, "演算子 '" + node.text + "' は" + std::string(expected) + "に使います。" + quoted(actual) + " には使えません");
	}

	/// <summary>両側の型の組み合わせが正しくないことを報告する。</summary>
	void reportOperandPair(ErrorCode code, const Node& node, Type left, Type right, std::string_view reason)
	{
		report(code, node.namePosition,
			"演算子 '" + node.text + "' の左側の型 " + quoted(left) + " と右側の型 " + quoted(right) + std::string(reason));
	}

	/// <summary>インクリメントまたはデクリメントの型を返す。</summary>
	Type incrementType(Node& node)
	{
		const Type type = checkTarget(*node.children[0], false).type;
		if (type == ValueType::Unknown || isInteger(type)) return type;
		reportOperand(ErrorCode::IncrementOperand, node, "整数", type);
		return ValueType::Unknown;
	}

	/// <summary>代入や ++・-- の対象を調べる。</summary>
	/// <param name="target">対象の式。</param>
	/// <param name="isInitialization">元の値を読まずに、全体を書き換えるかどうか。</param>
	Target checkTarget(Node& target, bool isInitialization)
	{
		Node& node = withoutParentheses(target);
		if (node.kind == NodeKind::This) {
			report(ErrorCode::ThisModified, node.position, "this は変更できません");
			return {};
		}
		initializationTarget_ = isInitialization ? &node : nullptr;
		if (node.kind == NodeKind::Name) {
			const Resolved resolved = resolveName(node);
			declaredTypeTarget_ = &node;
			if (resolved.definition) reportNotAssignable(node);
			node.type = resolved.definition ? ValueType::Unknown : nameType(node, resolved);
			declaredTypeTarget_ = nullptr;
		} else {
			checkValue(node);
		}
		initializationTarget_ = nullptr;
		if (node.type == ValueType::Unknown) return {};

		// 構造体のフィールドの場合は、構造体を持つ変数・プロパティ・配列の要素を変更できるかどうかで決まる
		const Node* storage = &node;
		if (node.kind == NodeKind::Member && !node.declaration) {
			report(ErrorCode::ReadonlyPropertyModified, node.position, (isString(node.children[0]->type) ? "文字列の " : "配列の ") + node.text + " は読み取り専用です");
			return {};
		}
		while (storage->kind == NodeKind::Member && storage->declaration->kind == NodeKind::Field) storage = &withoutParentheses(*storage->children[0]);
		const bool isField = storage != &node;
		if (storage->kind == NodeKind::Index && isString(storage->children[0]->type)) {
			report(ErrorCode::NotAssignable, node.position, "文字列の内容は変更できません");
			return {};
		}
		if (storage->kind == NodeKind::Index) {
			if (elementOf(withoutParentheses(*storage->children[0]).type).isConst) {
				report(ErrorCode::ConstElementModified, node.position, "const の要素は変更できません");
			}
			setTargetType(target, node);
			return { node.type, nullptr, rootOf(node) };
		}
		const Node* const declaration = storage->kind == NodeKind::Name || storage->kind == NodeKind::Member ? storage->declaration : nullptr;
		if (!declaration || (!isProperty(*declaration) && declaration->kind != NodeKind::Variable && declaration->kind != NodeKind::Parameter && declaration->kind != NodeKind::Catch)) {
			reportNotAssignable(node);
			return {};
		}
		if (isProperty(*declaration)) {
			if (!checkPropertyTarget(node, *storage, *declaration, isField)) return {};
		} else if (declaration->isConst) {
			const bool isParameter = declaration->kind == NodeKind::Parameter;
			report(isParameter ? ErrorCode::ConstParameterModified : ErrorCode::ConstVariableModified, node.position,
				std::string("const の") + (isParameter ? "引数" : "変数") + " '" + declaration->text + "' は変更できません");
		}
		setTargetType(target, node);
		return { node.type, isField ? nullptr : declaration, rootOf(node) };
	}

	/// <summary>代入や ++・-- の対象を囲むかっこの型を決める。</summary>
	/// <param name="target">かっこを含む式。</param>
	/// <param name="node">かっこを除いた式。</param>
	static void setTargetType(Node& target, const Node& node)
	{
		for (Node* outer = &target; outer != &node; outer = outer->children[0]) {
			outer->type = node.type;
		}
	}

	/// <summary>代入や ++・-- の対象になるプロパティが、変更できることを調べる。</summary>
	/// <param name="node">対象の式の全体。</param>
	/// <param name="storage">プロパティを指す Name または Member。</param>
	/// <param name="property">プロパティの宣言。</param>
	/// <param name="isField">プロパティの値の、構造体のフィールドを変更するかどうか。</param>
	/// <returns>変更できる場合は true。</returns>
	bool checkPropertyTarget(const Node& node, const Node& storage, const Node& property, bool isField)
	{
		const bool isSelf = isSelfAccess(storage);
		if (property.has(NodeFlagAccessor)) {
			const Node* const setter = property.children[3];
			if (isField) {
				// get が返した値の複製を書き換えるだけになる
				reportNotAssignable(node);
			} else if (!setter) {
				reportReadonly(node, property);
			} else if (canAccess(*setter, *memberClasses_.at(&property), objectClassOf(storage), isSelf)) {
				if (!isObject(property.type) || !isInterface(*memberClasses_.at(&property))) return true;
				// 実装が値を保持する場合とアクセサの場合で、所有権の扱いが違う
				report(ErrorCode::MoveFromBorrower, node.position, "インタフェースを通して、" + quotedObject(property.type) + " のプロパティ '" + property.text + "' に代入することはできません");
			} else {
				report(ErrorCode::InaccessibleName, node.position, "プロパティ '" + property.text + "' の set は、アクセス修飾子によって、ここからは参照できません");
			}
			return false;
		}
		if (isField && isReplaceable(storage, property)) {
			// 派生クラスで置き換えられることがあるので、アクセサ付きプロパティと同じように、値の複製を読む
			reportNotAssignable(node);
			return false;
		}
		if (!property.has(NodeFlagReadonly)) return true;
		if (property.has(NodeFlagStatic)) {
			reportReadonly(node, property);
			return false;
		}
		if (isSelf && body_ == BodyKind::Constructor && isOwnMember(property)) {
			if (tryDepth_ != 0) {
				// 2 回代入されることがある
				report(ErrorCode::ReadonlyInitializationInTry, node.position, "readonly のプロパティ '" + property.text + "' は、try 文の中では初期化できません。変数で受け取り、try 文の後で代入してください");
			}
			return true;
		}
		report(ErrorCode::ReadonlyInitialization, node.position, "readonly のプロパティ '" + property.text + "' に代入できるのは、自分のクラスのコンストラクタの本体だけです");
		return false;
	}

	/// <summary>値を保持するプロパティが、派生クラスで置き換えられている可能性があるかどうかを返す。</summary>
	/// <param name="storage">プロパティを指す Name または Member。</param>
	/// <param name="property">プロパティの宣言。</param>
	bool isReplaceable(const Node& storage, const Node& property) const
	{
		const bool isInitializing = isSelfAccess(storage) && isOwnMember(property) && (body_ == BodyKind::Constructor || body_ == BodyKind::Destructor);
		return !property.has(NodeFlagStatic) && !isInitializing && isImplementation(property, *memberClasses_.at(&property));
	}

	/// <summary>読み取り専用のプロパティを変更していることを報告する。</summary>
	void reportReadonly(const Node& node, const Node& property)
	{
		report(ErrorCode::ReadonlyPropertyModified, node.position, "プロパティ '" + property.text + "' は読み取り専用です");
	}

	/// <summary>「a.b[0].c」の形の式の先頭にある、変数または自分のプロパティの宣言を返す。無い場合は nullptr。</summary>
	static const Node* rootOf(Node& node)
	{
		const Node* member = nullptr;
		Node* current = &node;
		while (current->kind == NodeKind::Member || current->kind == NodeKind::Index) {
			if (current->kind == NodeKind::Member) member = current;
			current = &withoutParentheses(*current->children[0]);
		}
		if (current->kind == NodeKind::Name) return current->declaration;
		return current->kind == NodeKind::This && member ? member->declaration : nullptr;
	}

	/// <summary>変更できない式を変更していることを報告する。</summary>
	void reportNotAssignable(const Node& node)
	{
		report(ErrorCode::NotAssignable, node.position, "変更できる式ではありません");
	}

	/// <summary>左に連なる二項演算を調べ、値が true の場合と false の場合の状態を返す。長い式で再帰が深くならないように、左側は繰り返しで処理する。</summary>
	/// <remarks>最後の演算が && と || 以外の場合は、調べた後の状態を state_ に入れ、空の状態を返す。</remarks>
	Branches checkBinaryChain(Node& node)
	{
		std::vector<Node*> chain;
		Node* first = &node;
		while (first->kind == NodeKind::Binary) {
			chain.push_back(first);
			first = first->children[0];
		}
		std::optional<Branches> branches; // 直前の演算の値が、true の場合と false の場合の状態
		if (isShortCircuit(chain.back()->text)) {
			branches = checkBranches(*first);
		} else {
			checkValue(*first);
			checkOperandValue(*first);
		}
		Type type = first->type;
		for (auto item = chain.rbegin(); item != chain.rend(); ++item) {
			Node& operation = **item;
			Node& right = *operation.children[1];
			if (isShortCircuit(operation.text)) {
				if (!branches) branches = Branches{ state_, state_ };
				// 右側を評価するのは、&& では左側が true の場合、|| では false の場合
				const bool isAnd = operation.text == "&&";
				state_ = std::move(isAnd ? branches->whenTrue : branches->whenFalse);
				Branches rightBranches = checkBranches(right);
				FlowState& joined = isAnd ? rightBranches.whenFalse : rightBranches.whenTrue;
				joined = join(std::move(joined), std::move(isAnd ? branches->whenFalse : branches->whenTrue));
				branches = std::move(rightBranches);
			} else {
				if (branches) state_ = join(std::move(branches->whenTrue), std::move(branches->whenFalse));
				branches.reset();
				checkValue(right);
				checkOperandValue(right);
			}
			type = binaryType(operation, operation.text, type, right.type);
			operation.type = type;
		}
		return branches ? std::move(*branches) : Branches{};
	}

	/// <summary>演算子の両側に書いた文字列から、所有権を移していないことを調べる。</summary>
	void checkOperandValue(Node& operand)
	{
		if (isString(operand.type)) checkReceiver(operand, Receiver::Use);
	}

	/// <summary>代入の、右側の式を調べる。評価されない場合があるときは、両方の場合を合わせた状態にする。</summary>
	/// <param name="node">右側の式。</param>
	/// <param name="op">演算子。複合代入の場合は '=' を除いたもの。</param>
	/// <param name="expected">値を受け取る型。決まらない場合は None。</param>
	Type checkRight(Node& node, std::string_view op, Type expected = {})
	{
		if (!isShortCircuit(op)) return checkValue(node, expected);
		FlowState skipped = state_;
		const Type type = checkValue(node, expected);
		state_ = join(std::move(state_), std::move(skipped));
		return type;
	}

	/// <summary>二項演算の型を返す。</summary>
	/// <param name="node">Binary または Assignment のノード。</param>
	/// <param name="op">演算子。複合代入の場合は '=' を除いたもの。</param>
	/// <param name="left">左側の型。</param>
	/// <param name="right">右側の型。</param>
	Type binaryType(const Node& node, std::string_view op, Type left, Type right)
	{
		if (op == "<<" || op == ">>") return shiftType(node, left, right);
		if (op == "==" || op == "!=") {
			// アドレスを比べるので、null を許すかどうかは違ってもよい
			if (isFunctionPointer(left) && withoutNull(left) == withoutNull(right)) return ValueType::Bool;
			if (isObject(left) && isObject(right) && commonType(left, right)) {
				report(ErrorCode::StructComparison, node.namePosition, quotedObject(*commonType(left, right)) + " どうしは比較できません");
			} else if (left != right && left != ValueType::Unknown && right != ValueType::Unknown) {
				reportOperandPair(ErrorCode::EqualityTypeMismatch, node, left, right, " が異なります");
			} else if (left == right && left.kind == ValueType::Struct) {
				report(ErrorCode::StructComparison, node.namePosition, "構造体 " + quoted(left) + " どうしは比較できません");
			}
			return ValueType::Bool;
		}
		if (op == "&&" || op == "||" || op == "^^") {
			checkOperands(ErrorCode::LogicalOperand, node, "bool", left, right, [](Type type) { return type == ValueType::Bool; });
			return ValueType::Bool;
		}
		if (op == "&" || op == "|" || op == "^") {
			if (!checkOperands(ErrorCode::BitOperand, node, "整数", left, right, isInteger)) return ValueType::Unknown;
			if (left == right) return left;
			reportOperandPair(ErrorCode::BitTypeMismatch, node, left, right, " が異なります");
			return ValueType::Unknown;
		}

		const bool isComparison = op == "<" || op == "<=" || op == ">" || op == ">=";
		const Type failed = isComparison ? ValueType::Bool : ValueType::Unknown;
		if (op == "+" && (isString(left) || isString(right)) && left != ValueType::Unknown && right != ValueType::Unknown) {
			if (left == right) return left;
			const bool areStrings = isString(left) && isString(right);
			reportOperandPair(areStrings ? ErrorCode::ArithmeticTypeMismatch : ErrorCode::ArithmeticOperand, node, left, right, areStrings ? " が異なるので、連結できません" : " は連結できません");
			return ValueType::Unknown;
		}
		const bool isRemainder = op == "%";
		if (!checkOperands(isComparison ? ErrorCode::ComparisonOperand : ErrorCode::ArithmeticOperand, node, isRemainder ? "整数" : isComparison ? "整数、浮動小数、文字" : "整数と浮動小数",
			left, right, [&](Type type) { return isRemainder ? isInteger(type) : isNumeric(type) || (isComparison && isCharacter(type)); })) {
			return failed;
		}
		const std::optional<Type> type = commonType(left, right);
		if (!type) {
			reportOperandPair(isComparison ? ErrorCode::ComparisonTypeMismatch : ErrorCode::ArithmeticTypeMismatch, node,
				left, right, " を揃えられません");
			return failed;
		}
		node.children[0]->convertedType = *type;
		node.children[1]->convertedType = *type;
		return isComparison ? ValueType::Bool : *type;
	}

	/// <summary>両側の値を演算子に使えるかどうかを調べる。使えない場合は 1 件だけ報告する。</summary>
	/// <returns>両側の型が決まっていて、どちらも使える場合は true。</returns>
	template <typename Predicate>
	bool checkOperands(ErrorCode code, const Node& node, std::string_view expected, Type left, Type right, Predicate isAllowed)
	{
		for (const Type type : { left, right }) {
			if (type != ValueType::Unknown && !isAllowed(type)) {
				reportOperand(code, node, expected, type);
				return false;
			}
		}
		return left != ValueType::Unknown && right != ValueType::Unknown;
	}

	/// <summary>ビットシフトの型を返す。</summary>
	Type shiftType(const Node& node, Type left, Type right)
	{
		if (left != ValueType::Unknown && !isInteger(left)) {
			reportOperand(ErrorCode::BitOperand, node, "整数", left);
			left = ValueType::Unknown;
		}
		Node& amount = *node.children[1];
		if (right != ValueType::Unknown && (!isInteger(right) || isSigned(right))) {
			report(ErrorCode::ShiftAmountType, amount.position, "シフト量の型が " + quoted(right) + " です。符号なし整数が必要です");
		} else if (left != ValueType::Unknown) {
			const std::optional<uint64_t> value = constantShiftAmount(amount);
			if (value && *value >= integerBits(left)) {
				report(ErrorCode::ShiftAmountTooLarge, amount.position,
					"シフト量が、左側の型 " + quoted(left) + " のビット数以上です");
			}
		}
		return left;
	}

	/// <summary>シフト量が整数リテラルの場合に、その値を返す。</summary>
	static std::optional<uint64_t> constantShiftAmount(Node& amount)
	{
		const Node& node = withoutParentheses(amount);
		if (node.kind != NodeKind::IntegerLiteral) return std::nullopt;
		uint64_t value = 0;
		const auto result = parseInteger(node.text, value);
		// 範囲外の値は、リテラルのエラーとして報告済み
		if (result.ec != std::errc{} || value > UINT64_MAX >> (64 - integerBits(node.type))) return std::nullopt;
		return value;
	}

	/// <summary>代入の型を返す。</summary>
	Type assignmentType(Node& node)
	{
		const bool isPlain = node.text == "=";
		const std::string_view op = std::string_view(node.text).substr(0, node.text.size() - 1);
		Node& value = *node.children[1];
		const Target target = checkTarget(*node.children[0], isPlain);
		const Type left = target.type;
		const bool wasUsable = target.root && !state_.items.contains(target.root);
		const Type right = checkRight(value, op, isPlain ? left : Type());
		if (wasUsable && state_.items.erase(target.root) != 0) {
			report(ErrorCode::MoveToSelf, value.position, "代入先の '" + target.root->text + "' の所有権を、右側の式で移しています");
		}
		// 値の誤りなどは別に報告するので、初期化していないことは重ねて報告しない
		if (body_ == BodyKind::Constructor && target.declaration && target.root == target.declaration && isProperty(*target.declaration)) {
			state_.items.erase(target.declaration);
		}
		if (isPlain) {
			if (checkAssignable(value, right, left) && left != ValueType::Unknown) {
				checkReceiver(value, isOwnerTarget(*node.children[0], target) ? Receiver::OwnerVariable
					: target.declaration && isSetterTarget(*target.declaration) ? Receiver::Use : Receiver::BorrowerVariable);
			}
			if (target.declaration) updateConfirmed(*target.declaration, right);
			return left;
		}
		checkOperandValue(value);
		const Type result = binaryType(node, op, left, right);
		if (isString(result) && !isOwnerTarget(*node.children[0], target)) {
			report(ErrorCode::OwnershipNotReceived, node.position, "連結した文字列の所有権を、左側で受け取れません");
		}
		// 論理演算の結果は必ず bool で、左側が bool でない場合は報告済み
		if (result != ValueType::Bool && !canConvert(result, left)) {
			report(ErrorCode::CompoundAssignmentTypeMismatch, node.namePosition,
				"演算した結果の型 " + quoted(result) + " を、左側の型 " + quoted(left) + " へ暗黙的に変換できません");
		}
		return left;
	}

	/// <summary>代入の対象が、値を所有するかどうかを返す。</summary>
	/// <param name="node">代入の左側の式。</param>
	/// <param name="target">node を調べた結果。</param>
	static bool isOwnerTarget(Node& node, const Target& target)
	{
		if (const Node& place = withoutParentheses(node); place.kind == NodeKind::Index) return isOwnerElement(place);
		return target.declaration && target.declaration->has(NodeFlagOwner);
	}

	/// <summary>代入すると、必ず set を呼び出すプロパティかどうかを返す。インタフェースのプロパティは、実装が値を保持することがあるので false。</summary>
	bool isSetterTarget(const Node& declaration) const
	{
		return declaration.has(NodeFlagAccessor) && !isInterface(*memberClasses_.at(&declaration));
	}

	/// <summary>所有者どうしのオブジェクトの交換を調べる。値が無いので、必ず None を返す。</summary>
	Type swapType(Node& node)
	{
		Node& right = *node.children[1];
		const Target first = checkSwapTarget(*node.children[0]);
		const bool wasUsable = first.root && !state_.items.contains(first.root);
		const Target second = checkSwapTarget(right);
		// 交換の後は、相手が持っていた null を持つことがある
		for (const Target& target : { first, second }) {
			if (target.declaration) state_.confirmed.erase(target.declaration);
		}
		if (wasUsable && state_.items.erase(first.root) != 0) {
			report(ErrorCode::MoveToSelf, right.position, "左側の '" + first.root->text + "' の所有権を、右側の式で移しています");
			return ValueType::None;
		}
		if (first.type == ValueType::Unknown || second.type == ValueType::Unknown) return ValueType::None;
		if (first.type != second.type) {
			report(ErrorCode::AssignmentTypeMismatch, node.namePosition,
				"交換する両側の型 " + quoted(first.type) + " と " + quoted(second.type) + " が異なります");
		} else if (containsPlace(*node.children[0], right) || containsPlace(right, *node.children[0])) {
			report(ErrorCode::MoveToSelf, node.namePosition, "同じ所有者どうしや、所有者とその中にある所有者は交換できません");
		}
		return ValueType::None;
	}

	/// <summary>交換の対象が、変更できる所有者であることを調べる。</summary>
	/// <returns>交換の対象。交換できない場合は、型が Unknown。</returns>
	Target checkSwapTarget(Node& target)
	{
		const Target result = checkTarget(target, false);
		if (result.type == ValueType::Unknown) return {};
		const Node& node = withoutParentheses(target);
		if (!isOwnable(result.type)) {
			report(ErrorCode::OwnerOfNonClass, node.position, "型 " + quoted(result.type) + " の値はオブジェクトでも文字列でもないので、'$$' で交換できません");
			return {};
		}
		if (node.kind == NodeKind::Index && isOwnerElement(node)) return result;
		if (!result.declaration) {
			report(ErrorCode::MoveFromBorrower, node.position, node.kind == NodeKind::Index ? "配列の要素は所有権を持っていないので、'$$' で交換できません"
				: "フィールド '" + node.text + "' は所有権を持っていないので、'$$' で交換できません");
			return {};
		}
		const Node& declaration = *result.declaration;
		if (isProperty(declaration) && (declaration.has(NodeFlagAccessor) || isReplaceable(node, declaration))) {
			report(ErrorCode::NotAssignable, node.position, "プロパティ '" + declaration.text + "' は、get・set を通して読み書きするので、'$$' で交換できません");
			return {};
		}
		if (!declaration.has(NodeFlagOwner)) {
			report(ErrorCode::MoveFromBorrower, node.position, "'" + declaration.text + "' は所有権を持っていないので、'$$' で交換できません");
			return {};
		}
		return result;
	}

	/// <summary>所有者を指す式が、別の所有者と同じか、その中を指すことが明らかかどうかを返す。</summary>
	/// <param name="outer">外側の所有者を指す式。</param>
	/// <param name="inner">調べる式。</param>
	static bool containsPlace(Node& outer, Node& inner)
	{
		Node* current = &withoutParentheses(inner);
		for (;;) {
			if (isSamePlace(&outer, current)) return true;
			if (current->kind != NodeKind::Member && current->kind != NodeKind::Index) return false;
			current = &withoutParentheses(*current->children[0]);
		}
	}

	/// <summary>2 つの式が、同じ変数・プロパティ・配列の要素を指すことが明らかかどうかを返す。</summary>
	/// <param name="first">式。省略した this の場合は nullptr。</param>
	/// <param name="second">比べる式。省略した this の場合は nullptr。</param>
	static bool isSamePlace(Node* first, Node* second)
	{
		for (;;) {
			first = placeNode(first);
			second = placeNode(second);
			if (!first || !second) return first == second;
			if (first->kind == NodeKind::Index && second->kind == NodeKind::Index) {
				Node& index = withoutParentheses(*first->children[1]);
				Node& other = withoutParentheses(*second->children[1]);
				const bool isSameLiteral = index.kind == NodeKind::IntegerLiteral && other.kind == NodeKind::IntegerLiteral && index.integerValue == other.integerValue;
				const bool isSameVariable = index.kind == NodeKind::Name && other.kind == NodeKind::Name && index.declaration && index.declaration == other.declaration
					&& !index.declaration->has(NodeFlagAccessor);
				if (!isSameLiteral && !isSameVariable) return false;
			} else {
				const auto isNamed = [](const Node& node) { return node.kind == NodeKind::Name || node.kind == NodeKind::Member; };
				if (!isNamed(*first) || !isNamed(*second) || !first->declaration || first->declaration != second->declaration) return false;
				const Node& declaration = *first->declaration;
				if (declaration.has(NodeFlagAccessor)) return false;
				if (declaration.kind != NodeKind::Field && (!isProperty(declaration) || declaration.has(NodeFlagStatic))) return true;
				first = first->kind == NodeKind::Name ? nullptr : first->children[0];
				second = second->kind == NodeKind::Name ? nullptr : second->children[0];
				continue;
			}
			first = first->children[0];
			second = second->children[0];
		}
	}

	/// <summary>かっこを除いた式を返す。this の場合は、省略した場合と同じ nullptr を返す。</summary>
	static Node* placeNode(Node* node)
	{
		Node* const result = node ? &withoutParentheses(*node) : nullptr;
		return result && result->kind == NodeKind::This ? nullptr : result;
	}

	/// <summary>関数呼び出しの型を返す。</summary>
	Type callType(Node& node)
	{
		if (isComOperationCall(node)) return comOperationType(node);
		Node& callee = withoutParentheses(*node.children[0]);
		const Definition* function = nullptr;
		if (callee.kind == NodeKind::Name || callee.kind == NodeKind::Member) {
			const Resolved resolved = callee.kind == NodeKind::Name ? resolveName(callee) : resolveMember(callee);
			if (resolved.isSubstring) return substringType(node, callee);
			if (resolved.definition && isFunction(*resolved.definition)) function = resolved.definition;
			if (resolved.local || resolved.memberType != ValueType::None) {
				callee.type = nameType(callee, resolved);
				function = functionPointerOf(callee);
			} else if (resolved.definition && !function) {
				reportNotFunction(callee);
			}
		} else if (checkValue(callee) != ValueType::Unknown) {
			function = functionPointerOf(callee);
		}

		const size_t count = node.children.size() - 1;
		const bool isCountCorrect = function && function->parameters.size() == count;
		for (size_t i = 0; i < count; ++i) {
			Node& argument = *node.children[i + 1];
			const Type type = checkValue(argument, function && i < function->parameters.size() ? function->parameters[i] : ValueType::Unknown);
			if (!isCountCorrect) continue;
			if (canConvert(type, function->parameters[i])) {
				checkArgument(argument, *function, i);
			} else {
				reportConversion(ErrorCode::ArgumentTypeMismatch, argument.position, "引数の型 ", type, function->parameters[i]);
			}
		}
		if (!function) return ValueType::Unknown;
		if (!isCountCorrect) {
			report(ErrorCode::ArgumentCountMismatch, node.position, std::string(isFunctionPointer(*function->node) ? "関数ポインタ型 '" : "関数 '") + function->node->text + "' の引数は "
				+ std::to_string(function->parameters.size()) + " 個ですが、" + std::to_string(count) + " 個指定されています");
		}
		return function->returnType;
	}

	/// <summary>文字列の substring の呼び出しの型を返す。ノードを Substring に変える。</summary>
	/// <param name="node">Call のノード。</param>
	/// <param name="callee">呼び出す式。文字列は調べ終わっていること。</param>
	Type substringType(Node& node, const Node& callee)
	{
		const size_t count = node.children.size() - 1;
		node.kind = NodeKind::Substring;
		node.text = callee.text;
		node.namePosition = callee.namePosition;
		node.nameToken = callee.nameToken;
		node.children[0] = callee.children[0];
		for (size_t i = 0; i < count; ++i) {
			Node& argument = *node.children[i + 1];
			const Type type = checkValue(argument, i < 2 ? ValueType::Int64 : ValueType::Unknown);
			if (canConvert(type, ValueType::Int64)) {
				argument.convertedType = ValueType::Int64;
			} else if (count == 2) {
				reportConversion(ErrorCode::ArgumentTypeMismatch, argument.position, "引数の型 ", type, ValueType::Int64);
			}
		}
		if (count != 2) {
			report(ErrorCode::ArgumentCountMismatch, node.position, "'substring' の引数は 2 個ですが、" + std::to_string(count) + " 個指定されています");
		}
		return node.children[0]->type;
	}

	/// <summary>値を通して呼び出す場合の、関数ポインタ型の定義を返す。呼び出せない値の場合は報告し、型が分かるときだけ定義を返す。</summary>
	/// <param name="callee">呼び出す式。型は決まっていること。</param>
	const Definition* functionPointerOf(Node& callee)
	{
		if (callee.type == ValueType::Unknown) return nullptr;
		if (!isFunctionPointer(callee.type)) {
			reportNotFunction(callee);
			return nullptr;
		}
		if (callee.type.isNullable) reportPossiblyNull(callee.position, callee);
		const Definition& definition = *functionPointers_.at(callee.type.declaration);
		return reportMissingLibrary(callee, definition) ? nullptr : &definition;
	}

	/// <summary>「com.操作名(」の形の呼び出しが、COM の組み込み操作かどうかを調べる。組み込み操作の場合は、ノードを ComOperation に変える。</summary>
	/// <remarks>com という名前の変数・クラスや、同じ名前の関数を持つパッケージ com がある場合は、そちらを使う。</remarks>
	bool isComOperationCall(Node& node)
	{
		if (node.kind != NodeKind::Call) return false;
		Node& callee = *node.children[0];
		if (callee.kind != NodeKind::Member || !isComOperationName(callee.text)) return false;
		Node& prefix = *callee.children[0];
		if (prefix.kind != NodeKind::Name || prefix.text != "com" || findLocal(prefix.text) || findOwnMember(prefix.text) || findVisible(prefix.text).definition) return false;
		if (findDefinition(prefix.text, callee.text).definition || isInternalOfReference(prefix.text, callee.text)) return false;
		classify(prefix, TokenKind::Keyword);
		classify(callee, TokenKind::Function);
		node.kind = NodeKind::ComOperation;
		node.text = callee.text;
		node.namePosition = callee.namePosition;
		node.nameToken = callee.nameToken;
		node.children[0] = nullptr;
		return true;
	}

	/// <summary>COM の組み込み操作の型を返す。</summary>
	Type comOperationType(Node& node)
	{
		const std::string name = "'com." + node.text + "'";
		const Type target = comTargetType(node, name);
		const bool isKnown = target != ValueType::Unknown;
		const size_t count = node.children.size() - 1;
		const size_t expectedCount = node.text == "iid" ? 0 : node.text == "query" ? 2 : 1;
		if (count != expectedCount) {
			for (size_t i = 0; i < count; ++i) checkValue(*node.children[i + 1], ValueType::Unknown);
			report(ErrorCode::ArgumentCountMismatch, node.position, name + " の引数は " + std::to_string(expectedCount) + " 個ですが、" + std::to_string(count) + " 個指定されています");
		} else if (node.text == "adopt" || node.text == "borrow") {
			Node& pointer = *node.children[1];
			const Type type = checkValue(pointer, ValueType::Handle);
			if (canConvert(type, ValueType::Handle)) {
				pointer.convertedType = ValueType::Handle;
			} else {
				report(ErrorCode::InvalidComOperand, pointer.position, name + " の引数の型は handle です。" + quoted(type) + " は渡せません");
			}
		} else if (count != 0) {
			checkComValue(*node.children[1], name, node.text == "addRef" ? target : Type());
			if (node.text == "query") checkQueryOutput(*node.children[2]);
		}

		if (node.text == "pointer" || node.text == "iid") return ValueType::Handle;
		if (node.text == "query") return ValueType::Int32;
		if (!isKnown) return ValueType::Unknown;
		Type result = target;
		result.isNullable = node.text != "addRef";
		return result;
	}

	/// <summary>COM の組み込み操作の型引数が表す型を返す。誤りがある場合と、型引数の無い操作の場合は Unknown。</summary>
	/// <param name="node">ComOperation のノード。</param>
	/// <param name="name">メッセージに書く、操作の名前。</param>
	Type comTargetType(const Node& node, const std::string& name)
	{
		Node* const target = node.children[0];
		if (node.text == "pointer") {
			if (target) report(ErrorCode::InvalidComOperand, target->position, name + " に型引数は指定できません");
			return ValueType::Unknown;
		}
		if (!target) {
			report(ErrorCode::InvalidComOperand, node.position, name + " には、" + name.substr(0, name.size() - 1) + "<型名>' のように、COM インタフェースの型引数が必要です");
			return ValueType::Unknown;
		}
		const Type type = resolveType(*target);
		if (type == ValueType::Unknown || (type.kind == ValueType::ComInterface && !type.isNullable)) return type;
		report(ErrorCode::InvalidComOperand, target->position, name + " の型引数には、'?' の付かない COM インタフェースの型が必要です。" + quoted(type) + " は指定できません");
		return ValueType::Unknown;
	}

	/// <summary>COM の組み込み操作に渡す、COM インタフェースの値を調べる。</summary>
	/// <param name="value">値の式。</param>
	/// <param name="name">メッセージに書く、操作の名前。</param>
	/// <param name="expected">値の型。どの COM インタフェースでもよい場合は None、誤りのため分からない場合は Unknown。</param>
	void checkComValue(Node& value, const std::string& name, Type expected)
	{
		const Type type = checkValue(value, expected);
		if (type == ValueType::Unknown) return;
		checkReceiver(value, Receiver::Use);
		if (type.kind != ValueType::ComInterface) {
			report(ErrorCode::InvalidComOperand, value.position, name + " に渡せるのは、COM インタフェースの値だけです。" + quoted(type) + " は渡せません");
		} else if (type.isNullable) {
			report(ErrorCode::InvalidComOperand, value.position, name + " に渡す値は、null のことがあります。変数で受け取り、'is not null' で確認してから渡してください");
		} else if (expected != ValueType::None && !canConvert(type, expected)) {
			report(ErrorCode::InvalidComOperand, value.position, name + " の型引数 " + quoted(expected) + " と、値の型 " + quoted(type) + " が異なります");
		}
	}

	/// <summary>com.query の出力先が、書き込める handle の変数のアドレスであることを調べる。</summary>
	void checkQueryOutput(Node& output)
	{
		const Type type = checkValue(output, ValueType::Handle);
		output.convertedType = ValueType::Handle;
		if (type == ValueType::Unknown) return;
		const Node& address = withoutParentheses(output);
		const Node* const variable = address.kind == NodeKind::AddressOf ? address.declaration : nullptr;
		if (variable && variable->kind == NodeKind::Variable && variable->type == ValueType::Handle && !variable->isConst) return;
		report(ErrorCode::InvalidComQueryOutput, output.position, "'com.query' の出力先には、addressof(変数名) の形で、const ではない handle の変数のアドレスを指定します");
	}

	/// <summary>関数ではないものを呼び出していることを報告する。</summary>
	void reportNotFunction(const Node& node)
	{
		report(ErrorCode::NotFunction, node.position, node.type == ValueType::FunctionPointer
			? "型を省略した変数は呼び出せません。変数の型に、関数ポインタ型を指定してください" : "関数ではないものを呼び出しています");
	}

	/// <summary>cast の型を返す。</summary>
	Type castType(Node& node)
	{
		const Type to = resolveType(*node.children[0]);
		const Type from = checkValue(*node.children[1]);
		checkReceiver(*node.children[1], Receiver::Use);
		if (!canCast(from, to)) {
			report(ErrorCode::InvalidCast, node.position, quoted(from) + " から " + quoted(to) + " へは変換できません"
				+ (from == ValueType::Handle && isFunctionPointer(to) ? "。値が 0 のことがあるので、'" + typeName(to) + "?' へ変換します" : ""));
		}
		return to;
	}

	/// <summary>構造体の中括弧による初期化の型を返す。</summary>
	Type structInitializerType(Node& node, Type expected)
	{
		const bool isKnown = expected.kind == ValueType::Struct;
		if (!isKnown && expected != ValueType::Unknown) {
			report(ErrorCode::StructTypeUnknown, node.position, expected == ValueType::None
				? "{ } で初期化する構造体の型が決まりません" : quoted(expected) + " は構造体ではないので、{ } で初期化できません");
		}
		std::unordered_set<std::string_view> names;
		for (Node* item : node.children) {
			if (item->kind != NodeKind::FieldInitializer) continue;
			const Node* const field = isKnown ? findField(expected.declaration, item->text) : nullptr;
			if (isKnown && !field) {
				report(ErrorCode::NameNotFound, item->namePosition, "構造体 " + quoted(expected) + " にフィールド '" + item->text + "' はありません");
			}
			if (!names.insert(item->text).second) {
				report(ErrorCode::DuplicateFieldInitializer, item->namePosition, "フィールド '" + item->text + "' を複数回指定しています");
			}
			item->type = field ? field->type : ValueType::Unknown;
			item->declaration = field;
			if (field) classify(*item, TokenKind::Property);
			const Type type = checkValue(*item->children[0], item->type);
			if (checkAssignable(*item->children[0], type, item->type)) checkReceiver(*item->children[0], Receiver::BorrowerVariable);
		}
		return isKnown ? expected : ValueType::Unknown;
	}

	/// <summary>添え字による要素アクセスの型を返す。</summary>
	Type indexType(Node& node)
	{
		Node& index = *node.children[1];
		const Type array = checkValue(*node.children[0]);
		checkReceiver(*node.children[0], Receiver::Use);
		const Type position = checkValue(index, ValueType::Int64);
		if (canConvert(position, ValueType::Int64)) {
			index.convertedType = ValueType::Int64;
		} else {
			report(ErrorCode::IndexTypeMismatch, index.position, "添え字の型 " + quoted(position) + " は、int64 へ暗黙的に変換できません");
		}
		if (array == ValueType::Unknown) return ValueType::Unknown;
		if (array.isNullable) {
			reportPossiblyNull(node.namePosition, *node.children[0]);
			return ValueType::Unknown;
		}
		if (isString(array)) return array == ValueType::String8 ? ValueType::Char8 : array == ValueType::String16 ? ValueType::Char16 : ValueType::Char32;
		if (array.kind != ValueType::Array) {
			report(ErrorCode::IndexOfNonArray, node.namePosition, quoted(array) + " は配列でも文字列でもないので、添え字は付けられません");
			return ValueType::Unknown;
		}
		return elementOf(array).type;
	}

	/// <summary>配列リテラルの型を返す。</summary>
	Type arrayLiteralType(Node& node, Type expected)
	{
		expected = withoutNull(expected);
		const bool isKnown = expected.kind == ValueType::Array;
		if (!isKnown && expected != ValueType::Unknown) {
			report(ErrorCode::ArrayTypeUnknown, node.position, expected == ValueType::None
				? "配列リテラルを受け取る型が決まりません" : quoted(expected) + " は配列ではないので、配列リテラルを受け取れません");
		}
		const Type element = isKnown ? elementOf(expected).type : ValueType::Unknown;
		for (Node* value : node.children) {
			if (checkAssignable(*value, checkValue(*value, element), element) && isKnown) checkReceiver(*value, elementOf(expected).has(NodeFlagOwner) ? Receiver::OwnerVariable : Receiver::BorrowerVariable);
		}
		return isKnown ? expected : ValueType::Unknown;
	}

	/// <summary>addressof の対象の名前が指す関数を、変数を除いて探す。無い場合と、1 つに決まらない場合は nullptr。エラーは報告しない。</summary>
	const Definition* findAddressedFunction(const Node& target) const
	{
		if (const Node* const member = findOwnMember(target.text)) return member->kind == NodeKind::ClassFunction ? methods_.at(member) : nullptr;
		const DefinitionMatch match = findVisible(target.text);
		return match.definition && !match.isAmbiguous && isFunction(*match.definition) ? match.definition : nullptr;
	}

	/// <summary>関数の引数と戻り値の型が、関数ポインタ型の宣言とすべて同じかどうかを返す。誤りのために決まらない型は、同じとみなす。</summary>
	static bool hasSameSignature(const Definition& function, const Definition& pointer)
	{
		const auto isSame = [](Type left, Type right) { return left == right || left == ValueType::Unknown || right == ValueType::Unknown; };
		// 所有権を渡す文字列は、外部のコードとの間で受け渡せない
		const std::vector<Node*>& parameters = function.node->children[0]->children;
		if (function.node->has(NodeFlagOwner) || std::any_of(parameters.begin(), parameters.end(), [](const Node* parameter) { return parameter->has(NodeFlagOwner); })) return false;
		return isSame(function.returnType, pointer.returnType)
			&& std::equal(function.parameters.begin(), function.parameters.end(), pointer.parameters.begin(), pointer.parameters.end(), isSame);
	}

	/// <summary>関数を指定した addressof の型を返す。</summary>
	/// <param name="node">AddressOf のノード。</param>
	/// <param name="function">対象の関数。</param>
	/// <param name="expected">値を受け取る型。</param>
	Type functionAddressType(const Node& node, const Definition& function, Type expected)
	{
		if (!isFunctionPointer(expected)) return ValueType::FunctionPointer;
		const Definition& pointer = *functionPointers_.at(expected.declaration);
		if (reportMissingLibrary(node, pointer)) return ValueType::Unknown;
		if (hasSameSignature(function, pointer)) return withoutNull(expected);
		report(ErrorCode::FunctionPointerMismatch, node.position,
			"関数 '" + function.node->text + "' の引数または戻り値の型か所有権が、関数ポインタ型 '" + pointer.node->text + "' の宣言と異なります");
		return ValueType::Unknown;
	}

	/// <summary>addressof の型を返す。</summary>
	/// <param name="node">AddressOf のノード。</param>
	/// <param name="expected">値を受け取る型。決まらない場合は None。</param>
	Type addressOfType(Node& node, Type expected)
	{
		Node& target = *node.children[0];
		// 関数ポインタ型で受け取る場合は、同じ名前の変数や引数があっても、関数を指す
		if (const Definition* const function = isFunctionPointer(expected) && findLocal(target.text) ? findAddressedFunction(target) : nullptr) {
			if (reportMissingLibrary(target, *function)) return ValueType::Unknown;
			classifyDefinition(target, *function);
			target.declaration = function->node;
			node.declaration = function->node;
			return functionAddressType(node, *function, expected);
		}
		const Node* const member = findOwnMember(target.text);
		const Local* const local = findLocal(target.text);
		if (!local && member && member->kind != NodeKind::ClassFunction) {
			report(ErrorCode::NameNotFound, target.position, "メソッドとプロパティに addressof は使えません");
			return ValueType::Unknown;
		}
		if (local) {
			const DefinitionMatch match = findVisible(target.text);
			if (local->isParameter) {
				report(ErrorCode::AddressOfParameter, target.position, "引数 '" + target.text + "' に addressof は使えません");
				return ValueType::Unknown;
			}
			if ((member && member->kind == NodeKind::ClassFunction) || (match.definition && isFunction(*match.definition))) {
				report(ErrorCode::AmbiguousAddressOf, target.position, "'" + target.text + "' は変数と関数の両方にあり、addressof の対象を決められません");
				return ValueType::Unknown;
			}
		}
		const Resolved resolved = resolveName(target);
		node.declaration = target.declaration;
		if (resolved.local) {
			target.type = resolved.local->type;
			return ValueType::VariablePointer;
		}
		if (!resolved.definition) return ValueType::Unknown;
		if (isFunction(*resolved.definition)) return functionAddressType(node, *resolved.definition, expected);
		return nameType(target, resolved);
	}

	/// <summary>if 式の型を返す。</summary>
	Type ifExpressionType(Node& node, Type expected)
	{
		const Flow flow = checkIf(node, true, expected);
		if (flow.kind == FlowKind::Value) return flow.type;
		report(ErrorCode::IfExpressionWithoutValue, node.position, "値を返さない if を、式の中で値として使っています");
		return ValueType::Unknown;
	}

	std::vector<SemanticSource>& sources_;
	const std::vector<Reference>& references_;
	const Options& options_;
	std::deque<Definition> definitions_;
	std::deque<Definition> memberDefinitions_; // クラスのメソッド・関数・コンストラクタ
	std::unordered_map<const Node*, ClassInfo> classes_;
	std::unordered_map<const Node*, const Definition*> methods_; // メソッドとクラスの関数の宣言から、定義を探す
	std::unordered_map<const Node*, const Definition*> functionPointers_; // 関数ポインタ型の宣言から、定義を探す
	std::unordered_map<const Node*, const Node*> memberClasses_; // メンバーから、宣言したクラスを探す
	std::unordered_map<const Node*, std::string_view> missingTypes_; // 参照していない DLL の型を使うノードと、DLL のファイル名
	std::map<std::string_view, Package, std::less<>> packages_;
	std::map<std::string_view, std::unordered_map<std::string_view, ReferencedDefinition>, std::less<>> referencedPackages_;
	std::vector<std::vector<std::string_view>> visiblePackages_;
	std::vector<const Definition*> entrypoints_;
	const Node* exception_ = nullptr; // 組み込みの Exception の宣言

	// 処理中のソースと関数の状態
	size_t sourceIndex_ = 0;
	const Definition* function_ = nullptr;
	const Node* class_ = nullptr; // 調べている本体を持つクラス
	BodyKind body_ = BodyKind::Function;
	std::vector<Scope> scopes_;
	std::vector<Loop> loops_;
	std::vector<PendingExits> pendingExits_; // 調べている try ブロックまたは catch を囲む、finally のある try
	std::vector<size_t> finallyLoops_; // 調べている finally ごとの、それを囲む繰り返しの数
	std::vector<std::optional<std::pair<const Node*, size_t>>> catches_; // 調べている Catch と、その変数の有効範囲の番号。finally の中では空を積む
	std::vector<std::map<const Node*, Unusable>> moves_; // 調べている try ブロック・catch・finally ごとの、その中で移した所有権
	int tryDepth_ = 0; // 調べている位置を囲む try の数
	FlowState state_;
	FlowState exitState_; // コンストラクタの、すべての return を合わせた状態
	const Node* initializationTarget_ = nullptr; // 元の値を読まずに代入する対象
	const Node* declaredTypeTarget_ = nullptr; // null でないことを確認していても、宣言した型で扱う変数の名前
	Assignments assignments_;
	int depth_ = 0;
};

} // namespace

void analyzeSemantics(std::vector<SemanticSource>& sources, const std::vector<Reference>& references, const Options& options)
{
	Analyzer(sources, references, options).run();
}

} // namespace yca
