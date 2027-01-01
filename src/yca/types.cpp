// types.cpp : 型と、型の変換の規則
#include "pch.h"
#include "types.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#include "ast.h"

namespace yca {
namespace {

/// <summary>型と名前の組。</summary>
struct TypeEntry {
	/// <summary>型。</summary>
	ValueType type;
	/// <summary>名前。</summary>
	std::string_view name;
};

constexpr TypeEntry entries[] = {
	{ ValueType::Int8, "int8" },
	{ ValueType::Int16, "int16" },
	{ ValueType::Int32, "int32" },
	{ ValueType::Int64, "int64" },
	{ ValueType::UInt8, "uint8" },
	{ ValueType::UInt16, "uint16" },
	{ ValueType::UInt32, "uint32" },
	{ ValueType::UInt64, "uint64" },
	{ ValueType::Float, "float" },
	{ ValueType::Double, "double" },
	{ ValueType::Bool, "bool" },
	{ ValueType::Char8, "char8" },
	{ ValueType::Char16, "char16" },
	{ ValueType::Char32, "char32" },
	{ ValueType::String8, "string8" },
	{ ValueType::String16, "string16" },
	{ ValueType::String32, "string32" },
	{ ValueType::Handle, "handle" },
};

/// <summary>浮動小数点型かどうかを返す。</summary>
bool isFloating(Type type)
{
	return type == ValueType::Float || type == ValueType::Double;
}

/// <summary>addressof の結果の型かどうかを返す。</summary>
bool isPointer(Type type)
{
	return type == ValueType::VariablePointer || type == ValueType::FunctionPointer;
}

/// <summary>型の宣言を、使われる側が先になる順に並べる。型が多数連なる場合があるので、再帰を使わない。</summary>
/// <param name="starts">対象の宣言。使われている宣言も結果に含める。</param>
/// <param name="kind">たどる型の種類。</param>
/// <param name="count">宣言が使う型の数を返す処理。</param>
/// <param name="typeAt">宣言が使う型のノードを、番号から返す処理。無い場合は nullptr を返す。</param>
/// <param name="onCycle">循環の原因になった型のノードと、それを使う宣言を受け取る処理。</param>
template <typename Count, typename TypeAt>
std::vector<const Node*> orderDeclarations(const std::vector<const Node*>& starts, ValueType kind, Count count, TypeAt typeAt,
	const std::function<void(const Node& declaration, Node& type)>& onCycle)
{
	struct Item {
		const Node* declaration;
		size_t next; // 次に調べる型の番号
	};
	std::vector<const Node*> result;
	std::unordered_map<const Node*, bool> isFinished; // 調べている途中の宣言は false
	std::vector<Item> stack;
	for (const Node* start : starts) {
		if (!isFinished.emplace(start, false).second) continue;
		stack.push_back({ start, 0 });
		while (!stack.empty()) {
			Item& item = stack.back();
			const Node& declaration = *item.declaration;
			if (item.next == count(declaration)) {
				isFinished[&declaration] = true;
				result.push_back(&declaration);
				stack.pop_back();
				continue;
			}
			Node* const type = typeAt(declaration, item.next++);
			if (!type || type->type.kind != kind) continue;
			const auto [found, inserted] = isFinished.emplace(type->type.declaration, false);
			if (inserted) {
				stack.push_back({ type->type.declaration, 0 });
			} else if (!found->second) {
				onCycle(declaration, *type);
			}
		}
	}
	return result;
}

} // namespace

bool Type::isSameArray(const Type& other) const
{
	if (!declaration || !other.declaration) return false;
	const Node& element = elementOf(*this);
	const Node& otherElement = elementOf(other);
	return element.type == otherElement.type && element.isConst == otherElement.isConst && element.has(NodeFlagOwner) == otherElement.has(NodeFlagOwner);
}

Type withoutNull(Type type)
{
	type.isNullable = false;
	return type;
}

bool acceptsNull(Type type)
{
	return type.isNullable || isString(type);
}

std::string typeName(Type type)
{
	if (type.isNullable) return typeName(withoutNull(type)) + "?";
	if (type.kind == ValueType::Array) {
		const Node& element = elementOf(type);
		return std::string("array<") + (element.isConst ? "const " : "") + (element.has(NodeFlagOwner) ? "$" : "") + typeName(element.type) + ">";
	}
	if (type.declaration) return type.declaration->text;
	for (const TypeEntry& entry : entries) {
		if (entry.type == type.kind) return std::string(entry.name);
	}
	if (type == ValueType::VariablePointer) return "変数ポインタ";
	if (type == ValueType::FunctionPointer) return "関数ポインタ";
	return type == ValueType::None ? "none" : "unknown";
}

std::optional<Type> findType(std::string_view name)
{
	for (const TypeEntry& entry : entries) {
		if (entry.name == name) return entry.type;
	}
	return std::nullopt;
}

bool isInteger(Type type)
{
	return integerBits(type) != 0;
}

bool isSigned(Type type)
{
	return type == ValueType::Int8 || type == ValueType::Int16 || type == ValueType::Int32 || type == ValueType::Int64;
}

bool isNumeric(Type type)
{
	return isInteger(type) || isFloating(type);
}

bool isString(Type type)
{
	return type == ValueType::String8 || type == ValueType::String16 || type == ValueType::String32;
}

bool isCharacter(Type type)
{
	return type == ValueType::Char8 || type == ValueType::Char16 || type == ValueType::Char32;
}

uint32_t integerBits(Type type)
{
	switch (type.kind) {
	case ValueType::Int8:
	case ValueType::UInt8:
		return 8;
	case ValueType::Int16:
	case ValueType::UInt16:
		return 16;
	case ValueType::Int32:
	case ValueType::UInt32:
		return 32;
	case ValueType::Int64:
	case ValueType::UInt64:
		return 64;
	default:
		return 0;
	}
}

bool canConvert(Type from, Type to)
{
	if (from == to || from == ValueType::Unknown || to == ValueType::Unknown) return true;
	if (isFunctionPointer(from) && to == ValueType::Handle) return true; // null は 0 になる
	if (from.isNullable && !to.isNullable) return false;
	if (to.isNullable) return canConvert(withoutNull(from), withoutNull(to));
	if (from == ValueType::Float) return to == ValueType::Double;
	if (isPointer(from)) return to == ValueType::Handle;
	if (from.kind == ValueType::Class && to.kind == ValueType::Class) return isSameOrDerived(*from.declaration, *to.declaration);
	if (from.kind == ValueType::Array && to.kind == ValueType::Array) {
		// 要素を変更できない配列としては、どちらの配列も使える
		const Node& element = elementOf(from);
		const Node& target = elementOf(to);
		return target.isConst && element.type == target.type && element.has(NodeFlagOwner) == target.has(NodeFlagOwner);
	}
	if (isClassOrInterface(from) && to.kind == ValueType::Interface) return implements(*from.declaration, *to.declaration);
	if (!isInteger(from)) return false;

	const uint32_t bits = integerBits(from);
	if (to == ValueType::Double) return bits <= 32;
	if (to == ValueType::Float) return bits <= 16;
	if (!isInteger(to) || bits >= integerBits(to)) return false;
	// 符号付きから符号なしへは変換しない
	return isSigned(to) || !isSigned(from);
}

bool canCast(Type from, Type to)
{
	if (from == to || from == ValueType::Unknown || to == ValueType::Unknown) return true;
	if (isInteger(from)) return isNumeric(to) || isCharacter(to) || to == ValueType::Handle;
	if (isFloating(from)) return isNumeric(to);
	if (isCharacter(from)) return isInteger(to) || isCharacter(to);
	if (isPointer(from)) return to == ValueType::Handle;
	if (from.kind == ValueType::Enum) return isInteger(to);
	if (isObject(from) || isFunctionPointer(from)) return canConvert(from, to);
	// 値が 0 の場合があるので、null を許す関数ポインタ型にだけ変換できる
	return from == ValueType::Handle && (isInteger(to) || (isFunctionPointer(to) && to.isNullable));
}

std::optional<Type> commonType(Type left, Type right)
{
	if (left == ValueType::Unknown || right == ValueType::Unknown) return ValueType::Unknown;
	// handle には「?」が付かないので、null を許すかどうかを揃えない
	if (left != ValueType::Handle && right != ValueType::Handle) left.isNullable = right.isNullable = left.isNullable || right.isNullable;
	if (canConvert(left, right)) return right;
	if (canConvert(right, left)) return left;
	return std::nullopt;
}

bool isComOperationName(std::string_view name)
{
	constexpr std::string_view names[] = { "adopt", "borrow", "pointer", "iid", "addRef", "query" };
	return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

bool isUnknownMethodName(std::string_view name)
{
	return name == "QueryInterface" || name == "AddRef" || name == "Release";
}

bool isStruct(const Node& declaration)
{
	return declaration.kind == NodeKind::Struct || declaration.kind == NodeKind::ReferenceStruct;
}

bool isEnum(const Node& declaration)
{
	return declaration.kind == NodeKind::Enum || declaration.kind == NodeKind::ReferenceEnum;
}

bool isClass(const Node& declaration)
{
	return declaration.kind == NodeKind::Class || declaration.kind == NodeKind::ReferenceClass;
}

bool isInterface(const Node& declaration)
{
	return declaration.kind == NodeKind::Interface || declaration.kind == NodeKind::ReferenceInterface;
}

bool isComInterface(const Node& declaration)
{
	return declaration.kind == NodeKind::ComInterface || declaration.kind == NodeKind::ReferenceComInterface;
}

bool isFunctionPointer(const Node& declaration)
{
	return declaration.kind == NodeKind::FunctionPointer || declaration.kind == NodeKind::ReferenceFunctionPointer;
}

bool isFunctionPointer(Type type)
{
	return type.kind == ValueType::NamedFunctionPointer;
}

bool canBeNullable(Type type)
{
	return isObject(type) || isFunctionPointer(type);
}

bool isComAbiType(Type type)
{
	// 構造体が多数連なる場合があるので、再帰を使わない
	std::vector<Type> stack{ type };
	std::unordered_set<const Node*> visited;
	while (!stack.empty()) {
		const Type current = stack.back();
		stack.pop_back();
		if (current.kind == ValueType::Struct) {
			if (!visited.insert(current.declaration).second) continue;
			for (const Node* child : current.declaration->children) {
				if (child) stack.push_back(child->kind == NodeKind::Field ? child->children[0]->type : child->type);
			}
		} else if (!isNumeric(current) && current != ValueType::Handle && current != ValueType::Unknown) {
			return false;
		}
	}
	return true;
}

bool isClassOrInterface(Type type)
{
	return type.kind == ValueType::Class || type.kind == ValueType::Interface;
}

bool isObject(Type type)
{
	return isClassOrInterface(type) || type.kind == ValueType::Array || type.kind == ValueType::ComInterface;
}

bool isOwnable(Type type)
{
	return isObject(type) || isString(type);
}

const Node& elementOf(Type array)
{
	return *array.declaration->children[0];
}

Type withoutArray(Type type)
{
	return type.kind == ValueType::Array ? elementOf(type).type : type;
}

bool isVisibleOutside(Access access)
{
	return access == Access::Public || access == Access::Publicted || access == Access::Protected || access == Access::Instance;
}

Type declaredType(const Node& declaration)
{
	if (isStruct(declaration)) return { ValueType::Struct, declaration };
	if (isEnum(declaration)) return { ValueType::Enum, declaration };
	if (isClass(declaration)) return { ValueType::Class, declaration };
	if (isInterface(declaration)) return { ValueType::Interface, declaration };
	if (isComInterface(declaration)) return { ValueType::ComInterface, declaration };
	if (isFunctionPointer(declaration)) return { ValueType::NamedFunctionPointer, declaration };
	return {};
}

const Node* baseOf(const Node& structure)
{
	const Node* const base = structure.children[0];
	return base && base->type.kind == ValueType::Struct ? base->type.declaration : nullptr;
}

Node* baseTypeOf(const Node& declaration)
{
	const Node* const list = declaration.children[0];
	return list && list->children[0]->type.kind != ValueType::Interface ? list->children[0] : nullptr;
}

const Node* baseClassOf(const Node& declaration)
{
	const Node* const base = baseTypeOf(declaration);
	return base && base->type.kind == ValueType::Class ? base->type.declaration : nullptr;
}

bool isSameOrDerived(const Node& declaration, const Node& base)
{
	const Node* current = &declaration;
	while (current && current != &base) current = baseClassOf(*current);
	return current != nullptr;
}

std::vector<const Node*> interfacesOf(const Node& declaration)
{
	std::vector<const Node*> result;
	std::unordered_set<const Node*> found;
	std::vector<const Node*> stack{ &declaration };
	while (!stack.empty()) {
		const Node& current = *stack.back();
		stack.pop_back();
		if (&current != &declaration) {
			if (!found.insert(&current).second) continue;
			result.push_back(&current);
		}
		if (!current.children[0]) continue;
		const std::vector<Node*>& types = current.children[0]->children;
		for (auto type = types.rbegin(); type != types.rend(); ++type) {
			if ((*type)->type.kind == ValueType::Interface) stack.push_back((*type)->type.declaration);
		}
	}
	return result;
}

std::vector<const Node*> newInterfacesOf(const Node& declaration)
{
	std::vector<const Node*> result = interfacesOf(declaration);
	if (const Node* const base = result.empty() ? nullptr : baseClassOf(declaration)) {
		std::erase_if(result, [&](const Node* item) { return implements(*base, *item); });
	}
	return result;
}

bool implements(const Node& declaration, const Node& target)
{
	for (const Node* current = &declaration; current; current = baseClassOf(*current)) {
		if (current == &target) return true;
		if (!current->children[0]) continue;
		const std::vector<const Node*> interfaces = interfacesOf(*current);
		if (std::find(interfaces.begin(), interfaces.end(), &target) != interfaces.end()) return true;
	}
	return false;
}

bool isImplementation(const Node& member, const Node& owner)
{
	if (member.has(NodeFlagOverride)) return true;
	if (!owner.children[0]) return false;
	for (const Node* item : newInterfacesOf(owner)) {
		if (std::any_of(item->children.begin() + 1, item->children.end(), [&](const Node* required) { return required->text == member.text; })) return true;
	}
	return false;
}

Access setterAccessOf(const Node& property)
{
	if (property.children[3]) return property.children[3]->access;
	return property.has(NodeFlagAccessor) || property.has(NodeFlagReadonly) ? Access::None : property.access;
}

const Node* findField(const Node* structure, std::string_view name)
{
	for (; structure; structure = baseOf(*structure)) {
		for (size_t i = 1; i < structure->children.size(); ++i) {
			const Node* const field = structure->children[i];
			if (field->kind == NodeKind::Field && field->text == name) return field;
		}
	}
	return nullptr;
}

const Node* findEnumMember(const Node& enumeration, std::string_view name)
{
	for (const Node* member : enumeration.children) {
		if (member->kind == NodeKind::EnumMember && member->text == name) return member;
	}
	return nullptr;
}

std::vector<const Node*> orderStructures(const std::vector<const Node*>& structures, const std::function<void(const Node& structure, Node& type)>& onCycle)
{
	const auto typeAt = [](const Node& structure, size_t index) {
		Node* const child = structure.children[index];
		return child && child->kind == NodeKind::Field ? child->children[0] : child;
	};
	return orderDeclarations(structures, ValueType::Struct, [](const Node& structure) { return structure.children.size(); }, typeAt, onCycle);
}

std::vector<const Node*> orderInterfaces(const std::vector<const Node*>& interfaces, const std::function<void(const Node& declaration, Node& type)>& onCycle)
{
	const auto count = [](const Node& declaration) { return declaration.children[0] ? declaration.children[0]->children.size() : 0; };
	return orderDeclarations(interfaces, ValueType::Interface, count, [](const Node& declaration, size_t index) { return declaration.children[0]->children[index]; }, onCycle);
}

std::vector<const Node*> orderClasses(const std::vector<const Node*>& classes, const std::function<void(const Node& declaration, Node& type)>& onCycle)
{
	std::vector<const Node*> result;
	std::unordered_map<const Node*, bool> isFinished; // 調べている途中のクラスは false
	for (const Node* start : classes) {
		std::vector<const Node*> path;
		const Node* current = start;
		while (current && isFinished.emplace(current, false).second) {
			path.push_back(current);
			current = baseClassOf(*current);
		}
		if (current && !isFinished.at(current)) onCycle(*path.back(), *baseTypeOf(*path.back()));
		for (auto item = path.rbegin(); item != path.rend(); ++item) {
			isFinished[*item] = true;
			result.push_back(*item);
		}
	}
	return result;
}

} // namespace yca
