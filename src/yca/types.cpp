// types.cpp : 型と、型の変換の規則
#include "pch.h"
#include "types.h"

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
bool isFloating(ValueType type)
{
	return type == ValueType::Float || type == ValueType::Double;
}

/// <summary>文字型かどうかを返す。</summary>
bool isCharacter(ValueType type)
{
	return type == ValueType::Char8 || type == ValueType::Char16 || type == ValueType::Char32;
}

} // namespace

std::string_view typeName(ValueType type)
{
	for (const TypeEntry& entry : entries) {
		if (entry.type == type) return entry.name;
	}
	return type == ValueType::None ? "none" : "unknown";
}

std::optional<ValueType> findType(std::string_view name)
{
	for (const TypeEntry& entry : entries) {
		if (entry.name == name) return entry.type;
	}
	return std::nullopt;
}

bool isInteger(ValueType type)
{
	return integerBits(type) != 0;
}

bool isSigned(ValueType type)
{
	return type == ValueType::Int8 || type == ValueType::Int16 || type == ValueType::Int32 || type == ValueType::Int64;
}

bool isNumeric(ValueType type)
{
	return isInteger(type) || isFloating(type);
}

bool isString(ValueType type)
{
	return type == ValueType::String8 || type == ValueType::String16 || type == ValueType::String32;
}

uint32_t integerBits(ValueType type)
{
	switch (type) {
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

bool canConvert(ValueType from, ValueType to)
{
	if (from == to || from == ValueType::Unknown || to == ValueType::Unknown) return true;
	if (from == ValueType::Float) return to == ValueType::Double;
	if (!isInteger(from)) return false;

	const uint32_t bits = integerBits(from);
	if (to == ValueType::Double) return bits <= 32;
	if (to == ValueType::Float) return bits <= 16;
	if (!isInteger(to) || bits >= integerBits(to)) return false;
	// 符号付きから符号なしへは変換しない
	return isSigned(to) || !isSigned(from);
}

bool canCast(ValueType from, ValueType to)
{
	if (from == to || from == ValueType::Unknown || to == ValueType::Unknown) return true;
	if (isInteger(from)) return isNumeric(to) || isCharacter(to) || to == ValueType::Handle;
	if (isFloating(from)) return isNumeric(to);
	if (isCharacter(from)) return isInteger(to) || isCharacter(to);
	return from == ValueType::Handle && isInteger(to);
}

std::optional<ValueType> commonType(ValueType left, ValueType right)
{
	if (left == ValueType::Unknown || right == ValueType::Unknown) return ValueType::Unknown;
	if (canConvert(left, right)) return right;
	if (canConvert(right, left)) return left;
	return std::nullopt;
}

} // namespace yca
