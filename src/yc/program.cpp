// program.cpp : コード生成の対象になる、コンパイル単位全体の情報
#include "pch.h"
#include "program.h"

#include <algorithm>

#include "errors.h"

namespace yc {
namespace {

/// <summary>制御文字を含むかどうかを返す。</summary>
bool hasControlCharacter(std::string_view text)
{
	return std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
}

/// <summary>ASCII の大文字を小文字にした名前を返す。DLL の名前は、大文字と小文字を区別しないため。</summary>
std::string toLower(std::string_view name)
{
	std::string result(name);
	for (char& c : result) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	}
	return result;
}

/// <summary>参照していない DLL の型を使う引数があるかどうかを返す。その関数は、意味解析で使えないことを確認済み。</summary>
bool hasUnknownType(const yca::INode& parameters)
{
	for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
		if (parameters.getChild(i)->getType() == yca::ValueType::Unknown) return true;
	}
	return false;
}

} // namespace

std::string_view textOf(const yca::INode& node)
{
	uint32_t length = 0;
	const char* text = node.getText(&length);
	return { text, length };
}

std::string_view detailOf(const yca::INode& node)
{
	uint32_t length = 0;
	const char* text = node.getDetail(&length);
	return { text, length };
}

bool hasFlag(const yca::INode& node, yca::NodeFlag flag)
{
	return (node.getFlags() & flag) != 0;
}

bool isClass(const yca::INode& node)
{
	return node.getKind() == yca::NodeKind::Class || node.getKind() == yca::NodeKind::ReferenceClass;
}

const yca::INode* baseTypeOf(const yca::INode& declaration)
{
	const yca::INode* const list = declaration.getChild(0);
	const yca::INode* const type = list ? list->getChild(0) : nullptr;
	// 参照する DLL のクラスの、使わない継承元の型は、決まっていないことがある
	return type && type->getType() == yca::ValueType::Class ? type : nullptr;
}

const yca::INode* baseClassOf(const yca::INode& declaration)
{
	const yca::INode* const type = baseTypeOf(declaration);
	return type ? type->getTypeDeclaration() : nullptr;
}

bool isProperty(const yca::INode& node)
{
	return node.getKind() == yca::NodeKind::Property || node.getKind() == yca::NodeKind::ReferenceProperty;
}

bool isStoredProperty(const yca::INode& node)
{
	return isProperty(node) && !hasFlag(node, yca::NodeFlagAccessor) && !hasFlag(node, yca::NodeFlagStatic);
}

bool isVisibleOutside(yca::Access access)
{
	using yca::Access;
	return access == Access::Public || access == Access::Publicted || access == Access::Protected || access == Access::Instance;
}

