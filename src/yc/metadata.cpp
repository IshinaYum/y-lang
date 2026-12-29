// metadata.cpp : EXE / DLL に埋め込む宣言情報（形式は docs/implementation/meta-data.md）
#include "pch.h"
#include "metadata.h"

#include <map>
#include <set>
#include <tuple>

#include "errors.h"

namespace yc {
namespace {

constexpr std::string_view magic = "YLANGMD1";
// 構造体・列挙を宣言していない場合は、古い yc でも読めるように 1 のままにする
constexpr uint16_t functionMajorVersion = 1;
constexpr uint16_t typeMajorVersion = 2;
constexpr uint16_t minorVersion = 0;
constexpr size_t headerSize = 24;

constexpr uint16_t packageKind = 1;
constexpr uint16_t functionKind = 2;
constexpr uint16_t structKind = 3;
constexpr uint16_t enumKind = 4;
constexpr uint16_t externalTypeKind = 5;

constexpr uint8_t publicVisibility = 1;
constexpr uint8_t internalVisibility = 3;

/// <summary>名前の順に並べた宣言。</summary>
using Declarations = std::map<std::string_view, const yca::INode*>;

/// <summary>パッケージの中の宣言。</summary>
struct Package {
	/// <summary>構造体。</summary>
	Declarations structures;
	/// <summary>列挙。</summary>
	Declarations enumerations;
	/// <summary>関数。</summary>
	Declarations functions;
};

/// <summary>別の DLL の型。パッケージ名、型名、DLL のファイル名の順に並ぶ。</summary>
using ExternalTypes = std::set<std::tuple<std::string_view, std::string_view, std::string_view>>;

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

/// <summary>記録するプリミティブ型の名前を返す。参照側のオプションで意味が変わらないように、エイリアスではなく実際の型の名前にする。</summary>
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
	case ValueType::VariablePointer:
	case ValueType::FunctionPointer:
	case ValueType::None:
	case ValueType::Unknown:
		break;
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（メタデータに記録できない型です）");
}

/// <summary>宣言の内容から、レコードの payload を作る。</summary>
class PayloadWriter {
public:
	/// <summary>コンパイル単位全体の情報を指定して作る。</summary>
	explicit PayloadWriter(const Program& program) : program_(program)
	{
	}

	/// <summary>関数レコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="function">Function のノード。</param>
	std::string function(uint32_t packageIndex, const yca::INode& function)
	{
		const yca::INode& parameters = *function.getChild(0);
		const yca::INode* const returnType = function.getChild(1);
		if (parameters.getChildCount() > UINT16_MAX) {
			throw FatalError(ExitCode::InternalError, "関数 '" + std::string(textOf(function)) + "' の引数が多すぎるため、メタデータを作成できません（上限は "
				+ std::to_string(UINT16_MAX) + " 個）");
		}

		std::string payload = begin(packageIndex, function);
		append(payload, static_cast<uint8_t>(returnType ? 1 : 0));
		append(payload, static_cast<uint16_t>(parameters.getChildCount()));
		if (returnType) appendType(payload, *returnType);
		for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
			const yca::INode& parameter = *parameters.getChild(i);
			appendString(payload, textOf(parameter));
			append(payload, static_cast<uint8_t>(parameter.isConstant() ? 1 : 0));
			appendType(payload, parameter);
		}
		return payload;
	}

	/// <summary>構造体レコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="structure">Struct のノード。</param>
	std::string structure(uint32_t packageIndex, const yca::INode& structure)
	{
		const yca::INode* const base = structure.getChild(0);
		std::string payload = begin(packageIndex, structure);
		append(payload, static_cast<uint8_t>(base ? 1 : 0));
		append(payload, structure.getChildCount() - 1);
		if (base) appendType(payload, *base);
		for (uint32_t i = 1; i < structure.getChildCount(); ++i) {
			const yca::INode& field = *structure.getChild(i);
			appendString(payload, textOf(field));
			appendType(payload, field);
		}
		return payload;
	}

