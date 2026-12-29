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

Program::Program(std::vector<const yca::INode*> sources, const std::vector<const yca::INode*>& references) : sources_(std::move(sources))
{
	// EXE の開始位置の処理が使う
	imports_["kernel32.dll"].insert("ExitProcess");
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
			default:
				break;
			}
		}
	}
	for (const yca::INode* reference : references) {
		addReference(*reference);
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

	std::set<std::string>& names = imports_[library];
	for (uint32_t i = 0; i < declaration.getChildCount(); ++i) {
		const yca::INode& function = *declaration.getChild(i);
		const std::string name(detailOf(function).empty() ? textOf(function) : detailOf(function));
		if (hasControlCharacter(name)) {
			throw FatalError(ExitCode::InternalError, "'" + library + "' の外部関数 '" + std::string(textOf(function)) + "' の、DLL 内の名前が正しくありません");
		}
		names.insert(name);
		symbols_.emplace(&function, importSymbol(library, name));
	}
}

void Program::addReference(const yca::INode& reference)
{
	const std::string library = toLower(textOf(reference));
	for (uint32_t i = 0; i < reference.getChildCount(); ++i) {
		const yca::INode& package = *reference.getChild(i);
		for (uint32_t j = 0; j < package.getChildCount(); ++j) {
			const yca::INode& definition = *package.getChild(j);
			if (definition.getKind() == yca::NodeKind::ReferenceStruct || definition.getKind() == yca::NodeKind::ReferenceEnum) {
				typeOwners_.emplace(&definition, TypeOwner{ textOf(reference), textOf(package) });
			} else if (definition.getKind() == yca::NodeKind::ReferenceFunction) {
				const std::string name = std::string(textOf(package)) + "." + std::string(textOf(definition));
				imports_[library].insert(name);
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
