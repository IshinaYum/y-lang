// metadata.cpp : EXE / DLL に埋め込む宣言情報（形式は docs/implementation/meta-data.md）
#include "pch.h"
#include "metadata.h"

#include <map>
#include <set>
#include <tuple>

#include "errors.h"
#include "layout.h"

namespace yc {
namespace {

constexpr std::string_view magic = "YLANGMD1";
// 例外処理に対応したコンパイラが作ったことを表す。例外が伝わったときに所有者を破棄しない、前の DLL と区別するため、宣言の内容によらずに同じ値にする
constexpr uint16_t majorVersion = 6;
constexpr uint16_t minorVersion = 0;
constexpr uint16_t comMinorVersion = 1; // COM インタフェースのレコードがある場合
constexpr uint16_t functionPointerMinorVersion = 2; // 関数ポインタ型のレコードがある場合
constexpr uint16_t ownedStringMinorVersion = 3; // 文字列型の所有者がある場合
constexpr uint16_t abiMinorVersion = 4; // ABI ID のレコードがある場合
constexpr size_t headerSize = 24;

constexpr uint16_t packageKind = 1;
constexpr uint16_t functionKind = 2;
constexpr uint16_t structKind = 3;
constexpr uint16_t enumKind = 4;
constexpr uint16_t externalTypeKind = 5;
constexpr uint16_t classKind = 6;
constexpr uint16_t interfaceKind = 7;
constexpr uint16_t comInterfaceKind = 8;
constexpr uint16_t functionPointerKind = 9;
constexpr uint16_t abiKind = 10;
constexpr uint16_t usedAbiKind = 11;

// 引数のレコードの isConst
constexpr uint8_t constParameter = 1;
constexpr uint8_t ownerParameter = 2;

// 関数のレコードの hasReturnType
constexpr uint8_t noReturnType = 0;
constexpr uint8_t borrowedReturnType = 1;
constexpr uint8_t ownedReturnType = 2;

// プロパティの flags
constexpr uint8_t ownerProperty = 1;
constexpr uint8_t staticProperty = 2;
constexpr uint8_t readonlyProperty = 4;
constexpr uint8_t accessorProperty = 8;
constexpr uint8_t settableProperty = 16;
constexpr uint8_t overrideProperty = 32;

// メソッドの flags
constexpr uint8_t classFunction = 1;
constexpr uint8_t overrideMethod = 2;

/// <summary>名前の順に並べた宣言。</summary>
using Declarations = std::map<std::string_view, const yca::INode*>;

/// <summary>パッケージの中の宣言。</summary>
struct Package {
	/// <summary>構造体。</summary>
	Declarations structures;
	/// <summary>列挙。</summary>
	Declarations enumerations;
	/// <summary>クラス。</summary>
	Declarations classes;
	/// <summary>インタフェース。</summary>
	Declarations interfaces;
	/// <summary>COM インタフェース。</summary>
	Declarations comInterfaces;
	/// <summary>関数ポインタ型。</summary>
	Declarations functionPointers;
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

/// <summary>アクセス修飾子を表す番号を返す。</summary>
uint8_t visibilityOf(yca::Access access)
{
	switch (access) {
	case yca::Access::Public: return 1;
	case yca::Access::Publicted: return 2;
	case yca::Access::Internal: return 3;
	case yca::Access::Protected: return 4;
	case yca::Access::Intected: return 5;
	case yca::Access::Instance: return 6;
	case yca::Access::Inside: return 7;
	case yca::Access::Private: return 8;
	case yca::Access::Owner: return 9;
	case yca::Access::None: break;
	}
	throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（アクセス修飾子が決まっていません）");
}

/// <summary>宣言の内容から、レコードの payload を作る。</summary>
class PayloadWriter {
public:
	/// <summary>コンパイル単位全体の情報を指定して作る。</summary>
	explicit PayloadWriter(const Program& program) : program_(program)
	{
	}

