// layout.cpp : 構造体のメモリ上の配置
#include "pch.h"
#include "layout.h"

#include "errors.h"
#include "program.h"

namespace yc {
namespace {

// 構造体のサイズの上限
constexpr uint64_t maxStructureSize = INT32_MAX;

/// <summary>構造体ではない型の配置を返す。</summary>
TypeLayout scalarLayout(yca::ValueType type)
{
	using yca::ValueType;
	switch (type) {
	case ValueType::Int8:
	case ValueType::UInt8:
	case ValueType::Char8:
	case ValueType::Bool:
		return { 1, 1 };
	case ValueType::Int16:
	case ValueType::UInt16:
	case ValueType::Char16:
		return { 2, 2 };
	case ValueType::Int32:
	case ValueType::UInt32:
	case ValueType::Char32:
	case ValueType::Float:
	case ValueType::Enum:
		return { 4, 4 };
	case ValueType::Int64:
	case ValueType::UInt64:
	case ValueType::Double:
	case ValueType::String8:
	case ValueType::String16:
	case ValueType::String32:
	case ValueType::Handle:
	case ValueType::VariablePointer:
	case ValueType::FunctionPointer:
		return { 8, 8 };
	case ValueType::None:
	case ValueType::Unknown:
	case ValueType::Struct:
		break;
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（サイズの決まらない型です）");
}

/// <summary>アラインメントの倍数に切り上げる。</summary>
uint64_t alignTo(uint64_t value, uint64_t alignment)
{
	return (value + alignment - 1) / alignment * alignment;
}

} // namespace

TypeLayout Layouts::of(const yca::INode& node)
{
	return node.getType() == yca::ValueType::Struct ? ofStructure(*node.getTypeDeclaration()) : scalarLayout(node.getType());
}

uint64_t Layouts::offsetOf(const yca::INode& structure, const yca::INode& field)
{
	ofStructure(structure);
	return offsets_.at(&field);
}

const TypeLayout& Layouts::ofStructure(const yca::INode& structure)
{
	// 構造体が多数連なる場合があるので、再帰を使わない
	std::vector<const yca::INode*> stack{ &structure };
	while (!stack.empty()) {
		const yca::INode& current = *stack.back();
		if (structures_.contains(&current)) {
			stack.pop_back();
			continue;
		}
		const size_t count = stack.size();
		for (uint32_t i = 0; i < current.getChildCount(); ++i) {
			const yca::INode* const child = current.getChild(i);
			if (!child || child->getType() != yca::ValueType::Struct) continue;
			if (!structures_.contains(child->getTypeDeclaration())) stack.push_back(child->getTypeDeclaration());
		}
		if (stack.size() != count) continue;
		structures_.emplace(&current, calculate(current));
		stack.pop_back();
	}
	return structures_.at(&structure);
}

TypeLayout Layouts::calculate(const yca::INode& structure)
{
	TypeLayout result;
	// 先頭の子は、継承元の型
	for (uint32_t i = 0; i < structure.getChildCount(); ++i) {
		const yca::INode* const child = structure.getChild(i);
		if (!child) continue;
		const TypeLayout member = of(*child);
		const uint64_t offset = alignTo(result.size, member.alignment);
		if (i != 0) offsets_.emplace(child, offset);
		result.size = offset + member.size;
		result.alignment = (std::max)(result.alignment, member.alignment);
		if (result.size > maxStructureSize) {
			throw FatalError(ExitCode::InternalError, "構造体 '" + std::string(textOf(structure)) + "' が大きすぎます（上限は "
				+ std::to_string(maxStructureSize) + " バイト）");
		}
	}
	result.size = alignTo(result.size, result.alignment);
	return result;
}

} // namespace yc