	/// <summary>列挙レコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="enumeration">Enum のノード。</param>
	static std::string enumeration(uint32_t packageIndex, const yca::INode& enumeration)
	{
		std::string payload = begin(packageIndex, enumeration);
		append(payload, enumeration.getChildCount());
		for (uint32_t i = 0; i < enumeration.getChildCount(); ++i) {
			const yca::INode& member = *enumeration.getChild(i);
			appendString(payload, textOf(member));
			append(payload, static_cast<uint32_t>(member.getIntegerValue()));
		}
		return payload;
	}

	/// <summary>ここまでに使われた、別の DLL の型を返す。</summary>
	const ExternalTypes& externalTypes() const
	{
		return externalTypes_;
	}

private:
	/// <summary>関数・構造体・列挙に共通の、先頭の項目を作る。</summary>
	static std::string begin(uint32_t packageIndex, const yca::INode& declaration)
	{
		std::string payload;
		append(payload, packageIndex);
		appendString(payload, textOf(declaration));
		append(payload, declaration.getAccess() == yca::Access::Public ? publicVisibility : internalVisibility);
		return payload;
	}

	/// <summary>式や宣言のノードが表す型の名前を追加する。</summary>
	void appendType(std::string& payload, const yca::INode& node)
	{
		const yca::INode* const declaration = node.getTypeDeclaration();
		if (!declaration) {
			appendString(payload, primitiveTypeName(node.getType()));
			return;
		}
		const TypeOwner& owner = program_.ownerOf(*declaration);
		appendString(payload, std::string(owner.package) + "." + std::string(textOf(*declaration)));
		if (!owner.library.empty()) externalTypes_.emplace(owner.package, textOf(*declaration), owner.library);
	}

	const Program& program_;
	ExternalTypes externalTypes_;
};

/// <summary>すべてのソースのパッケージと宣言を、名前の UTF-8 のバイト順に集める。</summary>
std::map<std::string_view, Package> collectPackages(const std::vector<const yca::INode*>& sources)
{
	std::map<std::string_view, Package> packages;
	for (const yca::INode* source : sources) {
		// パッケージ宣言は必ずファイルの先頭にある（構文解析で検査済み）
		Package* package = nullptr;
		for (uint32_t i = 0; i < source->getChildCount(); ++i) {
			const yca::INode& child = *source->getChild(i);
			switch (child.getKind()) {
			case yca::NodeKind::PackageDeclaration:
				package = &packages[textOf(child)];
				break;
			case yca::NodeKind::Struct:
				package->structures.emplace(textOf(child), &child);
				break;
			case yca::NodeKind::Enum:
				package->enumerations.emplace(textOf(child), &child);
				break;
			case yca::NodeKind::Function:
				package->functions.emplace(textOf(child), &child);
				break;
			default:
				break;
			}
		}
	}
	return packages;
}

} // namespace

std::string createMetadata(const Program& program)
{
	const std::map<std::string_view, Package> packages = collectPackages(program.sources());
	uint32_t recordCount = 0;
	const auto add = [&](std::string& records, uint16_t kind, std::string_view payload) {
		appendRecord(records, kind, payload);
		++recordCount;
	};

	std::string packageRecords;
	std::string structureRecords;
	std::string enumerationRecords;
	std::string functionRecords;
	PayloadWriter writer(program);
	uint32_t packageIndex = 0;
	for (const auto& [name, package] : packages) {
		std::string payload;
		appendString(payload, name);
		add(packageRecords, packageKind, payload);
		for (const auto& [structureName, structure] : package.structures) add(structureRecords, structKind, writer.structure(packageIndex, *structure));
		for (const auto& [enumerationName, enumeration] : package.enumerations) add(enumerationRecords, enumKind, writer.enumeration(packageIndex, *enumeration));
		for (const auto& [functionName, function] : package.functions) add(functionRecords, functionKind, writer.function(packageIndex, *function));
		++packageIndex;
	}
	std::string externalRecords;
	for (const auto& [package, name, library] : writer.externalTypes()) {
		std::string payload;
		appendString(payload, library);
		appendString(payload, package);
		appendString(payload, name);
		add(externalRecords, externalTypeKind, payload);
	}

	const bool hasTypes = !structureRecords.empty() || !enumerationRecords.empty() || !externalRecords.empty();
	const std::string records = packageRecords + externalRecords + structureRecords + enumerationRecords + functionRecords;
	std::string result(magic);
	append(result, hasTypes ? typeMajorVersion : functionMajorVersion);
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