	/// <summary>関数または関数ポインタ型のレコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="function">Function または FunctionPointer のノード。</param>
	std::string function(uint32_t packageIndex, const yca::INode& function)
	{
		std::string payload = begin(packageIndex, function);
		appendSignature(payload, function);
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

	/// <summary>クラスレコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="declaration">Class のノード。</param>
	std::string classRecord(uint32_t packageIndex, const yca::INode& declaration)
	{
		std::string payload = begin(packageIndex, declaration);
		const yca::INode* const base = baseTypeOf(declaration);
		append(payload, static_cast<uint8_t>(base ? 1 : 0));
		if (base) appendType(payload, *base);
		append(payload, static_cast<uint32_t>(layouts_.ofObject(declaration).size));
		const std::vector<const yca::INode*> interfaces = newInterfacesOf(declaration);
		append(payload, static_cast<uint32_t>(interfaces.size()));
		for (const yca::INode* target : interfaces) {
			appendDeclaredType(payload, *target);
			append(payload, static_cast<uint32_t>(layouts_.interfaceOffset(declaration, *target)));
		}

		std::string properties;
		std::string constructors;
		std::string methods;
		uint32_t propertyCount = 0;
		uint32_t constructorCount = 0;
		uint32_t methodCount = 0;
		for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
			const yca::INode& member = *declaration.getChild(i);
			switch (member.getKind()) {
			case yca::NodeKind::Property:
				appendProperty(properties, declaration, member);
				++propertyCount;
				break;
			case yca::NodeKind::Constructor:
				append(constructors, visibilityOf(member.getAccess()));
				append(constructors, parameterCountOf(member));
				appendParameters(constructors, member);
				++constructorCount;
				break;
			case yca::NodeKind::Method:
			case yca::NodeKind::ClassFunction:
				appendMethod(methods, member);
				++methodCount;
				break;
			default:
				break;
			}
		}
		if (constructorCount == 0) {
			// 省略した場合は、引数の無い public なコンストラクタがある
			append(constructors, visibilityOf(yca::Access::Public));
			append(constructors, uint16_t{ 0 });
			constructorCount = 1;
		}
		append(payload, propertyCount);
		payload += properties;
		append(payload, constructorCount);
		payload += constructors;
		append(payload, methodCount);
		payload += methods;
		return payload;
	}

	/// <summary>インタフェースのレコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="declaration">Interface のノード。</param>
	std::string interfaceRecord(uint32_t packageIndex, const yca::INode& declaration)
	{
		std::string payload = begin(packageIndex, declaration);
		const yca::INode* const bases = declaration.getChild(0);
		append(payload, bases ? bases->getChildCount() : 0);
		for (uint32_t i = 0; bases && i < bases->getChildCount(); ++i) appendType(payload, *bases->getChild(i));

		std::string properties;
		std::string methods;
		uint32_t propertyCount = 0;
		for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
			const yca::INode& member = *declaration.getChild(i);
			if (isProperty(member)) {
				appendProperty(properties, declaration, member);
				++propertyCount;
			} else {
				appendMethod(methods, member);
			}
		}
		append(payload, propertyCount);
		payload += properties;
		append(payload, declaration.getChildCount() - 1 - propertyCount);
		return payload + methods;
	}

	/// <summary>COM インタフェースのレコードの payload を作る。</summary>
	/// <param name="packageIndex">所属パッケージのレコード番号。</param>
	/// <param name="declaration">ComInterface のノード。</param>
	std::string comInterfaceRecord(uint32_t packageIndex, const yca::INode& declaration)
	{
		std::string payload = begin(packageIndex, declaration);
		payload += iidOf(declaration);
		append(payload, declaration.getChildCount() - 1);
		for (uint32_t i = 1; i < declaration.getChildCount(); ++i) appendMethod(payload, *declaration.getChild(i));
		return payload;
	}

	/// <summary>ここまでに使われた、別の DLL の型を返す。</summary>
	const ExternalTypes& externalTypes() const
	{
		return externalTypes_;
	}

	/// <summary>追加した内容に、文字列型の所有者があるかどうかを返す。</summary>
	bool usesOwnedString() const noexcept
	{
		return usesOwnedString_;
	}

private:
	/// <summary>関数と型に共通の、先頭の項目を作る。</summary>
	static std::string begin(uint32_t packageIndex, const yca::INode& declaration)
	{
		std::string payload;
		append(payload, packageIndex);
		appendString(payload, textOf(declaration));
		append(payload, visibilityOf(declaration.getAccess()));
		return payload;
	}

