// types.h : 型と、型の変換の規則
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace yca {

/// <summary>式の型。エイリアス（int など）は解決済みの型で表す。</summary>
enum class ValueType : uint8_t {
	None,    // 値がない
	Unknown, // エラーのため決まらない（後のエラーを抑えるため、どの検査も通す）
	Int8,
	Int16,
	Int32,
	Int64,
	UInt8,
	UInt16,
	UInt32,
	UInt64,
	Float,
	Double,
	Bool,
	Char8,
	Char16,
	Char32,
	String8,
	String16,
	String32,
	Handle,
};

/// <summary>型の名前を返す。</summary>
std::string_view typeName(ValueType type);

/// <summary>名前から型を探す。エイリアスは対象にしない。</summary>
std::optional<ValueType> findType(std::string_view name);

/// <summary>整数型かどうかを返す。</summary>
bool isInteger(ValueType type);

/// <summary>符号付き整数型かどうかを返す。</summary>
bool isSigned(ValueType type);

/// <summary>整数型または浮動小数点型かどうかを返す。</summary>
bool isNumeric(ValueType type);

/// <summary>文字列型かどうかを返す。</summary>
bool isString(ValueType type);

/// <summary>整数型のビット数を返す。整数型でない場合は 0。</summary>
uint32_t integerBits(ValueType type);

/// <summary>暗黙的に変換できるかどうかを返す（syntax.md の「6.1 型の暗黙変換」）。同じ型と Unknown は true。</summary>
bool canConvert(ValueType from, ValueType to);

/// <summary>cast で変換できるかどうかを返す（syntax.md の「6.2 型の明示的変換」）。同じ型と Unknown は true。</summary>
bool canCast(ValueType from, ValueType to);

/// <summary>両側の型を揃えた型を返す（operators.md の「算術演算子」）。揃えられない場合は空。</summary>
std::optional<ValueType> commonType(ValueType left, ValueType right);

} // namespace yca
