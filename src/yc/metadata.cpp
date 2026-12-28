// metadata.cpp : EXE / DLL に埋め込む宣言情報（形式は docs/implementation/meta-data.md）
#include "pch.h"
#include "metadata.h"

#include <map>

#include "errors.h"
#include "program.h"

namespace yc {
namespace {

constexpr std::string_view magic = "YLANGMD1";
constexpr uint16_t majorVersion = 1;
constexpr uint16_t minorVersion = 0;
constexpr size_t headerSize = 24;

constexpr uint16_t packageKind = 1;
constexpr uint16_t functionKind = 2;

constexpr uint8_t publicVisibility = 1;
constexpr uint8_t internalVisibility = 3;

/// <summary>パッケージの関数。関数名の順に並ぶ。</summary>
using Functions = std::map<std::string_view, const yca::INode*>;

/// <summary>整数をリトルエンディアンで追加する。</summary>
template <typename Integer>
void append(std::string& output, Integer value)
{
	for (size_t i = 0; i < sizeof(Integer); ++i) {
		output += static_cast<char>(static_cast<uint64_t>(value) >> (i * 8) & 0xFF);
	}
}

/// <summary>長さを uint32 に変換する。収まらない場合は FatalError を投げる。</summary>
uint32_t checkedLength(size_t length)
{
	if (length > UINT32_MAX) throw FatalError(ExitCode::InternalError, "宣言の情報が大きすぎるため、メタデータを作成できません");
	return static_cast<uint32_t>(length);
}

/// <summary>長さを付けた文字列を追加する。</summary>
void appendString(std::string& output, std::string_view text)
{
	append(output, checkedLength(text.size()));
	output += text;
}

/// <summary>レコードを追加する。</summary>
void appendRecord(std::string& output, uint16_t kind, std::string_view payload)
{
	append(output, kind);
	append(output, uint16_t{ 0 }); // flags
	append(output, checkedLength(payload.size()));
	output += payload;
}

/// <summary>記録する型の名前を返す。参照側のオプションで意味が変わらないように、エイリアスではなく実際の型の名前にする。</summary>
std::string_view recordedTypeName(yca::ValueType type)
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
	case ValueType::None:
	case ValueType::Unknown:
		break;
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（メタデータに記録できない型です）");
}

/// <summary>関数レコードの payload を作る。</summary>
/// <param name="packageIndex">所属パッケージのレコード番号。</param>
/// <param name="function">Function のノード。</param>
std::string createFunctionPayload(uint32_t packageIndex, const yca::INode& function)
{
	const yca::INode& parameters = *function.getChild(0);
	const yca::INode* const returnType = function.getChild(1);
	if (parameters.getChildCount() > UINT16_MAX) {
		throw FatalError(ExitCode::InternalError, "関数 '" + std::string(textOf(function)) + "' の引数が多すぎるため、メタデータを作成できません（上限は "
			+ std::to_string(UINT16_MAX) + " 個）");
	}

	std::string payload;
	append(payload, packageIndex);
	appendString(payload, textOf(function));
	append(payload, function.getAccess() == yca::Access::Public ? publicVisibility : internalVisibility);
	append(payload, static_cast<uint8_t>(returnType ? 1 : 0));
	append(payload, static_cast<uint16_t>(parameters.getChildCount()));
	if (returnType) appendString(payload, recordedTypeName(returnType->getType()));
	for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
		const yca::INode& parameter = *parameters.getChild(i);
		appendString(payload, textOf(parameter));
		append(payload, static_cast<uint8_t>(parameter.isConstant() ? 1 : 0));
		appendString(payload, recordedTypeName(parameter.getType()));
	}
	return payload;
}

/// <summary>すべてのソースのパッケージと関数を、名前の UTF-8 のバイト順に集める。</summary>
std::map<std::string_view, Functions> collectPackages(const std::vector<const yca::INode*>& sources)
{
	std::map<std::string_view, Functions> packages;
	for (const yca::INode* source : sources) {
		Functions* functions = nullptr;
		for (uint32_t i = 0; i < source->getChildCount(); ++i) {
			const yca::INode& child = *source->getChild(i);
			if (child.getKind() == yca::NodeKind::PackageDeclaration) {
				functions = &packages[textOf(child)];
			} else if (child.getKind() == yca::NodeKind::Function) {
				// パッケージ宣言は必ずファイルの先頭にある（構文解析で検査済み）
				functions->emplace(textOf(child), &child);
			}
		}
	}
	return packages;
}

} // namespace

std::string createMetadata(const std::vector<const yca::INode*>& sources)
{
	const std::map<std::string_view, Functions> packages = collectPackages(sources);

	std::string records;
	uint32_t recordCount = 0;
	for (const auto& [name, functions] : packages) {
		std::string payload;
		appendString(payload, name);
		appendRecord(records, packageKind, payload);
		++recordCount;
	}
	uint32_t packageIndex = 0;
	for (const auto& [name, functions] : packages) {
		for (const auto& [functionName, function] : functions) {
			appendRecord(records, functionKind, createFunctionPayload(packageIndex, *function));
			++recordCount;
		}
		++packageIndex;
	}

	std::string result(magic);
	append(result, majorVersion);
	append(result, minorVersion);
	append(result, checkedLength(headerSize + records.size()));
	append(result, recordCount);
	append(result, uint32_t{ 0 }); // reserved
	return result + records;
}

std::string createMetadataResource(std::string_view metadata)
{
	constexpr std::u16string_view name = u"YLANG_METADATA";
	constexpr uint16_t ordinalMark = 0xFFFF; // 次の uint16 が、名前ではなく番号であることを表す
	constexpr uint16_t rcdataType = 10;
	constexpr uint32_t resourceAlignment = 4;
	const auto align = [](std::string& output) { output.resize((output.size() + resourceAlignment - 1) / resourceAlignment * resourceAlignment); };

	// 32 ビット形式の .res であることを表す、空のリソース
	std::string result;
	append(result, uint32_t{ 0 });
	append(result, uint32_t{ 32 });
	append(result, ordinalMark);
	append(result, uint16_t{ 0 });
	append(result, ordinalMark);
	append(result, uint16_t{ 0 });
	result.append(16, '\0');

	std::string identifier;
	append(identifier, ordinalMark);
	append(identifier, rcdataType);
	for (const char16_t c : name) append(identifier, static_cast<uint16_t>(c));
	append(identifier, uint16_t{ 0 });
	align(identifier);

	// 長さの 2 項目（8 バイト）と、識別子の後の 16 バイトを含む
	append(result, checkedLength(metadata.size()));
	append(result, static_cast<uint32_t>(8 + identifier.size() + 16));
	result += identifier;
	append(result, uint32_t{ 0 }); // DataVersion
	append(result, uint16_t{ 0 }); // MemoryFlags
	append(result, uint16_t{ 0 }); // LanguageId（中立）
	append(result, uint32_t{ 0 }); // Version
	append(result, uint32_t{ 0 }); // Characteristics
	result += metadata;
	align(result);
	return result;
}

} // namespace yc