	/// <summary>引数の数を返す。多すぎる場合は FatalError を投げる。</summary>
	/// <param name="function">最初の子が ParameterList のノード。</param>
	static uint16_t parameterCountOf(const yca::INode& function)
	{
		const uint32_t count = function.getChild(0)->getChildCount();
		if (count > UINT16_MAX) {
			throw FatalError(ExitCode::InternalError, "関数 '" + std::string(textOf(function)) + "' の引数が多すぎるため、メタデータを作成できません（上限は "
				+ std::to_string(UINT16_MAX) + " 個）");
		}
		return static_cast<uint16_t>(count);
	}

	/// <summary>関数・メソッドの戻り値と引数を追加する。</summary>
	void appendSignature(std::string& payload, const yca::INode& function)
	{
		const yca::INode* const returnType = function.getChild(1);
		append(payload, !returnType ? noReturnType : hasFlag(function, yca::NodeFlagOwner) ? ownedReturnType : borrowedReturnType);
		append(payload, parameterCountOf(function));
		if (returnType) appendType(payload, *returnType);
		noteOwner(function, returnType);
		appendParameters(payload, function);
	}

	/// <summary>引数の列を追加する。</summary>
	/// <param name="function">最初の子が ParameterList のノード。</param>
	void appendParameters(std::string& payload, const yca::INode& function)
	{
		const yca::INode& parameters = *function.getChild(0);
		for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
			const yca::INode& parameter = *parameters.getChild(i);
			appendString(payload, textOf(parameter));
			append(payload, static_cast<uint8_t>((parameter.isConstant() ? constParameter : 0) | (hasFlag(parameter, yca::NodeFlagOwner) ? ownerParameter : 0)));
			appendType(payload, parameter);
			noteOwner(parameter, &parameter);
		}
	}

	/// <summary>名前に「$」の付いた宣言の型が文字列の場合に、記録する。</summary>
	/// <param name="declaration">宣言。</param>
	/// <param name="type">型を表すノード。無い場合は nullptr。</param>
	void noteOwner(const yca::INode& declaration, const yca::INode* type)
	{
		if (type && hasFlag(declaration, yca::NodeFlagOwner) && isString(type->getType())) usesOwnedString_ = true;
	}

	/// <summary>メソッドまたはクラスの関数を追加する。</summary>
	void appendMethod(std::string& payload, const yca::INode& method)
	{
		appendString(payload, textOf(method));
		append(payload, visibilityOf(method.getAccess()));
		append(payload, static_cast<uint8_t>((method.getKind() == yca::NodeKind::ClassFunction ? classFunction : 0) | (hasFlag(method, yca::NodeFlagOverride) ? overrideMethod : 0)));
		appendSignature(payload, method);
	}

	/// <summary>プロパティを追加する。</summary>
	void appendProperty(std::string& payload, const yca::INode& declaration, const yca::INode& property)
	{
		const yca::INode* const setter = property.getChild(3);
		const auto bit = [&](yca::NodeFlag flag, uint8_t value) { return hasFlag(property, flag) ? value : 0; };
		appendString(payload, textOf(property));
		append(payload, visibilityOf(property.getAccess()));
		appendType(payload, property);
		noteOwner(property, &property);
		append(payload, static_cast<uint8_t>(bit(yca::NodeFlagOwner, ownerProperty) | bit(yca::NodeFlagStatic, staticProperty)
			| bit(yca::NodeFlagReadonly, readonlyProperty) | bit(yca::NodeFlagAccessor, accessorProperty) | (setter ? settableProperty : 0)
			| bit(yca::NodeFlagOverride, overrideProperty)));
		append(payload, visibilityOf((setter ? *setter : property).getAccess()));
		append(payload, isStoredProperty(property) ? static_cast<uint32_t>(layouts_.propertyOffset(declaration, property)) : uint32_t{ 0 });
	}

