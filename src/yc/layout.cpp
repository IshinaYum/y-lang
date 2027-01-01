// layout.cpp : 構造体とオブジェクトのメモリ上の配置
#include "pch.h"
#include "layout.h"

#include "errors.h"
#include "program.h"

namespace yc {
namespace {

// 構造体とオブジェクトのサイズの上限
constexpr uint64_t maxStructureSize = INT32_MAX;

// オブジェクトの先頭にある、型の情報へのポインタの配置
constexpr TypeLayout objectHeader{ 8, 8 };

// オブジェクトの中にある、インタフェースの表へのポインタの配置
constexpr TypeLayout tablePointer{ 8, 8 };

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
	case ValueType::NamedFunctionPointer:
	case ValueType::Class:
	case ValueType::Interface:
	case ValueType::ComInterface:
	case ValueType::Array:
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

/// <summary>フィールドまたはプロパティを、配置の末尾に加える。</summary>
/// <param name="layout">加える先の配置。</param>
/// <param name="member">加えるものの配置。</param>
/// <param name="description">大きすぎる場合のメッセージに書く、加える先の説明。</param>
/// <returns>加えたものの位置。</returns>
uint64_t append(TypeLayout& layout, const TypeLayout& member, const std::string& description)
{
	const uint64_t offset = alignTo(layout.size, member.alignment);
	layout.size = offset + member.size;
	layout.alignment = (std::max)(layout.alignment, member.alignment);
	if (layout.size > maxStructureSize) {
		throw FatalError(ExitCode::InternalError, description + "が大きすぎます（上限は " + std::to_string(maxStructureSize) + " バイト）");
	}
	return offset;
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
		const uint64_t offset = append(result, of(*child), "構造体 '" + std::string(textOf(structure)) + "' ");
		if (i != 0) offsets_.emplace(child, offset);
	}
	result.size = alignTo(result.size, result.alignment);
	return result;
}

TypeLayout Layouts::ofObject(const yca::INode& declaration)
{
	// 派生クラスのオブジェクトは、基底クラスのオブジェクトの全体を先頭に置く。クラスが多数連なる場合があるので、再帰を使わない
	std::vector<const yca::INode*> classes;
	TypeLayout result = objectHeader;
	for (const yca::INode* current = &declaration; current; current = baseClassOf(*current)) {
		if (current->getKind() == yca::NodeKind::ReferenceClass) {
			result.size = current->getIntegerValue();
			break;
		}
		if (const auto found = structures_.find(current); found != structures_.end()) {
			result = found->second;
			break;
		}
		classes.push_back(current);
	}
	for (auto item = classes.rbegin(); item != classes.rend(); ++item) {
		const yca::INode& current = **item;
		const std::string description = "クラス '" + std::string(textOf(current)) + "' のオブジェクト";
		for (const yca::INode* target : newInterfacesOf(current)) {
			interfaceOffsets_.emplace(std::pair(&current, target), append(result, tablePointer, description));
		}
		for (uint32_t i = 1; i < current.getChildCount(); ++i) {
			const yca::INode& member = *current.getChild(i);
			if (!isStoredProperty(member)) continue;
			offsets_.emplace(&member, append(result, of(member), description));
		}
		result.size = alignTo(result.size, result.alignment);
		structures_.emplace(&current, result);
	}
	return result;
}

uint64_t Layouts::interfaceOffset(const yca::INode& declaration, const yca::INode& target)
{
	ofObject(declaration);
	for (const yca::INode* current = &declaration; current; current = baseClassOf(*current)) {
		if (current->getKind() != yca::NodeKind::ReferenceClass) {
			if (const auto found = interfaceOffsets_.find({ current, &target }); found != interfaceOffsets_.end()) return found->second;
			continue;
		}
		const yca::INode* const types = current->getChild(0);
		for (uint32_t i = 0; types && i < types->getChildCount(); ++i) {
			const yca::INode& type = *types->getChild(i);
			if (type.getTypeDeclaration() == &target) return type.getIntegerValue();
		}
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（インタフェースの表の位置が決まっていません）");
}

uint64_t Layouts::propertyOffset(const yca::INode& declaration, const yca::INode& property)
{
	if (property.getKind() == yca::NodeKind::ReferenceProperty) return property.getIntegerValue();
	ofObject(declaration);
	// 別の DLL のクラスが組み込みクラスを継承している場合は、組み込みクラスの配置がまだ決まっていないことがある
	for (const yca::INode* base = baseClassOf(declaration); base && !offsets_.contains(&property); base = baseClassOf(*base)) ofObject(*base);
	return offsets_.at(&property);
}

} // namespace yc
