// debug_info.cpp : デバッグ情報（CodeView）の作成
// LLVM のヘッダーと windows.h のマクロが衝突するので、pch.h を使わない
#include "debug_info.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/Support/SHA256.h"

#include "command_line.h"

namespace yc {
namespace {

constexpr uint64_t bitsPerByte = 8;

} // namespace

DebugInfo::DebugInfo(llvm::Module& module, const DebugSource& source, bool isOptimized, const Program& program, Layouts& layouts)
	: context_(module.getContext()), builder_(module), isOptimized_(isOptimized), program_(program), layouts_(layouts)
{
	// -O2 では 1 つのモジュールに複数のソースを入れるので、1 回だけ追加する
	if (!module.getModuleFlag("CodeView")) {
		module.addModuleFlag(llvm::Module::Warning, "CodeView", 1);
		module.addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
	}

	// デバッガーが、コンパイルした後に変更されたソースを見分けるために、ファイルのハッシュ値を記録する
	llvm::SHA256 hash;
	hash.update(source.content);
	const std::string checksum = llvm::toHex(hash.final(), true);
	const size_t separator = source.path.find_last_of("/\\");
	const std::string directory = separator == std::string::npos ? "" : source.path.substr(0, separator);
	file_ = builder_.createFile(source.path.substr(separator == std::string::npos ? 0 : separator + 1), directory,
		llvm::DIFile::ChecksumInfo<llvm::StringRef>(llvm::DIFile::CSK_SHA256, checksum));

	// y-lang を表す番号は無い。型と式の表示が近い C++ として扱わせる
	const std::string_view version = versionText();
	builder_.createCompileUnit(llvm::DISourceLanguageName(llvm::dwarf::DW_LANG_C_plus_plus_14), file_,
		version.substr(0, version.find('\n')), isOptimized_, "", 0);
}

llvm::DIScope* DebugInfo::addFunction(const yca::INode& node, const std::string& name, const std::vector<const yca::INode*>& parameters,
	const yca::INode* result, const yca::INode* owner, llvm::Function& function)
{
	std::vector<llvm::Metadata*> types{ result ? typeOf(*result) : nullptr };
	if (owner) types.push_back(typeOf(yca::ValueType::Class, owner));
	for (const yca::INode* parameter : parameters) {
		types.push_back(typeOf(*parameter));
	}

	llvm::DISubprogram::DISPFlags flags = llvm::DISubprogram::SPFlagDefinition;
	if (function.hasLocalLinkage()) flags |= llvm::DISubprogram::SPFlagLocalToUnit;
	if (isOptimized_) flags |= llvm::DISubprogram::SPFlagOptimized;
	const uint32_t line = node.getLocation().line;
	llvm::DISubprogram* const subprogram = builder_.createFunction(file_, name, function.getName(), file_, line,
		builder_.createSubroutineType(builder_.getOrCreateTypeArray(types)), line, llvm::DINode::FlagPrototyped, flags);
	function.setSubprogram(subprogram);
	return subprogram;
}

llvm::DIScope* DebugInfo::addBlock(const yca::INode& node, llvm::DIScope* parent)
{
	const yca::Location location = node.getLocation();
	return builder_.createLexicalBlock(parent, file_, location.line, location.column);
}

void DebugInfo::addThis(const yca::INode& owner, const yca::INode& node, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder)
{
	llvm::DILocalVariable* const variable = builder_.createParameterVariable(scope, "this", 1, file_, node.getLocation().line,
		typeOf(yca::ValueType::Class, &owner), true, llvm::DINode::FlagArtificial | llvm::DINode::FlagObjectPointer);
	builder_.insertDeclare(slot, variable, builder_.createExpression(), locationOf(node.getLocation(), scope).get(), builder.GetInsertBlock());
}

void DebugInfo::addStaticProperty(const yca::INode& property, const std::string& name, llvm::GlobalVariable& variable)
{
	variable.addDebugInfo(builder_.createGlobalVariableExpression(file_, name, variable.getName(), file_, property.getLocation().line,
		typeOf(property), variable.hasLocalLinkage()));
}

void DebugInfo::addVariable(const yca::INode& declaration, uint32_t argumentNumber, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder)
{
	const uint32_t line = declaration.getLocation().line;
	llvm::DIType* const type = typeOf(declaration);
	// 使っていない変数も、デバッガーで見えるように残す
	llvm::DILocalVariable* const variable = argumentNumber != 0
		? builder_.createParameterVariable(scope, textOf(declaration), argumentNumber, file_, line, type, true)
		: builder_.createAutoVariable(scope, textOf(declaration), file_, line, type, true);
	builder_.insertDeclare(slot, variable, builder_.createExpression(), locationOf(declaration.getLocation(), scope).get(), builder.GetInsertBlock());
}

void DebugInfo::addVariableReference(const yca::INode& declaration, uint32_t argumentNumber, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder)
{
	const yca::Location location = declaration.getLocation();
	// 位置の式（DW_OP_deref）で表すと、DbgHelp が読めない形式の記号になるので、参照型の変数にする
	llvm::DIType* const type = builder_.createReferenceType(llvm::dwarf::DW_TAG_reference_type, typeOf(declaration), 64);
	llvm::DILocalVariable* const variable = builder_.createParameterVariable(scope, textOf(declaration), argumentNumber, file_, location.line, type, true);
	builder_.insertDeclare(slot, variable, builder_.createExpression(), locationOf(location, scope).get(), builder.GetInsertBlock());
}

llvm::DebugLoc DebugInfo::locationOf(yca::Location location, llvm::DIScope* scope) const
{
	// 列を記録すると、Visual Studio が文の一部だけを強調表示するので、行だけにする
	return llvm::DILocation::get(context_, location.line, 0, scope);
}

void DebugInfo::finish()
{
	// 追加するフィールドの型によって、要素が増える
	for (size_t i = 0; i < incompleteStructures_.size(); ++i) {
		const auto [declaration, structure] = incompleteStructures_[i];
		addFields(*declaration, structure);
	}
	builder_.finalize();
}

llvm::DIType* DebugInfo::typeOf(const yca::INode& node)
{
	return node.getType() == yca::ValueType::Array ? arrayTypeOf(node) : typeOf(node.getType(), node.getTypeDeclaration());
}

llvm::DIType* DebugInfo::arrayTypeOf(const yca::INode& node)
{
	const yca::INode& element = elementOf(node);
	// 使わない宣言に、参照していない DLL の型が残っている場合がある
	const bool isKnown = element.getType() != yca::ValueType::Unknown;
	const std::string name = isKnown ? program_.nonNullTypeNameOf(node) : "array";
	const yca::INode* const declaration = element.getTypeDeclaration();
	const std::string identifier = (declaration ? std::string(program_.ownerOf(*declaration).library) : "") + "!" + name;
	if (const auto found = arrayTypes_.find(identifier); found != arrayTypes_.end()) return found->second;

	const TypeLayout layout = isKnown ? layouts_.of(element) : TypeLayout{ 0, 1 };
	llvm::DICompositeType* structure = builder_.createStructType(file_, name, file_, 0, (arrayHeaderSize + layout.size) * bitsPerByte, 64,
		llvm::DINode::FlagZero, nullptr, {}, 0, nullptr, identifier);
	std::vector<llvm::Metadata*> members{ builder_.createMemberType(structure, "length", file_, 0, 64, 64, arrayLengthOffset * bitsPerByte, llvm::DINode::FlagZero, typeOf(yca::ValueType::Int64)) };
	if (isKnown) {
		members.push_back(builder_.createMemberType(structure, "first", file_, 0, layout.size * bitsPerByte, static_cast<uint32_t>(layout.alignment * bitsPerByte),
			arrayHeaderSize * bitsPerByte, llvm::DINode::FlagZero, typeOf(element)));
	}
	builder_.replaceArrays(structure, builder_.getOrCreateArray(members));
	return arrayTypes_.emplace(identifier, builder_.createPointerType(structure, 64)).first->second;
}

llvm::DIType* DebugInfo::typeOf(yca::ValueType type, const yca::INode* declaration)
{
	const std::pair key(type, declaration);
	if (const auto found = types_.find(key); found != types_.end()) return found->second;
	llvm::DIType* result = nullptr;
	if (type == yca::ValueType::Struct || type == yca::ValueType::Class) {
		llvm::DICompositeType* const structure = createStructure(*declaration);
		// 構造体が多数連なっていても再帰が深くならないように、フィールドは finish で追加する
		incompleteStructures_.emplace_back(declaration, structure);
		result = structure;
		if (type == yca::ValueType::Class) result = builder_.createPointerType(structure, 64);
	} else if (type == yca::ValueType::Interface || type == yca::ValueType::ComInterface) {
		// 指しているのは、オブジェクトの中にある、表へのポインタ
		result = builder_.createPointerType(createStructure(*declaration), 64);
	} else {
		result = type == yca::ValueType::Enum ? createEnumeration(*declaration) : createType(type);
	}
	types_.emplace(key, result);
	return result;
}

llvm::DICompositeType* DebugInfo::createStructure(const yca::INode& declaration)
{
	const TypeLayout layout = isInterface(declaration) || isComInterface(declaration) ? TypeLayout{ 8, 8 } : isClass(declaration) ? layouts_.ofObject(declaration) : layouts_.ofStructure(declaration);
	const std::string name = program_.declaredNameOf(declaration);
	// 別のソースや DLL で宣言している場合があるので、行は記録しない。識別子は、別の DLL の同じ名前の型と区別するためのもの
	return builder_.createStructType(file_, name, file_, 0, layout.size * bitsPerByte, static_cast<uint32_t>(layout.alignment * bitsPerByte),
		llvm::DINode::FlagZero, nullptr, {}, 0, nullptr, std::string(program_.ownerOf(declaration).library) + "!" + name);
}

void DebugInfo::addFields(const yca::INode& declaration, llvm::DICompositeType* structure)
{
	std::vector<llvm::Metadata*> members;
	const bool isObject = isClass(declaration);
	if (const yca::INode* const base = isObject ? baseTypeOf(declaration) : declaration.getChild(0)) {
		// クラスの型は、オブジェクトへのポインタになっている
		llvm::DIType* const type = isObject ? llvm::cast<llvm::DIDerivedType>(typeOf(*base))->getBaseType() : typeOf(*base);
		members.push_back(builder_.createInheritance(structure, type, 0, 0, llvm::DINode::FlagPublic));
	}
	for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
		const yca::INode& field = *declaration.getChild(i);
		if (isObject && !isStoredProperty(field)) continue;
		// 参照する DLL の、外から見えないプロパティの型は、分からない場合がある
		if (field.getKind() == yca::NodeKind::ReferenceProperty && !isVisibleOutside(field.getAccess())) continue;
		if (field.getType() == yca::ValueType::Unknown) continue;
		const uint64_t offset = isObject ? layouts_.propertyOffset(declaration, field) : layouts_.offsetOf(declaration, field);
		const TypeLayout member = layouts_.of(field);
		members.push_back(builder_.createMemberType(structure, textOf(field), file_, 0, member.size * bitsPerByte,
			static_cast<uint32_t>(member.alignment * bitsPerByte), offset * bitsPerByte, llvm::DINode::FlagZero, typeOf(field)));
	}
	builder_.replaceArrays(structure, builder_.getOrCreateArray(members));
}