std::string_view primitiveTypeName(yca::ValueType type)
{
	using yca::ValueType;
	switch (type) {
	case ValueType::Int8: return "int8";
	case ValueType::Int16: return "int16";
	case ValueType::Int32: return "int32";
	case ValueType::Int64: return "int64";
	case ValueType::UInt8: return "uint8";
	case ValueType::UInt16: return "uint16";
	case ValueType::UInt32: return "uint32";
	case ValueType::UInt64: return "uint64";
	case ValueType::Float: return "float";
	case ValueType::Double: return "double";
	case ValueType::Bool: return "bool";
	case ValueType::Char8: return "char8";
	case ValueType::Char16: return "char16";
	case ValueType::Char32: return "char32";
	case ValueType::String8: return "string8";
	case ValueType::String16: return "string16";
	case ValueType::String32: return "string32";
	case ValueType::Handle: return "handle";
	case ValueType::Struct:
	case ValueType::Enum:
	case ValueType::Class:
	case ValueType::Interface:
	case ValueType::VariablePointer:
	case ValueType::FunctionPointer:
	case ValueType::None:
	case ValueType::Unknown:
		break;
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（名前を記録できない型です）");
}

Program::Program(std::vector<const yca::INode*> sources, const std::vector<const yca::INode*>& references) : sources_(std::move(sources))
{
	// EXE の開始位置の処理が使う
	imports_["kernel32.dll"].emplace("ExitProcess", false);
	std::vector<const yca::INode*> classes;
	for (const yca::INode* source : sources_) {
		std::string prefix;
		std::string_view package;
		for (uint32_t i = 0; i < source->getChildCount(); ++i) {
			const yca::INode& child = *source->getChild(i);
			switch (child.getKind()) {
			case yca::NodeKind::PackageDeclaration:
				package = textOf(child);
				prefix = std::string(package) + ".";
				break;
			case yca::NodeKind::ImportDeclaration:
				addImport(child);
				break;
			case yca::NodeKind::Function:
				symbols_.emplace(&child, prefix + std::string(textOf(child)));
				if (textOf(child) == "entrypoint") entrypoint_ = &child;
				break;
			case yca::NodeKind::Struct:
			case yca::NodeKind::Enum:
				typeOwners_.emplace(&child, TypeOwner{ {}, package });
				break;
			case yca::NodeKind::Class:
				typeOwners_.emplace(&child, TypeOwner{ {}, package });
				classes.push_back(&child);
				break;
			default:
				break;
			}
		}
	}
	for (const yca::INode* reference : references) addReferencedTypes(*reference);
	for (const yca::INode* reference : references) addReference(*reference);
	for (const yca::INode* declaration : classes) addClass(*declaration, {});
	if (usesClasses_) {
		for (const char* name : { "GetProcessHeap", "HeapAlloc", "HeapFree" }) imports_["kernel32.dll"].emplace(name, false);
	}
}

std::string Program::declaredNameOf(const yca::INode& declaration) const
{
	return std::string(ownerOf(declaration).package) + "." + std::string(textOf(declaration));
}

std::string Program::typeNameOf(const yca::INode& node) const
{
	const yca::INode* const declaration = node.getTypeDeclaration();
	return declaration ? declaredNameOf(*declaration) : std::string(primitiveTypeName(node.getType()));
}

void Program::addClass(const yca::INode& declaration, const std::string& library)
{
	usesClasses_ = true;
	const std::string prefix = declaredNameOf(declaration) + "$";
	const auto add = [&](const yca::INode& node, const std::string& name, bool isData) {
		if (library.empty()) {
			symbols_.emplace(&node, prefix + name);
		} else if (isVisibleOutside(node.getAccess())) {
			imports_[library].emplace(prefix + name, isData);
			symbols_.emplace(&node, importSymbol(library, prefix + name));
		}
	};
	if (library.empty()) {
		add(declaration, "$new", false);
		if (const yca::INode* const base = baseClassOf(declaration); base && base->getKind() == yca::NodeKind::ReferenceClass) {
			const std::string baseLibrary = toLower(ownerOf(*base).library);
			const std::string drop = declaredNameOf(*base) + "$$drop";
			imports_[baseLibrary].emplace(drop, false);
			symbols_.emplace(base, importSymbol(baseLibrary, drop));
		}
	}
	for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
		const yca::INode& member = *declaration.getChild(i);
		const std::string name(textOf(member));
		if (isProperty(member)) {
			const yca::INode* const setter = member.getChild(3);
			if (setter) add(*setter, "set." + name, false);
			const bool isAccessor = hasFlag(member, yca::NodeFlagAccessor);
			if (isAccessor || hasFlag(member, yca::NodeFlagStatic)) add(member, isAccessor ? "get." + name : name, !isAccessor);
		} else if (member.getKind() == yca::NodeKind::Constructor || member.getKind() == yca::NodeKind::ReferenceConstructor) {
			const yca::INode& parameters = *member.getChild(0);
			if (!library.empty() && (!isVisibleOutside(member.getAccess()) || hasUnknownType(parameters))) continue;
			std::string symbol = "$new";
			for (uint32_t j = 0; j < parameters.getChildCount(); ++j) symbol += "$" + typeNameOf(*parameters.getChild(j));
			add(member, symbol, false);
		} else if (member.getKind() != yca::NodeKind::Destructor) {
			add(member, name, false);
		}
	}
}

void Program::addImport(const yca::INode& declaration)
{
	std::string library(textOf(declaration));
	if (library.empty() || hasControlCharacter(library)) {
		throw FatalError(ExitCode::InternalError, "import の DLL の名前が正しくありません");
	}
	// フォルダを含む場合の動作は、仕様で決まっていない
	if (library.find_first_of("/\\:") != std::string::npos) {
		throw FatalError(ExitCode::InternalError, "import の DLL のパス '" + library + "' にフォルダを含めることは、まだできません");
	}
	library = toLower(library);

	ImportedNames& names = imports_[library];
	for (uint32_t i = 0; i < declaration.getChildCount(); ++i) {
		const yca::INode& function = *declaration.getChild(i);
		const std::string name(detailOf(function).empty() ? textOf(function) : detailOf(function));
		if (hasControlCharacter(name)) {
			throw FatalError(ExitCode::InternalError, "'" + library + "' の外部関数 '" + std::string(textOf(function)) + "' の、DLL 内の名前が正しくありません");
		}
		names.emplace(name, false);
		symbols_.emplace(&function, importSymbol(library, name));
	}
}

void Program::addReferencedTypes(const yca::INode& reference)
{
	for (uint32_t i = 0; i < reference.getChildCount(); ++i) {
		const yca::INode& package = *reference.getChild(i);
		for (uint32_t j = 0; j < package.getChildCount(); ++j) {
			const yca::INode& definition = *package.getChild(j);
			if (definition.getKind() == yca::NodeKind::ReferenceFunction) continue;
			typeOwners_.emplace(&definition, TypeOwner{ textOf(reference), textOf(package) });
		}
	}
}

void Program::addReference(const yca::INode& reference)
{
	const std::string library = toLower(textOf(reference));
	for (uint32_t i = 0; i < reference.getChildCount(); ++i) {
		const yca::INode& package = *reference.getChild(i);
		for (uint32_t j = 0; j < package.getChildCount(); ++j) {
			const yca::INode& definition = *package.getChild(j);
			if (definition.getKind() == yca::NodeKind::ReferenceClass) {
				addClass(definition, library);
			} else if (definition.getKind() == yca::NodeKind::ReferenceFunction) {
				const std::string name = std::string(textOf(package)) + "." + std::string(textOf(definition));
				imports_[library].emplace(name, false);
				symbols_.emplace(&definition, importSymbol(library, name));
			}
		}
	}
}

std::string Program::importSymbol(std::string_view library, std::string_view name)
{
	return "$import." + std::string(library) + "!" + std::string(name);
}

} // namespace yc
