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

/// <summary>別の DLL のクラスかどうかを返す。</summary>
bool isImportedClass(const yca::INode& declaration)
{
	return declaration.getKind() == yca::NodeKind::ReferenceClass;
}

/// <summary>参照していない DLL の型を使う引数があるかどうかを返す。その関数は、意味解析で使えないことを確認済み。</summary>
bool hasUnknownType(const yca::INode& parameters)
{
	for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
		const yca::INode& parameter = *parameters.getChild(i);
		if (parameter.getType() == yca::ValueType::Unknown) return true;
		if (parameter.getType() == yca::ValueType::Array && elementOf(parameter).getType() == yca::ValueType::Unknown) return true;
	}
	return false;
}

/// <summary>浮動小数点型かどうかを返す。</summary>
bool isFloating(yca::ValueType type)
{
	return type == yca::ValueType::Float || type == yca::ValueType::Double;
}

/// <summary>例外が発生することがある文または演算かどうかを返す。オブジェクトと配列の生成は含まない。</summary>
bool canThrow(const yca::INode& node)
{
	// 所有者の破棄と、文字列の作成に使う関数も、例外処理と一緒に用意する
	if (hasFlag(node, yca::NodeFlagOwner)) return true;
	switch (node.getKind()) {
	case yca::NodeKind::Throw:
	case yca::NodeKind::Try:
	case yca::NodeKind::New:
	case yca::NodeKind::Substring:
	case yca::NodeKind::Index:
		return true;
	case yca::NodeKind::Binary:
		return (textOf(node) == "+" && isString(node.getType())) || (textOf(node) == "/" && !isFloating(node.getType())) || textOf(node) == "%";
	case yca::NodeKind::Assignment:
		return (textOf(node) == "+=" && isString(node.getType())) || (textOf(node) == "/=" && !isFloating(node.getType())) || textOf(node) == "%=";
	case yca::NodeKind::Cast:
		return !isFloating(node.getType()) && isFloating(node.getChild(1)->getConvertedType());
	default:
		return false;
	}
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

bool isInterface(const yca::INode& node)
{
	return node.getKind() == yca::NodeKind::Interface || node.getKind() == yca::NodeKind::ReferenceInterface;
}

bool isComInterface(const yca::INode& node)
{
	return node.getKind() == yca::NodeKind::ComInterface || node.getKind() == yca::NodeKind::ReferenceComInterface;
}

bool isReferenced(const yca::INode& declaration)
{
	using yca::NodeKind;
	switch (declaration.getKind()) {
	case NodeKind::ReferenceFunction:
	case NodeKind::ReferenceStruct:
	case NodeKind::ReferenceEnum:
	case NodeKind::ReferenceClass:
	case NodeKind::ReferenceInterface:
	case NodeKind::ReferenceProperty:
	case NodeKind::ReferenceConstructor:
	case NodeKind::ReferenceMethod:
	case NodeKind::ReferenceComInterface:
	case NodeKind::ReferenceFunctionPointer:
		return true;
	default:
		return false;
	}
}

bool isObject(yca::ValueType type)
{
	return isClassOrInterface(type) || type == yca::ValueType::Array || type == yca::ValueType::ComInterface;
}

bool isString(yca::ValueType type)
{
	return type == yca::ValueType::String8 || type == yca::ValueType::String16 || type == yca::ValueType::String32;
}

bool isOwnable(yca::ValueType type)
{
	return isObject(type) || isString(type);
}

bool isClassOrInterface(yca::ValueType type)
{
	return type == yca::ValueType::Class || type == yca::ValueType::Interface;
}

const yca::INode& elementOf(const yca::INode& node)
{
	return *node.getTypeDeclaration()->getChild(0);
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

std::vector<const yca::INode*> interfacesOf(const yca::INode& declaration)
{
	std::vector<const yca::INode*> result;
	std::unordered_set<const yca::INode*> found;
	std::vector<const yca::INode*> stack{ &declaration };
	while (!stack.empty()) {
		const yca::INode& current = *stack.back();
		stack.pop_back();
		if (&current != &declaration) {
			if (!found.insert(&current).second) continue;
			result.push_back(&current);
		}
		const yca::INode* const list = current.getChild(0);
		for (uint32_t i = list ? list->getChildCount() : 0; i > 0; --i) {
			const yca::INode& type = *list->getChild(i - 1);
			if (type.getType() == yca::ValueType::Interface) stack.push_back(type.getTypeDeclaration());
		}
	}
	return result;
}

std::vector<const yca::INode*> newInterfacesOf(const yca::INode& declaration)
{
	std::vector<const yca::INode*> result = interfacesOf(declaration);
	for (const yca::INode* base = baseClassOf(declaration); base && !result.empty(); base = baseClassOf(*base)) {
		const std::vector<const yca::INode*> inherited = interfacesOf(*base);
		std::erase_if(result, [&](const yca::INode* item) { return std::find(inherited.begin(), inherited.end(), item) != inherited.end(); });
	}
	return result;
}

bool isProperty(const yca::INode& node)
{
	return node.getKind() == yca::NodeKind::Property || node.getKind() == yca::NodeKind::InterfaceProperty || node.getKind() == yca::NodeKind::ReferenceProperty;
}

bool isStoredProperty(const yca::INode& node)
{
	return isProperty(node) && !hasFlag(node, yca::NodeFlagAccessor) && !hasFlag(node, yca::NodeFlagStatic);
}

bool isSettable(const yca::INode& property)
{
	return property.getChild(3) || (isStoredProperty(property) && !hasFlag(property, yca::NodeFlagReadonly));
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
	case ValueType::ComInterface:
	case ValueType::Array:
	case ValueType::VariablePointer:
	case ValueType::FunctionPointer:
	case ValueType::NamedFunctionPointer:
	case ValueType::None:
	case ValueType::Unknown:
		break;
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（名前を記録できない型です）");
}

std::string iidOf(const yca::INode& declaration)
{
	// 解析で、小文字の 8-4-4-4-12 桁の表記になっている
	return guidBytes(detailOf(declaration));
}

std::string guidBytes(std::string_view text)
{
	std::string digits(text);
	std::erase(digits, '-');
	const auto valueOf = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
	std::string result;
	// 先頭の 3 項目は、リトルエンディアンの整数
	for (const size_t index : { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 }) {
		result += static_cast<char>(valueOf(digits.at(index * 2)) << 4 | valueOf(digits.at(index * 2 + 1)));
	}
	return result;
}

std::string abiSymbolOf(std::string_view id)
{
	return "$abi." + std::string(id);
}

Program::Program(std::vector<const yca::INode*> sources, const std::vector<const yca::INode*>& references, bool hasSpecifiedReferences, const yca::INode& builtin,
	std::vector<const yca::INode*> libraries)
	: sources_(std::move(sources)), builtin_(builtin), libraries_(std::move(libraries))
{
	// EXE の開始位置の処理が使う
	imports_["kernel32.dll"].emplace("ExitProcess", false);
	std::vector<const yca::INode*> classes;
	std::string_view builtinPackage;
	for (uint32_t i = 0; i < builtin.getChildCount(); ++i) {
		const yca::INode& child = *builtin.getChild(i);
		if (child.getKind() == yca::NodeKind::PackageDeclaration) builtinPackage = textOf(child);
		if (child.getKind() != yca::NodeKind::Class) continue;
		typeOwners_.emplace(&child, TypeOwner{ {}, builtinPackage });
		builtinClasses_.push_back(&child);
		classes.push_back(&child);
	}
	for (const yca::INode* source : libraries_) addLibrary(*source, classes);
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
			case yca::NodeKind::FunctionPointer:
				typeOwners_.emplace(&child, TypeOwner{ {}, package });
				break;
			case yca::NodeKind::Class:
				typeOwners_.emplace(&child, TypeOwner{ {}, package });
				classes.push_back(&child);
				usesExceptions_ = true;
				break;
			case yca::NodeKind::Interface:
				typeOwners_.emplace(&child, TypeOwner{ {}, package });
				usesExceptions_ = true;
				addInterface(child);
				break;
			case yca::NodeKind::ComInterface:
				typeOwners_.emplace(&child, TypeOwner{ {}, package });
				usesExceptions_ = true;
				addComInterface(child);
				break;
			default:
				break;
			}
		}
	}
	for (const yca::INode* reference : references) addReferencedTypes(*reference);
	for (const yca::INode* declaration : classes) addMembers(*declaration);
	for (const yca::INode* reference : references) addReference(*reference);
	for (const yca::INode* declaration : classes) addClass(*declaration, {});
	scanSources();
	// 別の DLL の関数からは、例外が伝わることがある。自動参照した y-std.dll は、使わなければ出力を変えない
	usesExceptions_ = usesExceptions_ || usesArrays_ || hasSpecifiedReferences || usesReferences_;
	if (usesExceptions_) {
		for (const char* name : { "GetProcessHeap", "HeapAlloc", "HeapFree", "RaiseException", "RaiseFailFastException", exceptionHandlerName }) imports_["kernel32.dll"].emplace(name, false);
	}
}