	/// <summary>式や宣言のノードが表す型の名前を追加する。</summary>
	void appendType(std::string& payload, const yca::INode& node)
	{
		if (node.getType() == yca::ValueType::Array) noteOwner(elementOf(node), &elementOf(node));
		const yca::INode* const declaration = (node.getType() == yca::ValueType::Array ? elementOf(node) : node).getTypeDeclaration();
		if (declaration) addDeclaration(*declaration);
		appendString(payload, program_.typeNameOf(node));
	}

	/// <summary>構造体・列挙・クラス・インタフェースの宣言が表す型の名前を追加する。</summary>
	void appendDeclaredType(std::string& payload, const yca::INode& declaration)
	{
		addDeclaration(declaration);
		appendString(payload, program_.declaredNameOf(declaration));
	}

	/// <summary>使った型が別の DLL の型の場合に、記録する。</summary>
	void addDeclaration(const yca::INode& declaration)
	{
		const TypeOwner& owner = program_.ownerOf(declaration);
		if (!owner.library.empty()) externalTypes_.emplace(owner.package, textOf(declaration), owner.library);
	}

	const Program& program_;
	Layouts layouts_;
	ExternalTypes externalTypes_;
	bool usesOwnedString_ = false;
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
			case yca::NodeKind::Class:
				package->classes.emplace(textOf(child), &child);
				break;
			case yca::NodeKind::Interface:
				package->interfaces.emplace(textOf(child), &child);
				break;
			case yca::NodeKind::ComInterface:
				package->comInterfaces.emplace(textOf(child), &child);
				break;
			case yca::NodeKind::FunctionPointer:
				package->functionPointers.emplace(textOf(child), &child);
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

std::string createMetadata(const Program& program, std::string_view abiId, std::set<std::string> usedAbis)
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
	std::string interfaceRecords;
	std::string comInterfaceRecords;
	std::string functionPointerRecords;
	std::string classRecords;
	std::string functionRecords;
	PayloadWriter writer(program);
	uint32_t packageIndex = 0;
	for (const auto& [name, package] : packages) {
		std::string payload;
		appendString(payload, name);
		add(packageRecords, packageKind, payload);
		for (const auto& [structureName, structure] : package.structures) add(structureRecords, structKind, writer.structure(packageIndex, *structure));
		for (const auto& [enumerationName, enumeration] : package.enumerations) add(enumerationRecords, enumKind, writer.enumeration(packageIndex, *enumeration));
		for (const auto& [interfaceName, declaration] : package.interfaces) add(interfaceRecords, interfaceKind, writer.interfaceRecord(packageIndex, *declaration));
		for (const auto& [interfaceName, declaration] : package.comInterfaces) add(comInterfaceRecords, comInterfaceKind, writer.comInterfaceRecord(packageIndex, *declaration));
		for (const auto& [pointerName, declaration] : package.functionPointers) add(functionPointerRecords, functionPointerKind, writer.function(packageIndex, *declaration));
		for (const auto& [className, declaration] : package.classes) add(classRecords, classKind, writer.classRecord(packageIndex, *declaration));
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
		// 関数を使わなくても、型の配置に依存する
		for (const auto& [key, abi] : program.abis()) {
			if (abi.library == library) usedAbis.insert(key);
		}
	}
	std::string abiRecords;
	if (!abiId.empty()) add(abiRecords, abiKind, guidBytes(abiId));
	for (const std::string& key : usedAbis) {
		const ReferencedAbi& abi = program.abis().at(key);
		std::string payload;
		appendString(payload, abi.library);
		add(abiRecords, usedAbiKind, payload + guidBytes(abi.id));
	}

	const std::string records = packageRecords + externalRecords + structureRecords + enumerationRecords + interfaceRecords + comInterfaceRecords + functionPointerRecords + classRecords + functionRecords + abiRecords;
	std::string result(magic);
	append(result, majorVersion);
	// 追加した種類のレコードが無い場合は、以前のコンパイラでも読める
	append(result, !abiRecords.empty() ? abiMinorVersion : writer.usesOwnedString() ? ownedStringMinorVersion : !functionPointerRecords.empty() ? functionPointerMinorVersion : !comInterfaceRecords.empty() ? comMinorVersion : minorVersion);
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
