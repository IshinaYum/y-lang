// types.h : 型と、型の変換の規則
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "yca.h"

namespace yca {

struct Node;

/// <summary>式や宣言の型。種類と宣言の両方が同じ場合に、同じ型とする。配列の場合は、要素の型と、要素の const と $ が同じ場合に、同じ型とする。null を許すかどうかも区別する。</summary>
struct Type {
	/// <summary>種類。</summary>
	ValueType kind = ValueType::None;
	/// <summary>Struct・Enum・Class・Interface・ComInterface・NamedFunctionPointer の場合は、宣言のノード。Array の場合は、配列の型を書いた Type のノード。それ以外は nullptr。</summary>
	const Node* declaration = nullptr;
	/// <summary>「?」の付いた、null を許す型かどうか。文字列型は null を持てるが、常に false。</summary>
	bool isNullable = false;

	/// <summary>型の無い状態で作る。</summary>
	constexpr Type() = default;
	/// <summary>宣言を持たない型を作る。ValueType と同じように書けるように、暗黙に変換する。</summary>
	constexpr Type(ValueType valueKind) : kind(valueKind)
	{
	}
	/// <summary>構造体・列挙・クラス・インタフェース・配列・関数ポインタの型を作る。</summary>
	constexpr Type(ValueType valueKind, const Node& node) : kind(valueKind), declaration(&node)
	{
	}
	/// <summary>同じ型かどうかを返す。</summary>
	bool operator==(const Type& other) const
	{
		return kind == other.kind && isNullable == other.isNullable && (declaration == other.declaration || (kind == ValueType::Array && isSameArray(other)));
	}

private:
	/// <summary>どちらも配列の場合に、要素の型と、要素の const と $ が同じかどうかを返す。</summary>
	bool isSameArray(const Type& other) const;
};

/// <summary>「?」を除いた型を返す。</summary>
Type withoutNull(Type type);

/// <summary>null を値に持てる型（「?」の付いた型と文字列型）かどうかを返す。</summary>
bool acceptsNull(Type type);

/// <summary>型の名前を返す。</summary>
std::string typeName(Type type);

/// <summary>名前からプリミティブ型を探す。エイリアスは対象にしない。</summary>
std::optional<Type> findType(std::string_view name);

/// <summary>整数型かどうかを返す。</summary>
bool isInteger(Type type);

/// <summary>符号付き整数型かどうかを返す。</summary>
bool isSigned(Type type);

/// <summary>整数型または浮動小数点型かどうかを返す。</summary>
bool isNumeric(Type type);

/// <summary>文字列型かどうかを返す。</summary>
bool isString(Type type);

/// <summary>文字型かどうかを返す。</summary>
bool isCharacter(Type type);

/// <summary>整数型のビット数を返す。整数型でない場合は 0。</summary>
uint32_t integerBits(Type type);

/// <summary>暗黙的に変換できるかどうかを返す（syntax.md の「6.1 型の暗黙変換」）。同じ型と Unknown は true。</summary>
bool canConvert(Type from, Type to);

/// <summary>cast で変換できるかどうかを返す（syntax.md の「6.2 型の明示的変換」）。同じ型と Unknown は true。</summary>
bool canCast(Type from, Type to);

/// <summary>両側の型を揃えた型を返す（operators.md の「算術演算子」）。揃えられない場合は空。</summary>
std::optional<Type> commonType(Type left, Type right);

/// <summary>COM の組み込み操作（com.adopt など）の名前かどうかを返す。</summary>
/// <param name="name">「com.」より後の名前。</param>
bool isComOperationName(std::string_view name);

/// <summary>com interface に宣言できない、IUnknown のメソッドの名前かどうかを返す。</summary>
bool isUnknownMethodName(std::string_view name);

/// <summary>構造体の宣言かどうかを返す。</summary>
bool isStruct(const Node& declaration);

/// <summary>列挙の宣言かどうかを返す。</summary>
bool isEnum(const Node& declaration);

/// <summary>クラスの宣言かどうかを返す。</summary>
bool isClass(const Node& declaration);

/// <summary>インタフェースの宣言かどうかを返す。</summary>
bool isInterface(const Node& declaration);

/// <summary>COM インタフェースの宣言かどうかを返す。通常のインタフェースの場合は false。</summary>
bool isComInterface(const Node& declaration);

/// <summary>関数ポインタ型の宣言かどうかを返す。</summary>
bool isFunctionPointer(const Node& declaration);

/// <summary>名前を宣言した関数ポインタ型かどうかを返す。addressof の結果を型のない変数で受け取ったものは含まない。</summary>
bool isFunctionPointer(Type type);

/// <summary>「?」を付けられる型かどうかを返す。</summary>
bool canBeNullable(Type type);

/// <summary>COM メソッドの引数と戻り値に使える型かどうかを返す（com.md の「2. ABI と呼び出し」）。誤りのために決まらない型は true。</summary>
/// <remarks>構造体の場合は、すべてのフィールドも調べる。構造体が循環していないこと。</remarks>
bool isComAbiType(Type type);

/// <summary>クラスまたはインタフェースの型かどうかを返す。COM インタフェースの場合は false。</summary>
bool isClassOrInterface(Type type);

/// <summary>オブジェクトを指す型（クラス・インタフェース・配列・COM インタフェース）かどうかを返す。所有権の対象になる。</summary>
bool isObject(Type type);

/// <summary>所有権の対象になる型（オブジェクトを指す型と文字列型）かどうかを返す。</summary>
/// <remarks>文字列型では、オブジェクトと異なり、所有権のないプロパティと配列の要素も宣言できる。</remarks>
bool isOwnable(Type type);

/// <summary>配列の要素の型を書いた、Type のノードを返す。</summary>
/// <param name="array">配列の型。</param>
const Node& elementOf(Type array);

/// <summary>配列の場合は要素の型、それ以外の場合はそのままの型を返す。宣言のある型を使っているかどうかを調べるときに使う。</summary>
Type withoutArray(Type type);

/// <summary>別のコンパイル単位から参照できることがある、メンバーのアクセス修飾子かどうかを返す。</summary>
bool isVisibleOutside(Access access);

/// <summary>構造体・列挙・クラス・インタフェース・COM インタフェース・関数ポインタ型の宣言が表す型を返す。それ以外の宣言の場合は None。</summary>
Type declaredType(const Node& declaration);

/// <summary>構造体の継承元の宣言を返す。無い場合は nullptr。</summary>
const Node* baseOf(const Node& structure);

/// <summary>クラスの継承元のクラスを書いた、型のノードを返す。無い場合は nullptr。誤りのために型が決まらない場合も、そのノードを返す。</summary>
Node* baseTypeOf(const Node& declaration);

/// <summary>クラスの継承元のクラスの宣言を返す。無い場合と、継承元に誤りがある場合は nullptr。</summary>
const Node* baseClassOf(const Node& declaration);

/// <summary>クラスが、指定したクラスと同じか、その派生クラスかどうかを返す。</summary>
bool isSameOrDerived(const Node& declaration, const Node& base);

/// <summary>宣言に書いたインタフェースと、その継承元のすべてを、重複を除いて返す。基底クラスのものは含まない。</summary>
/// <param name="declaration">クラスまたはインタフェース。</param>
std::vector<const Node*> interfacesOf(const Node& declaration);

/// <summary>クラスが、基底クラスでは実装していない、新しく実装するインタフェースを返す。</summary>
std::vector<const Node*> newInterfacesOf(const Node& declaration);

/// <summary>基底クラスも含めて、インタフェースを実装または継承しているかどうかを返す。同じインタフェースの場合は true。</summary>
/// <param name="declaration">クラスまたはインタフェース。</param>
bool implements(const Node& declaration, const Node& target);

/// <summary>クラスのメンバーが、インタフェースを実装したもので、派生クラスで置き換えられるかどうかを返す。</summary>
/// <param name="member">プロパティ・メソッド・クラスの関数。</param>
/// <param name="owner">メンバーを宣言したクラス。</param>
bool isImplementation(const Node& member, const Node& owner);

/// <summary>プロパティに代入できる範囲を返す。代入できないプロパティの場合は None。</summary>
Access setterAccessOf(const Node& property);

/// <summary>構造体のフィールドを、継承元も含めて名前で探す。無い場合は nullptr。</summary>
const Node* findField(const Node* structure, std::string_view name);

/// <summary>列挙のメンバーを名前で探す。無い場合は nullptr。</summary>
const Node* findEnumMember(const Node& enumeration, std::string_view name);

/// <summary>構造体を、使われる側が先になる順に並べる。自分自身を含む箇所は、並べる前に処理して取り除く。</summary>
/// <remarks>構造体が多数連なる場合があるので、再帰を使わない。</remarks>
/// <param name="structures">対象の構造体。使われている構造体も結果に含める。</param>
/// <param name="onCycle">循環の原因になった、継承元またはフィールドの型のノードと、それを持つ構造体を受け取る処理。</param>
std::vector<const Node*> orderStructures(const std::vector<const Node*>& structures, const std::function<void(const Node& structure, Node& type)>& onCycle);

/// <summary>クラスを、継承元が先になる順に並べる。自分自身を継承する箇所は、並べる前に処理して取り除く。</summary>
/// <remarks>クラスが多数連なる場合があるので、再帰を使わない。</remarks>
/// <param name="classes">対象のクラス。継承元のクラスも結果に含める。</param>
/// <param name="onCycle">循環の原因になった継承元の型のノードと、それを持つクラスを受け取る処理。</param>
std::vector<const Node*> orderClasses(const std::vector<const Node*>& classes, const std::function<void(const Node& declaration, Node& type)>& onCycle);

/// <summary>インタフェースを、継承元が先になる順に並べる。自分自身を継承する箇所は、並べる前に処理して取り除く。再帰は使わない。</summary>
/// <param name="interfaces">対象のインタフェース。継承元のインタフェースも結果に含める。</param>
/// <param name="onCycle">循環の原因になった継承元の型のノードと、それを持つインタフェースを受け取る処理。</param>
std::vector<const Node*> orderInterfaces(const std::vector<const Node*>& interfaces, const std::function<void(const Node& declaration, Node& type)>& onCycle);

} // namespace yca