void Program::addLibrary(const yca::INode& source, std::vector<const yca::INode*>& classes)
{
	std::string_view package;
	for (uint32_t i = 0; i < source.getChildCount(); ++i) {
		const yca::INode& child = *source.getChild(i);
		switch (child.getKind()) {
		case yca::NodeKind::PackageDeclaration:
			package = textOf(child);
			break;
		case yca::NodeKind::ImportDeclaration:
			for (uint32_t j = 0; j < child.getChildCount(); ++j) {
				const yca::INode& function = *child.getChild(j);
				const std::string library(textOf(child));
				const std::string name(textOf(function));
				symbols_.emplace(&function, importSymbol(library, name));
				libraryImports_.emplace(&function, std::pair(library, name));
				libraryDeclarations_.insert(&function);
			}
			break;
		case yca::NodeKind::Function:
			symbols_.emplace(&child, std::string(package) + "." + std::string(textOf(child)));
			libraryDeclarations_.insert(&child);
			break;
		case yca::NodeKind::Struct:
			typeOwners_.emplace(&child, TypeOwner{ {}, package });
			break;
		case yca::NodeKind::Class:
			typeOwners_.emplace(&child, TypeOwner{ {}, package });
			classes.push_back(&child);
			libraryDeclarations_.insert(&child);
			for (uint32_t j = 1; j < child.getChildCount(); ++j) libraryDeclarations_.insert(child.getChild(j));
			// 継承元のあるクラスは、例外クラスだけ
			if (baseClassOf(child)) builtinClasses_.push_back(&child);
			break;
		default:
			break;
		}
	}
}