llvm::DIType* DebugInfo::createEnumeration(const yca::INode& declaration)
{
	std::vector<llvm::Metadata*> members;
	for (uint32_t i = 0; i < declaration.getChildCount(); ++i) {
		const yca::INode& member = *declaration.getChild(i);
		members.push_back(builder_.createEnumerator(textOf(member), member.getIntegerValue(), true));
	}
	return builder_.createEnumerationType(file_, program_.declaredNameOf(declaration), file_, 0, 32, 32, builder_.getOrCreateArray(members), typeOf(yca::ValueType::UInt32));
}

llvm::DIType* DebugInfo::createType(yca::ValueType type)
{
	using yca::ValueType;
	using namespace llvm::dwarf;
	constexpr uint32_t pointerBits = 64;
	switch (type) {
	case ValueType::Int8: return builder_.createBasicType("int8", 8, DW_ATE_signed);
	case ValueType::Int16: return builder_.createBasicType("int16", 16, DW_ATE_signed);
	case ValueType::Int32: return builder_.createBasicType("int32", 32, DW_ATE_signed);
	case ValueType::Int64: return builder_.createBasicType("int64", 64, DW_ATE_signed);
	case ValueType::UInt8: return builder_.createBasicType("uint8", 8, DW_ATE_unsigned);
	case ValueType::UInt16: return builder_.createBasicType("uint16", 16, DW_ATE_unsigned);
	case ValueType::UInt32: return builder_.createBasicType("uint32", 32, DW_ATE_unsigned);
	case ValueType::UInt64: return builder_.createBasicType("uint64", 64, DW_ATE_unsigned);
	case ValueType::Float: return builder_.createBasicType("float", 32, DW_ATE_float);
	case ValueType::Double: return builder_.createBasicType("double", 64, DW_ATE_float);
	case ValueType::Bool: return builder_.createBasicType("bool", 8, DW_ATE_boolean);
	case ValueType::Char8: return builder_.createBasicType("char8", 8, DW_ATE_UTF);
	case ValueType::Char16: return builder_.createBasicType("char16", 16, DW_ATE_UTF);
	case ValueType::Char32: return builder_.createBasicType("char32", 32, DW_ATE_UTF);
	case ValueType::String8: return builder_.createPointerType(typeOf(ValueType::Char8), pointerBits);
	case ValueType::String16: return builder_.createPointerType(typeOf(ValueType::Char16), pointerBits);
	case ValueType::String32: return builder_.createPointerType(typeOf(ValueType::Char32), pointerBits);
	case ValueType::Handle:
	case ValueType::VariablePointer:
	case ValueType::FunctionPointer:
	case ValueType::NamedFunctionPointer:
		return builder_.createPointerType(nullptr, pointerBits); // void*
	case ValueType::Struct:
	case ValueType::Enum:
	case ValueType::Class:
	case ValueType::Interface:
	case ValueType::ComInterface:
	case ValueType::Array:
	case ValueType::None:
	case ValueType::Unknown:
		break;
	}
	return nullptr;
}

} // namespace yc
