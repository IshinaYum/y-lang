// types.cpp : 型と、型の変換の規則
#include "pch.h"
#include "types.h"

#include <unordered_map>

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

/// <summary>文字型かどうかを返す。</summary>
bool isCharacter(Type type)
{
	return type == ValueType::Char8 || type == ValueType::Char16 || type == ValueType::Char32;
}

/// <summary>addressof の結果の型かどうかを返す。</summary>
bool isPointer(Type type)
{
	return type == ValueType::VariablePointer || type == ValueType::FunctionPointer;
}

} // namespace

std::string_view typeName(Type type)
{
	if (type.declaration) return type.declaration->text;
	for (const TypeEntry& entry : entries) {
		if (entry.type == type.kind) return entry.name;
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
	if (from == ValueType::Float) return to == ValueType::Double;
	if (isPointer(from)) return to == ValueType::Handle;
	if (from.kind == ValueType::Class && to.kind == ValueType::Class) return isSameOrDerived(*from.declaration, *to.declaration);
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
	if (from.kind == ValueType::Class) return canConvert(from, to);
	return from == ValueType::Handle && isInteger(to);
}

std::optional<Type> commonType(Type left, Type right)
{
	if (left == ValueType::Unknown || right == ValueType::Unknown) return ValueType::Unknown;
	if (canConvert(left, right)) return right;
	if (canConvert(right, left)) return left;
	return std::nullopt;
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

bool isVisibleOutside(Access access)
{
	return access == Access::Public || access == Access::Publicted || access == Access::Protected || access == Access::Instance;
}

Type declaredType(const Node& declaration)
{
	if (isStruct(declaration)) return { ValueType::Struct, declaration };
	if (isEnum(declaration)) return { ValueType::Enum, declaration };
	if (isClass(declaration)) return { ValueType::Class, declaration };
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
	return list ? list->children[0] : nullptr;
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
	struct Item {
		const Node* structure;
		size_t next; // 次に調べる子の番号
	};
	std::vector<const Node*> result;
	std::unordered_map<const Node*, bool> isFinished; // 調べている途中の構造体は false
	std::vector<Item> stack;
	for (const Node* start : structures) {
		if (!isFinished.emplace(start, false).second) continue;
		stack.push_back({ start, 0 });
		while (!stack.empty()) {
			Item& item = stack.back();
			const Node& structure = *item.structure;
			if (item.next == structure.children.size()) {
				isFinished[&structure] = true;
				result.push_back(&structure);
				stack.pop_back();
				continue;
			}
			Node* type = structure.children[item.next++];
			if (type && type->kind == NodeKind::Field) type = type->children[0];
			if (!type || type->type.kind != ValueType::Struct) continue;
			const auto [found, inserted] = isFinished.emplace(type->type.declaration, false);
			if (inserted) {
				stack.push_back({ type->type.declaration, 0 });
			} else if (!found->second) {
				onCycle(structure, *type);
			}
		}
	}
	return result;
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