const yca::INode* Program::useLibrary(const yca::INode& declaration)
{
	if (!libraryDeclarations_.contains(&declaration)) return nullptr;
	// 関数だけを持つクラスは、使う関数だけを出力する
	if (isClass(declaration) && builtinIdentifierOf(declaration) == 0) return nullptr;
	if (!usedLibrary_.insert(&declaration).second) return nullptr;
	if (const auto import = libraryImports_.find(&declaration); import != libraryImports_.end()) {
		imports_[import->second.first].emplace(import->second.second, false);
		return nullptr;
	}
	return &declaration;
}

uint32_t Program::builtinIdentifierOf(const yca::INode& declaration) const
{
	const auto found = std::find(builtinClasses_.begin(), builtinClasses_.end(), &declaration);
	return found == builtinClasses_.end() ? 0 : static_cast<uint32_t>(found - builtinClasses_.begin()) + 1;
}

std::string Program::importedTypeSymbolOf(const yca::INode& declaration) const
{
	return importSymbol(toLower(ownerOf(declaration).library), declaredNameOf(declaration) + "$$type");
}

void Program::importTypeOf(const yca::INode& declaration)
{
	imports_[toLower(ownerOf(declaration).library)].emplace(declaredNameOf(declaration) + "$$type", true);
}

std::string Program::declaredNameOf(const yca::INode& declaration) const
{
	return std::string(ownerOf(declaration).package) + "." + std::string(textOf(declaration));
}

std::string Program::typeNameOf(const yca::INode& node) const
{
	return nonNullTypeNameOf(node) + (hasFlag(node, yca::NodeFlagNullable) ? "?" : "");
}

