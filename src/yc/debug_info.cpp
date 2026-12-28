// debug_info.cpp : デバッグ情報（CodeView）の作成
// LLVM のヘッダーと windows.h のマクロが衝突するので、pch.h を使わない
#include "debug_info.h"

#include <vector>

#include "llvm/ADT/StringExtras.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/Support/SHA256.h"

#include "command_line.h"

namespace yc {

DebugInfo::DebugInfo(llvm::Module& module, const DebugSource& source, bool isOptimized)
	: context_(module.getContext()), builder_(module), isOptimized_(isOptimized)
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

llvm::DIScope* DebugInfo::addFunction(const yca::INode& node, llvm::Function& function)
{
	const yca::INode& parameters = *node.getChild(0);
	const yca::INode* const returnType = node.getChild(1);
	std::vector<llvm::Metadata*> types{ returnType ? typeOf(returnType->getType()) : nullptr };
	for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
		types.push_back(typeOf(parameters.getChild(i)->getType()));
	}

	llvm::DISubprogram::DISPFlags flags = llvm::DISubprogram::SPFlagDefinition;
	if (function.hasLocalLinkage()) flags |= llvm::DISubprogram::SPFlagLocalToUnit;
	if (isOptimized_) flags |= llvm::DISubprogram::SPFlagOptimized;
	const uint32_t line = node.getLocation().line;
	llvm::DISubprogram* const subprogram = builder_.createFunction(file_, function.getName(), function.getName(), file_, line,
		builder_.createSubroutineType(builder_.getOrCreateTypeArray(types)), line, llvm::DINode::FlagPrototyped, flags);
	function.setSubprogram(subprogram);
	return subprogram;
}

llvm::DIScope* DebugInfo::addBlock(const yca::INode& node, llvm::DIScope* parent)
{
	const yca::Location location = node.getLocation();
	return builder_.createLexicalBlock(parent, file_, location.line, location.column);
}

void DebugInfo::addVariable(const yca::INode& declaration, uint32_t argumentNumber, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder)
{
	const uint32_t line = declaration.getLocation().line;
	llvm::DIType* const type = typeOf(declaration.getType());
	// 使っていない変数も、デバッガーで見えるように残す
	llvm::DILocalVariable* const variable = argumentNumber != 0
		? builder_.createParameterVariable(scope, textOf(declaration), argumentNumber, file_, line, type, true)
		: builder_.createAutoVariable(scope, textOf(declaration), file_, line, type, true);
	builder_.insertDeclare(slot, variable, builder_.createExpression(), locationOf(declaration.getLocation(), scope).get(), builder.GetInsertBlock());
}

llvm::DebugLoc DebugInfo::locationOf(yca::Location location, llvm::DIScope* scope) const
{
	// 列を記録すると、Visual Studio が文の一部だけを強調表示するので、行だけにする
	return llvm::DILocation::get(context_, location.line, 0, scope);
}

void DebugInfo::finish()
{
	builder_.finalize();
}

llvm::DIType* DebugInfo::typeOf(yca::ValueType type)
{
	llvm::DIType*& result = types_[type];
	if (!result) result = createType(type);
	return result;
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
	case ValueType::Handle: return builder_.createPointerType(nullptr, pointerBits); // void*
	case ValueType::None:
	case ValueType::Unknown:
		break;
	}
	return nullptr;
}

} // namespace yc