std::string Program::nonNullTypeNameOf(const yca::INode& node) const
{
	if (node.getType() == yca::ValueType::Array) {
		const yca::INode& element = elementOf(node);
		return std::string("array<") + (element.isConstant() ? "const " : "") + (hasFlag(element, yca::NodeFlagOwner) ? "$" : "") + typeNameOf(element) + ">";
	}
	const yca::INode* const declaration = node.getTypeDeclaration();
	return declaration ? declaredNameOf(*declaration) : std::string(primitiveTypeName(node.getType()));
}

std::string Program::symbolTypeNameOf(const yca::INode& parameter) const
{
	if (parameter.getType() != yca::ValueType::Array) return nonNullTypeNameOf(parameter);
	const yca::INode& element = elementOf(parameter);
	// const はパッケージの名前に使えないので、ほかの型の名前と重ならない
	return (element.isConstant() ? "const." : "") + typeNameOf(element) + "[]";
}

void Program::scanSources()
{
	std::vector<const yca::INode*> stack(sources_.begin(), sources_.end());
	while (!stack.empty()) {
		const yca::INode& node = *stack.back();
		stack.pop_back();
		for (const yca::INode* declaration : { node.getDeclaration(), node.getTypeDeclaration() }) {
			const yca::INode* const used = declaration ? useLibrary(*declaration) : nullptr;
			if (used) stack.push_back(used);
			if (declaration && isReferenced(*declaration)) usesReferences_ = true;
		}
		if (node.getType() == yca::ValueType::Array) usesArrays_ = true;
		if (canThrow(node)) usesExceptions_ = true;
		if (node.getKind() == yca::NodeKind::Catch && node.getTypeDeclaration() && isImportedClass(*node.getTypeDeclaration())) importTypeOf(*node.getTypeDeclaration());
		for (uint32_t i = 0; i < node.getChildCount(); ++i) {
			if (node.getChild(i)) stack.push_back(node.getChild(i));
		}
	}
}

const yca::INode* Program::findDeclared(const yca::INode& declaration, std::string_view name) const
{
	const auto& members = members_.at(&declaration);
	const auto found = members.find(name);
	return found == members.end() ? nullptr : found->second;
}

const yca::INode* Program::findMember(const yca::INode* declaration, std::string_view name) const
{
	const yca::INode* result = nullptr;
	for (; declaration && !result; declaration = baseClassOf(*declaration)) result = findDeclared(*declaration, name);
	return result;
}

std::optional<Dispatch> Program::dispatchOf(const yca::INode& member) const
{
	const yca::INode* owner = memberOwners_.at(&member);
	if (isInterface(*owner)) return Dispatch{ nullptr, owner, tableIndexes_.at(&member) };
	if (!isImplementation(member)) return std::nullopt;
	// 置き換えたメンバーは、最初に実装したクラスの表を使う
	for (const yca::INode* current = &member; hasFlag(*current, yca::NodeFlagOverride); owner = memberOwners_.at(current)) {
		current = findMember(baseClassOf(*owner), textOf(member));
	}
	for (const yca::INode* target : newInterfacesOf(*owner)) {
		if (const yca::INode* const required = findDeclared(*target, textOf(member))) return Dispatch{ owner, target, tableIndexes_.at(required) };
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（実装したインタフェースが見つかりません）");
}

std::optional<uint32_t> Program::comSlotOf(const yca::INode& member) const
{
	if (!isComInterface(*memberOwners_.at(&member))) return std::nullopt;
	return tableIndexes_.at(&member);
}

std::vector<InheritedImplementation> Program::inheritedImplementationsOf(const yca::INode& declaration) const
{
	std::vector<InheritedImplementation> result;
	for (const yca::INode* target : newInterfacesOf(declaration)) {
		for (uint32_t i = 1; i < target->getChildCount(); ++i) {
			const yca::INode& required = *target->getChild(i);
			if (findDeclared(declaration, textOf(required))) continue;
			// 参照する DLL の、使えないクラスの場合は、見つからないことがある
			const yca::INode* const member = findMember(baseClassOf(declaration), textOf(required));
			if (!member) continue;
			const bool hasSetter = isProperty(required) && required.getChild(3);
			const auto existing = std::find_if(result.begin(), result.end(), [&](const InheritedImplementation& item) { return item.member == member; });
			if (existing == result.end()) {
				result.push_back({ member, hasSetter });
			} else {
				existing->hasSetter = existing->hasSetter || hasSetter;
			}
		}
	}
	return result;
}

std::string Program::functionNameOf(const yca::INode& owner, const yca::INode& member, MemberFunction kind) const
{
	const std::string_view prefix = kind == MemberFunction::Getter ? "get." : kind == MemberFunction::Setter ? "set." : "";
	const std::string name = declaredNameOf(owner) + "$" + std::string(prefix) + std::string(textOf(member));
	const std::string_view library = ownerOf(owner).library;
	return library.empty() ? name : importSymbol(toLower(library), name);
}

std::vector<TableFunction> Program::tableOf(const yca::INode& declaration, const yca::INode& target) const
{
	// 派生クラスから、インタフェースを実装したクラスまで
	std::vector<const yca::INode*> classes;
	for (const yca::INode* current = &declaration; current; current = baseClassOf(*current)) {
		classes.push_back(current);
		const std::vector<const yca::INode*> interfaces = newInterfacesOf(*current);
		if (std::find(interfaces.begin(), interfaces.end(), &target) != interfaces.end()) break;
	}
	const std::vector<InheritedImplementation> inherited = inheritedImplementationsOf(*classes.back());

	std::vector<TableFunction> result;
	const auto add = [&](const yca::INode& required) {
		const yca::INode* owner = classes.back();
		const yca::INode* member = findMember(owner, textOf(required));
		const yca::INode* nearest = member;
		for (size_t i = classes.size() - 1; i > 0; --i) {
			const yca::INode* const other = findDeclared(*classes[i - 1], textOf(required));
			if (!other) continue;
			if (nearest == member && hasFlag(*other, yca::NodeFlagOverride)) {
				member = other;
				owner = classes[i - 1];
			}
			nearest = other;
		}
		const auto addFunction = [&](MemberFunction kind) {
			result.push_back({ member, kind, functionNameOf(*owner, *member, kind), isImportedClass(*owner) });
		};
		if (!isProperty(required)) {
			addFunction(MemberFunction::Method);
			return;
		}
		addFunction(MemberFunction::Getter);
		const auto item = std::find_if(inherited.begin(), inherited.end(), [&](const InheritedImplementation& other) { return other.member == member; });
		const bool isRelayed = owner == classes.back() && item != inherited.end();
		if (isRelayed ? item->hasSetter : isSettable(*member)) {
			addFunction(MemberFunction::Setter);
		} else {
			result.emplace_back();
		}
	};
	for (const bool isPropertyTurn : { true, false }) {
		for (uint32_t i = 1; i < target.getChildCount(); ++i) {
			if (isProperty(*target.getChild(i)) == isPropertyTurn) add(*target.getChild(i));
		}
	}
	return result;
}

void Program::addInterface(const yca::INode& declaration)
{
	auto& members = members_[&declaration];
	// 先頭には、オブジェクトの先頭までの距離と、継承元のインタフェースの位置がある
	uint32_t index = 1 + static_cast<uint32_t>(interfacesOf(declaration).size());
	for (const bool isPropertyTurn : { true, false }) {
		for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
			const yca::INode& member = *declaration.getChild(i);
			if (isProperty(member) != isPropertyTurn) continue;
			members.emplace(textOf(member), &member);
			memberOwners_.emplace(&member, &declaration);
			tableIndexes_.emplace(&member, index);
			index += isPropertyTurn ? 2 : 1;
		}
	}
}

void Program::addComInterface(const yca::INode& declaration)
{
	// 先頭の 3 つは、IUnknown のメソッド
	constexpr uint32_t unknownMethodCount = 3;
	for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
		const yca::INode& member = *declaration.getChild(i);
		memberOwners_.emplace(&member, &declaration);
		tableIndexes_.emplace(&member, unknownMethodCount + i - 1);
	}
}

void Program::addMembers(const yca::INode& declaration)
{
	auto& members = members_[&declaration];
	for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
		const yca::INode& member = *declaration.getChild(i);
		memberOwners_.emplace(&member, &declaration);
		const yca::NodeKind kind = member.getKind();
		if (kind == yca::NodeKind::Constructor || kind == yca::NodeKind::ReferenceConstructor || kind == yca::NodeKind::Destructor) continue;
		members.emplace(textOf(member), &member);
		if (hasFlag(member, yca::NodeFlagOverride)) implementations_.insert(&member);
	}
	for (const yca::INode* target : newInterfacesOf(declaration)) {
		for (uint32_t i = 1; i < target->getChildCount(); ++i) {
			if (const auto found = members.find(textOf(*target->getChild(i))); found != members.end()) implementations_.insert(found->second);
		}
	}
}

void Program::addClass(const yca::INode& declaration, const std::string& library)
{
	const std::string prefix = declaredNameOf(declaration) + "$";
	// インタフェースの実装は、参照できないメンバーでも、派生クラスの表に入れることがある
	const auto add = [&](const yca::INode& node, const std::string& name, bool isData, bool isRequired = false) {
		if (library.empty()) {
			symbols_.emplace(&node, prefix + name);
		} else if (isRequired || isVisibleOutside(node.getAccess())) {
			imports_[library].emplace(prefix + name, isData);
			symbols_.emplace(&node, importSymbol(library, prefix + name));
		}
	};
	if (!library.empty()) {
		for (const auto& [member, hasSetter] : inheritedImplementationsOf(declaration)) {
			const std::string name(textOf(*member));
			imports_[library].emplace(prefix + (isProperty(*member) ? "get." : "") + name, false);
			if (hasSetter) imports_[library].emplace(prefix + "set." + name, false);
		}
	}
	if (library.empty()) {
		add(declaration, "$new", false);
		if (const yca::INode* const base = baseClassOf(declaration); base && base->getKind() == yca::NodeKind::ReferenceClass) {
			const std::string baseLibrary = toLower(ownerOf(*base).library);
			const std::string drop = declaredNameOf(*base) + "$$drop";
			imports_[baseLibrary].emplace(drop, false);
			symbols_.emplace(base, importSymbol(baseLibrary, drop));
			importTypeOf(*base);
		}
	}
	for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
		const yca::INode& member = *declaration.getChild(i);
		const std::string name(textOf(member));
		const bool isRequired = isImplementation(member);
		if (isProperty(member)) {
			const yca::INode* const setter = member.getChild(3);
			if (setter) add(*setter, "set." + name, false, isRequired);
			if (isRequired && isStoredProperty(member) && !library.empty()) {
				// 値を保持するプロパティも、表を通して使えるように、読み書きする関数がある
				imports_[library].emplace(prefix + "get." + name, false);
				if (isSettable(member)) imports_[library].emplace(prefix + "set." + name, false);
			}
			const bool isAccessor = hasFlag(member, yca::NodeFlagAccessor);
			if (isAccessor || hasFlag(member, yca::NodeFlagStatic)) add(member, isAccessor ? "get." + name : name, !isAccessor, isRequired);
		} else if (member.getKind() == yca::NodeKind::Constructor || member.getKind() == yca::NodeKind::ReferenceConstructor) {
			const yca::INode& parameters = *member.getChild(0);
			if (!library.empty() && (!isVisibleOutside(member.getAccess()) || hasUnknownType(parameters))) continue;
			std::string symbol = "$new";
			for (uint32_t j = 0; j < parameters.getChildCount(); ++j) symbol += "$" + symbolTypeNameOf(*parameters.getChild(j));
			add(member, symbol, false);
		} else if (member.getKind() != yca::NodeKind::Destructor) {
			add(member, name, false, isRequired);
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
			if (isInterface(definition)) addInterface(definition);
			if (isComInterface(definition)) addComInterface(definition);
			if (isClass(definition)) addMembers(definition);
		}
	}
}

void Program::addReference(const yca::INode& reference)
{
	const std::string library = toLower(textOf(reference));
	if (const std::string_view id = detailOf(reference); !id.empty()) {
		imports_[library].emplace(abiSymbolOf(id), true);
		abis_.emplace(library, ReferencedAbi{ std::string(textOf(reference)), std::string(id) });
	}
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
