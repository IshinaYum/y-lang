// metadata.cpp : 参照する DLL のメタデータの読み取り（形式は docs/implementation/meta-data.md）
#include "pch.h"
#include "metadata.h"

#include <algorithm>
#include <unordered_map>

#include "builtin.h"
#include "lexer.h"
#include "types.h"

namespace yca {
namespace {

constexpr std::string_view magic = "YLANGMD1";
// 例外処理に対応したコンパイラが作った DLL のバージョン。これより前の DLL は、例外が伝わったときに所有者を破棄しないので、参照できない
constexpr uint16_t supportedMajorVersion = 6;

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

// IID と ABI ID のバイト数
constexpr size_t guidSize = 16;

// 引数のレコードの isConst
constexpr uint8_t constParameter = 1;
constexpr uint8_t ownerParameter = 2;

// 関数のレコードの hasReturnType。2 は所有権付き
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

// オブジェクトの先頭の、型の情報へのポインタのサイズ。オブジェクトのアラインメントでもある
constexpr uint64_t objectHeaderSize = 8;

// 可視性の番号の順に並べたアクセス修飾子。番号は 1 から始まる
constexpr Access visibilities[] = {
	Access::Public, Access::Publicted, Access::Internal, Access::Protected, Access::Intected,
	Access::Instance, Access::Inside, Access::Private, Access::Owner,
};

// 参照する側からは見えない関数
constexpr std::string_view entrypointName = "entrypoint";

/// <summary>メタデータの中での、配列の型の書き方の先頭。</summary>
constexpr std::string_view arrayBegin = "array<";

/// <summary>メタデータを読めない場合に投げる例外。readMetadata の外には出さない。</summary>
struct MetadataError {
	/// <summary>readMetadata が返す値。</summary>
	Status status;
};

/// <summary>条件が成り立たない場合に、メタデータが壊れているとみなす。</summary>
void require(bool condition)
{
	if (!condition) throw MetadataError{ Status::InvalidMetadata };
}

/// <summary>バイト列を先頭から順に読む。範囲を超える場合は、壊れているとみなす。</summary>
class Reader {
public:
	/// <summary>読むバイト列を指定して作る。</summary>
	explicit Reader(std::string_view data) : data_(data)
	{
	}

	/// <summary>指定したバイト数を読む。</summary>
	std::string_view bytes(size_t length)
	{
		require(length <= data_.size());
		const std::string_view result = data_.substr(0, length);
		data_.remove_prefix(length);
		return result;
	}

	/// <summary>リトルエンディアンの整数を読む。</summary>
	template <typename Integer>
	Integer integer()
	{
		uint64_t value = 0;
		const std::string_view source = bytes(sizeof(Integer));
		for (size_t i = 0; i < source.size(); ++i) {
			value |= static_cast<uint64_t>(static_cast<uint8_t>(source[i])) << (i * 8);
		}
		return static_cast<Integer>(value);
	}

	/// <summary>0 または 1 の値を読む。</summary>
	bool boolean()
	{
		const uint8_t value = integer<uint8_t>();
		require(value <= 1);
		return value == 1;
	}

	/// <summary>長さの付いた文字列を読む。</summary>
	std::string_view text()
	{
		return bytes(integer<uint32_t>());
	}

	/// <summary>最後まで読んだかどうかを返す。</summary>
	bool atEnd() const
	{
		return data_.empty();
	}

private:
	std::string_view data_;
};

/// <summary>プロパティの値のサイズを返す。</summary>
/// <returns>サイズ。アラインメントと同じ。構造体と、参照する DLL だけからは分からない型の場合は 0。</returns>
uint64_t scalarSizeOf(const Type& type)
{
	switch (type.kind) {
	case ValueType::Int8:
	case ValueType::UInt8:
	case ValueType::Char8:
	case ValueType::Bool:
		return 1;
	case ValueType::Int16:
	case ValueType::UInt16:
	case ValueType::Char16:
		return 2;
	case ValueType::Int32:
	case ValueType::UInt32:
	case ValueType::Char32:
	case ValueType::Float:
	case ValueType::Enum:
		return 4;
	case ValueType::Struct:
	case ValueType::Unknown:
	case ValueType::None:
		return 0;
	default:
		return 8;
	}
}

/// <summary>識別子を「.」で区切った形かどうかを返す。</summary>
bool isQualifiedName(std::string_view text)
{
	for (;;) {
		const size_t dot = text.find('.');
		if (!isIdentifierShape(text.substr(0, dot))) return false;
		if (dot == std::string_view::npos) return true;
		text.remove_prefix(dot + 1);
	}
}

/// <summary>メタデータから宣言のノードを作る。</summary>
class MetadataReader {
public:
	/// <summary>読み取った宣言の記録先を指定して作る。</summary>
	explicit MetadataReader(Reference& reference) : reference_(reference)
	{
	}

	/// <summary>すべてのレコードを読む。</summary>
	void read(std::string_view name, std::string_view metadata)
	{
		reference_.ast.root = create(NodeKind::Reference, name);

		Reader reader(metadata);
		require(reader.bytes(magic.size()) == magic);
		if (reader.integer<uint16_t>() != supportedMajorVersion) throw MetadataError{ Status::UnsupportedMetadata };
		const uint16_t minorVersion = reader.integer<uint16_t>();
		allowsUnknown_ = minorVersion >= 1;
		allowsFunctionPointer_ = minorVersion >= 2;
		allowsOwnedString_ = minorVersion >= 3;
		allowsAbi_ = minorVersion >= 4;
		require(reader.integer<uint32_t>() == metadata.size());
		const uint32_t recordCount = reader.integer<uint32_t>();
		require(reader.integer<uint32_t>() == 0); // reserved

		for (uint32_t i = 0; i < recordCount; ++i) {
			const uint16_t kind = reader.integer<uint16_t>();
			const uint16_t flags = reader.integer<uint16_t>();
			Reader payload(reader.bytes(reader.integer<uint32_t>()));
			if (kind < packageKind || kind > usedAbiKind) {
				require(allowsUnknown_);
				continue;
			}
			require(flags == 0);
			switch (kind) {
			case packageKind:
				readPackage(i, payload);
				break;
			case functionKind:
				readFunction(payload);
				break;
			case structKind:
				readStruct(payload);
				break;
			case enumKind:
				readEnum(payload);
				break;
			case externalTypeKind:
				readExternalType(payload);
				break;
			case classKind:
				readClass(payload);
				break;
			case interfaceKind:
				readInterface(payload);
				break;
			case comInterfaceKind:
				// マイナーバージョン 1 で追加した
				require(allowsUnknown_);
				readComInterface(payload);
				break;
			case functionPointerKind:
				// マイナーバージョン 2 で追加した
				require(allowsFunctionPointer_);
				readFunctionPointer(payload);
				break;
			case abiKind:
				// マイナーバージョン 4 で追加した
				require(allowsAbi_ && reference_.ast.root->detail.empty());
				reference_.ast.root->detail = readAbiId(payload);
				break;
			default:
				require(allowsAbi_);
				readUsedAbi(payload);
				break;
			}
			require(payload.atEnd() || allowsUnknown_);
		}
		require(reader.atEnd());
		resolveTypes();
		checkStructures();
		checkInterfaces();
		checkComInterfaces();
		checkFunctionPointers();
		checkClasses();
		checkExposure();
	}

private:
	/// <summary>読み取ったパッケージ。</summary>
	struct Package {
		/// <summary>ReferencePackage のノード。</summary>
		Node* node = nullptr;
		/// <summary>読み取った定義の名前。</summary>
		std::set<std::string_view> names;
	};

	/// <summary>ノードを作る。対応するソースが無いので、行と列は 0 とする。</summary>
	Node* create(NodeKind kind, std::string_view text)
	{
		return reference_.ast.create(kind, { 0, 0, 0 }, text);
	}

	/// <summary>パッケージのレコードを読む。</summary>
	void readPackage(uint32_t index, Reader& payload)
	{
		const std::string_view name = payload.text();
		require(isQualifiedName(name) && packageNames_.insert(name).second);
		Node* const node = create(NodeKind::ReferencePackage, name);
		reference_.ast.root->children.push_back(node);
		packages_[index].node = node;
	}

	/// <summary>関数のレコードを読む。</summary>
	void readFunction(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);

		const Signature signature = readSignature(payload);
		if (declaration.name == entrypointName) return;
		Node* const node = add(declaration, NodeKind::ReferenceFunction, { signature.parameters, signature.returnType });
		if (signature.returnsOwner) node->flags |= NodeFlagOwner;
	}

	/// <summary>関数・メソッドの、引数と戻り値。</summary>
	struct Signature {
		/// <summary>ParameterList のノード。</summary>
		Node* parameters;
		/// <summary>戻り値の型。値を返さない場合は nullptr。</summary>
		Node* returnType;
		/// <summary>戻り値と一緒に所有権を渡すかどうか。</summary>
		bool returnsOwner;
	};

	/// <summary>関数・メソッドの、戻り値と引数を読む。</summary>
	Signature readSignature(Reader& payload)
	{
		const uint8_t returnKind = payload.integer<uint8_t>();
		require(returnKind <= ownedReturnType);
		const uint16_t parameterCount = payload.integer<uint16_t>();
		const bool returnsOwner = returnKind == ownedReturnType;
		Node* const returnType = returnKind != 0 ? readType(payload, returnsOwner) : nullptr;
		return { readParameters(payload, parameterCount), returnType, returnsOwner };
	}

	/// <summary>引数の列を読み、ParameterList のノードを作る。</summary>
	Node* readParameters(Reader& payload, uint16_t count)
	{
		Node* const parameters = create(NodeKind::ParameterList, {});
		std::set<std::string_view> names;
		for (uint16_t i = 0; i < count; ++i) {
			const std::string_view name = payload.text();
			require(isIdentifierShape(name) && names.insert(name).second);
			const uint8_t flags = payload.integer<uint8_t>();
			require(flags <= (constParameter | ownerParameter));
			const bool isOwner = (flags & ownerParameter) != 0;
			Node* const parameter = create(NodeKind::Parameter, name);
			parameter->isConst = (flags & constParameter) != 0;
			if (isOwner) parameter->flags |= NodeFlagOwner;
			parameter->children = { readType(payload, isOwner) };
			parameters->children.push_back(parameter);
		}
		return parameters;
	}

	/// <summary>関数と型に共通の、レコードの先頭の項目。</summary>
	struct Declaration {
		/// <summary>ReferencePackage のノード。</summary>
		Node* package;
		/// <summary>名前。</summary>
		std::string_view name;
		/// <summary>public かどうか。</summary>
		bool isPublic;
	};

	/// <summary>所属するパッケージ、名前、可視性を読む。</summary>
	Declaration readDeclaration(Reader& payload)
	{
		const auto package = packages_.find(payload.integer<uint32_t>());
		require(package != packages_.end());
		const std::string_view name = payload.text();
		require(isIdentifierShape(name) && package->second.names.insert(name).second);
		const Access access = readAccess(payload);
		require(access == Access::Public || access == Access::Internal);
		return { package->second.node, name, access == Access::Public };
	}

	/// <summary>アクセス修飾子を読む。</summary>
	static Access readAccess(Reader& payload)
	{
		const uint8_t visibility = payload.integer<uint8_t>();
		require(visibility >= 1 && visibility <= std::size(visibilities));
		return visibilities[visibility - 1];
	}

	/// <summary>宣言のノードを作る。public な宣言はパッケージに追加し、internal な宣言は名前だけを記録する。</summary>
	Node* add(const Declaration& declaration, NodeKind kind, std::vector<Node*> children)
	{
		Node* const node = create(kind, declaration.name);
		node->access = declaration.isPublic ? Access::Public : Access::Internal;
		node->children = std::move(children);
		if (declaration.isPublic) {
			declaration.package->children.push_back(node);
		} else {
			reference_.internals[declaration.package->text].emplace(declaration.name);
		}
		return node;
	}

	/// <summary>構造体のレコードを読む。</summary>
	void readStruct(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);
		const bool hasBase = payload.boolean();
		const uint32_t fieldCount = payload.integer<uint32_t>();
		std::vector<Node*> children{ hasBase ? readType(payload) : nullptr };
		std::set<std::string_view> names;
		for (uint32_t i = 0; i < fieldCount; ++i) {
			const std::string_view name = payload.text();
			require(isIdentifierShape(name) && names.insert(name).second);
			Node* const field = create(NodeKind::Field, name);
			field->children = { readType(payload) };
			children.push_back(field);
		}
		require(hasBase || fieldCount != 0);
		Node* const node = add(declaration, NodeKind::ReferenceStruct, std::move(children));
		structures_.push_back(node);
		addType(declaration, Type(ValueType::Struct, *node));
	}

	/// <summary>列挙のレコードを読む。</summary>
	void readEnum(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);
		const uint32_t memberCount = payload.integer<uint32_t>();
		std::vector<Node*> children;
		std::set<std::string_view> names;
		for (uint32_t i = 0; i < memberCount; ++i) {
			const std::string_view name = payload.text();
			require(isIdentifierShape(name) && names.insert(name).second);
			Node* const member = create(NodeKind::EnumMember, name);
			member->integerValue = payload.integer<uint32_t>();
			member->children = { nullptr };
			children.push_back(member);
		}
		require(memberCount != 0);
		Node* const node = add(declaration, NodeKind::ReferenceEnum, std::move(children));
		const Type type(ValueType::Enum, *node);
		for (Node* member : node->children) member->type = type;
		addType(declaration, type);
	}

	/// <summary>クラスのレコードを読む。</summary>
	void readClass(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);
		Node* bases = nullptr;
		if (payload.boolean()) {
			bases = create(NodeKind::BaseList, {});
			bases->children = { readBaseType(payload) };
		}
		const uint32_t size = payload.integer<uint32_t>();
		require(size >= objectHeaderSize && size <= INT32_MAX && size % objectHeaderSize == 0);
		const uint32_t interfaceCount = payload.integer<uint32_t>();
		for (uint32_t i = 0; i < interfaceCount; ++i) {
			if (!bases) bases = create(NodeKind::BaseList, {});
			Node* const type = readBaseType(payload);
			type->integerValue = payload.integer<uint32_t>();
			// 基底クラスの位置は 0 なので、位置で区別できる
			require(type->integerValue >= objectHeaderSize);
			bases->children.push_back(type);
		}

		std::vector<Node*> children{ bases };
		std::set<std::string_view> names;
		const uint32_t propertyCount = payload.integer<uint32_t>();
		for (uint32_t i = 0; i < propertyCount; ++i) {
			Node* const property = readProperty(payload);
			require(names.insert(property->text).second);
			children.push_back(property);
		}
		const uint32_t constructorCount = payload.integer<uint32_t>();
		require(constructorCount != 0);
		std::set<std::vector<std::string_view>> constructors;
		for (uint32_t i = 0; i < constructorCount; ++i) {
			Node* const constructor = create(NodeKind::ReferenceConstructor, declaration.name);
			constructor->access = readAccess(payload);
			constructor->children = { readParameters(payload, payload.integer<uint16_t>()) };
			std::vector<std::string_view> types;
			for (const Node* parameter : constructor->children[0]->children) types.push_back(typeTexts_.at(parameter->children[0]));
			require(constructors.insert(std::move(types)).second);
			children.push_back(constructor);
		}
		readMethods(payload, names, children, true);
		Node* const node = add(declaration, NodeKind::ReferenceClass, std::move(children));
		node->integerValue = size;
		classes_.push_back(node);
		addType(declaration, Type(ValueType::Class, *node));
	}

	/// <summary>メソッドとクラスの関数の列を読み、ReferenceMethod のノードを作る。</summary>
	/// <param name="payload">読むレコード。</param>
	/// <param name="names">既に使われているメンバーの名前。読んだ名前を加える。</param>
	/// <param name="children">作ったノードを加える先。</param>
	/// <param name="isClassMember">クラスのメンバーかどうか。インタフェースの場合は false。</param>
	void readMethods(Reader& payload, std::set<std::string_view>& names, std::vector<Node*>& children, bool isClassMember)
	{
		const uint32_t methodCount = payload.integer<uint32_t>();
		for (uint32_t i = 0; i < methodCount; ++i) {
			const std::string_view name = payload.text();
			require(isIdentifierShape(name) && names.insert(name).second);
			Node* const method = create(NodeKind::ReferenceMethod, name);
			method->access = readAccess(payload);
			const uint8_t flags = payload.integer<uint8_t>();
			require(flags <= (isClassMember ? overrideMethod : 0));
			if (flags & classFunction) method->flags |= NodeFlagStatic;
			if (flags & overrideMethod) method->flags |= NodeFlagOverride;
			const Signature signature = readSignature(payload);
			require(isClassMember || !signature.returnsOwner);
			if (signature.returnsOwner) method->flags |= NodeFlagOwner;
			method->children = { signature.parameters, signature.returnType };
			children.push_back(method);
		}
	}

	/// <summary>インタフェースのレコードを読む。</summary>
	void readInterface(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);
		Node* bases = nullptr;
		const uint32_t baseCount = payload.integer<uint32_t>();
		for (uint32_t i = 0; i < baseCount; ++i) {
			if (!bases) bases = create(NodeKind::BaseList, {});
			bases->children.push_back(readBaseType(payload));
		}
		std::vector<Node*> children{ bases };
		std::set<std::string_view> names;
		const uint32_t propertyCount = payload.integer<uint32_t>();
		for (uint32_t i = 0; i < propertyCount; ++i) {
			Node* const property = readProperty(payload);
			require(names.insert(property->text).second && property->flags == NodeFlagAccessor);
			children.push_back(property);
		}
		readMethods(payload, names, children, false);
		for (size_t i = 1; i < children.size(); ++i) {
			require(isInterfaceAccess(children[i]->access) && (children[i]->kind != NodeKind::ReferenceProperty || !children[i]->children[3] || isInterfaceAccess(children[i]->children[3]->access)));
		}
		Node* const node = add(declaration, NodeKind::ReferenceInterface, std::move(children));
		interfaces_.push_back(node);
		addType(declaration, Type(ValueType::Interface, *node));
	}

	/// <summary>COM インタフェースのレコードを読む。</summary>
	void readComInterface(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);
		const std::string_view iid = payload.bytes(guidSize);
		std::vector<Node*> children{ nullptr };
		std::set<std::string_view> names;
		readMethods(payload, names, children, false);
		Node* const node = add(declaration, NodeKind::ReferenceComInterface, std::move(children));
		node->detail = guidText(iid);
		comInterfaces_.push_back(node);
		addType(declaration, Type(ValueType::ComInterface, *node));
	}

	/// <summary>関数ポインタ型のレコードを読む。</summary>
	void readFunctionPointer(Reader& payload)
	{
		const Declaration declaration = readDeclaration(payload);
		const Signature signature = readSignature(payload);
		require(!signature.returnsOwner);
		Node* const node = add(declaration, NodeKind::ReferenceFunctionPointer, { signature.parameters, signature.returnType });
		functionPointers_.push_back(node);
		addType(declaration, Type(ValueType::NamedFunctionPointer, *node));
	}

	/// <summary>Windows の GUID の配置のバイト列を、小文字の 8-4-4-4-12 桁の表記にする。</summary>
	static std::string guidText(std::string_view guid)
	{
		constexpr std::string_view digits = "0123456789abcdef";
		// 先頭の 3 項目は、リトルエンディアンの整数
		constexpr size_t order[guidSize] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
		std::string result;
		for (size_t i = 0; i < guidSize; ++i) {
			if (i == 4 || i == 6 || i == 8 || i == 10) result += '-';
			const auto byte = static_cast<uint8_t>(guid[order[i]]);
			result += digits[byte >> 4];
			result += digits[byte & 0x0F];
		}
		return result;
	}

	/// <summary>インタフェースのメンバーに使えるアクセス修飾子かどうかを返す。</summary>
	static bool isInterfaceAccess(Access access)
	{
		return access == Access::Public || access == Access::Publicted || access == Access::Internal || access == Access::Protected;
	}

	/// <summary>プロパティを読み、ReferenceProperty のノードを作る。</summary>
	Node* readProperty(Reader& payload)
	{
		const std::string_view name = payload.text();
		require(isIdentifierShape(name));
		const Access access = readAccess(payload);
		// 所有者かどうかは、型の後に記録されている
		Node* const type = readType(payload, false);
		const uint8_t flags = payload.integer<uint8_t>();
		require(flags < overrideProperty * 2);
		const Access setterAccess = readAccess(payload);
		const uint32_t offset = payload.integer<uint32_t>();
		const bool isStatic = (flags & staticProperty) != 0;
		const bool isReadonly = (flags & readonlyProperty) != 0;
		const bool isAccessor = (flags & accessorProperty) != 0;
		const bool hasSetter = (flags & settableProperty) != 0;
		require(!hasSetter || (isAccessor && !isReadonly));
		require((!isStatic && !isAccessor) || offset == 0);
		const bool isOverride = (flags & overrideProperty) != 0;
		require(!isOverride || (!isStatic && !isReadonly));

		Node* const node = create(NodeKind::ReferenceProperty, name);
		node->access = access;
		node->integerValue = offset;
		if (isStatic) node->flags |= NodeFlagStatic;
		if (isReadonly) node->flags |= NodeFlagReadonly;
		if (isAccessor) node->flags |= NodeFlagAccessor;
		if (isOverride) node->flags |= NodeFlagOverride;
		if (flags & ownerProperty) {
			// 静的プロパティの所有者にできるのは文字列だけ
			require(!isAccessor && !isReadonly && (!isStatic || isString(type->type)));
			node->flags |= NodeFlagOwner;
			ownerTypes_.insert(type);
		}
		Node* setter = nullptr;
		if (hasSetter) {
			Node* const parameter = create(NodeKind::Parameter, "value");
			parameter->children = { type };
			setter = create(NodeKind::Setter, {});
			setter->access = setterAccess;
			setter->flags = node->flags & NodeFlagStatic;
			setter->children = { parameter, nullptr };
		}
		node->children = { type, nullptr, nullptr, setter };
		return node;
	}

	/// <summary>別の DLL の型のレコードを読む。</summary>
	void readExternalType(Reader& payload)
	{
		ExternalType type;
		type.library = payload.text();
		type.package = payload.text();
		type.name = payload.text();
		require(!type.library.empty() && isQualifiedName(type.package) && isIdentifierShape(type.name));
		std::string name = type.package + "." + type.name;
		require(!types_.contains(name) && !isReservedClass(name) && externalTypes_.emplace(std::move(name), std::move(type)).second);
	}

	/// <summary>ABI ID を読む。</summary>
	static std::string readAbiId(Reader& payload)
	{
		const std::string_view id = payload.bytes(guidSize);
		require(id.find_first_not_of('\0') != std::string_view::npos);
		return guidText(id);
	}

	/// <summary>使用した DLL の ABI ID のレコードを読む。</summary>
	void readUsedAbi(Reader& payload)
	{
		UsedAbi used;
		used.library = payload.text();
		used.id = readAbiId(payload);
		require(!used.library.empty());
		for (const UsedAbi& other : reference_.usedAbis) require(!isSameLibrary(other.library, used.library));
		reference_.usedAbis.push_back(std::move(used));
	}

	/// <summary>この DLL の型を、型の名前から探せるようにする。</summary>
	void addType(const Declaration& declaration, Type type)
	{
		std::string name = declaration.package->text + "." + std::string(declaration.name);
		require(!externalTypes_.contains(name) && !isReservedClass(name));
		types_.emplace(std::move(name), type);
	}

	/// <summary>すべてのレコードを読んだ後で、構造体・列挙・クラス・インタフェースを表す型を決める。</summary>
	void resolveTypes()
	{
		for (Node* node : unresolved_) {
			if (const auto type = types_.find(node->text); type != types_.end()) {
				node->type = type->second;
				node->type.isNullable = node->has(NodeFlagNullable);
				continue;
			}
			const auto external = externalTypes_.find(node->text);
			const bool isBuiltin = external == externalTypes_.end();
			require(!isBuiltin || isBuiltinClass(node->text));
			ExternalType& use = isBuiltin ? reference_.externalTypes.emplace_back() : reference_.externalTypes.emplace_back(external->second);
			if (isBuiltin) {
				const size_t separator = node->text.rfind('.');
				use.package = node->text.substr(0, separator);
				use.name = node->text.substr(separator + 1);
			}
			use.node = node;
			use.isOwner = ownerTypes_.contains(node);
			use.isElement = elements_.contains(node);
			use.isOwnedElement = ownedElements_.contains(node);
			node->type = ValueType::Unknown;
		}
		for (const Node* node : ownerTypes_) require(isObject(node->type) || (allowsOwnedString_ && isString(node->type)) || node->type == ValueType::Unknown);
		for (const Node* node : elements_) require(!isObject(node->type) && !isNonNullableFunctionPointer(node->type));
		for (const Node* node : ownedElements_) require(node->type.kind != ValueType::ComInterface);
		for (const Node* node : nullableTypes_) require(canBeNullable(node->type) || node->type == ValueType::Unknown);
	}

	/// <summary>「?」の付かない関数ポインタ型かどうかを返す。値が 0 になり得る場所には使えない。</summary>
	static bool isNonNullableFunctionPointer(Type type)
	{
		return isFunctionPointer(type) && !type.isNullable;
	}

	/// <summary>public な宣言が、internal な型を使っていないことを調べる。</summary>
	void checkExposure() const
	{
		const auto check = [](const Node* type) {
			const Node* const declaration = type ? withoutArray(type->type).declaration : nullptr;
			require(!declaration || declaration->access == Access::Public);
		};
		const auto checkParameters = [&](const Node& list) {
			for (const Node* parameter : list.children) check(parameter->children[0]);
		};
		for (const Node* package : reference_.ast.root->children) {
			for (const Node* node : package->children) {
				if (node->kind == NodeKind::ReferenceFunction || node->kind == NodeKind::ReferenceFunctionPointer) {
					checkParameters(*node->children[0]);
					check(node->children[1]);
				} else if (node->kind == NodeKind::ReferenceStruct) {
					check(node->children[0]);
					for (size_t i = 1; i < node->children.size(); ++i) check(node->children[i]->children[0]);
				} else if (isClass(*node) || isInterface(*node) || isComInterface(*node)) {
					if (node->children[0]) std::for_each(node->children[0]->children.begin(), node->children[0]->children.end(), check);
					for (size_t i = 1; i < node->children.size(); ++i) {
						const Node& member = *node->children[i];
						if (!isVisibleOutside(member.access)) continue;
						if (member.kind == NodeKind::ReferenceProperty) {
							check(member.children[0]);
							continue;
						}
						checkParameters(*member.children[0]);
						if (member.kind == NodeKind::ReferenceMethod) check(member.children[1]);
					}
				}
			}
		}
	}

	/// <summary>構造体の継承元と、自分自身を含まないことを調べる。</summary>
	void checkStructures()
	{
		for (const Node* structure : structures_) {
			const Node* const base = structure->children[0];
			require(!base || base->type.kind == ValueType::Struct || base->type.kind == ValueType::Unknown);
			for (size_t i = 1; i < structure->children.size(); ++i) {
				const Type type = structure->children[i]->children[0]->type;
				require(!isObject(type) && !isNonNullableFunctionPointer(type));
			}
		}
		orderStructures(structures_, [](const Node&, Node&) { require(false); });
		for (const Node* structure : structures_) {
			const Node* const base = baseOf(*structure);
			for (size_t i = 1; base && i < structure->children.size(); ++i) {
				require(!findField(base, structure->children[i]->text));
			}
		}
	}

	/// <summary>インタフェースの継承元がインタフェースで、自分自身を継承しないことを調べる。</summary>
	void checkInterfaces() const
	{
		for (const Node* declaration : interfaces_) {
			if (!declaration->children[0]) continue;
			for (const Node* type : declaration->children[0]->children) require(type->type.kind == ValueType::Interface || type->type == ValueType::Unknown);
		}
		orderInterfaces(interfaces_, [](const Node&, Node&) { require(false); });
	}

	/// <summary>COM インタフェースのメソッドの、名前・アクセス修飾子・型を調べる。</summary>
	void checkComInterfaces() const
	{
		for (const Node* declaration : comInterfaces_) {
			for (size_t i = 1; i < declaration->children.size(); ++i) {
				const Node& method = *declaration->children[i];
				require(!isUnknownMethodName(method.text) && (method.access == Access::Public || method.access == Access::Internal));
				for (const Node* parameter : method.children[0]->children) {
					require(!parameter->has(NodeFlagOwner) && isComAbiType(parameter->children[0]->type));
				}
				require(!method.children[1] || isComAbiType(method.children[1]->type));
			}
		}
	}

	/// <summary>関数ポインタ型の引数と戻り値が、外部のコードとの間で受け渡せる型であることを調べる。</summary>
	void checkFunctionPointers() const
	{
		for (const Node* declaration : functionPointers_) {
			for (const Node* parameter : declaration->children[0]->children) {
				require(!parameter->has(NodeFlagOwner) && !isObject(parameter->children[0]->type));
			}
			if (!declaration->children[1]) continue;
			const Type result = declaration->children[1]->type;
			require(!isObject(result) && !isString(result) && !isNonNullableFunctionPointer(result));
		}
	}

	/// <summary>クラスが自分自身を継承しないことと、インタフェースの表とプロパティが、基底クラスの後ろに、宣言した順に重ならずに並び、オブジェクトに収まることを調べる。</summary>
	void checkClasses() const
	{
		for (const Node* declaration : classes_) {
			if (!declaration->children[0]) continue;
			for (const Node* type : declaration->children[0]->children) {
				require(type->type.kind == (type->integerValue == 0 ? ValueType::Class : ValueType::Interface) || type->type == ValueType::Unknown);
			}
		}
		orderClasses(classes_, [](const Node&, Node&) { require(false); });
		for (const Node* declaration : classes_) {
			// 別の DLL の基底クラスのサイズは、参照する DLL をすべて読んだ後で調べる
			const Node* const base = baseClassOf(*declaration);
			uint64_t end = base ? base->integerValue : objectHeaderSize;
			require(end <= declaration->integerValue);
			checkInheritedNames(*declaration);
			for (size_t i = 0; declaration->children[0] && i < declaration->children[0]->children.size(); ++i) {
				const uint64_t offset = declaration->children[0]->children[i]->integerValue;
				if (offset == 0) continue; // 基底クラス
				require(offset >= end && offset % objectHeaderSize == 0);
				end = offset + objectHeaderSize;
				require(end <= declaration->integerValue);
			}
			for (size_t i = 1; i < declaration->children.size(); ++i) {
				const Node& property = *declaration->children[i];
				if (property.kind != NodeKind::ReferenceProperty) continue;
				const Type& type = property.children[0]->type;
				if (property.has(NodeFlagAccessor) || property.has(NodeFlagStatic)) continue;
				require(!isObject(type) || property.has(NodeFlagOwner));
				const uint64_t size = scalarSizeOf(type);
				require(property.integerValue >= end && (size == 0 || property.integerValue % size == 0));
				// 構造体などの正確なサイズはここでは分からないので、1 バイト以上であることだけを使う
				end = property.integerValue + (std::max)(size, uint64_t{ 1 });
				require(end <= declaration->integerValue);
			}
		}
	}

	/// <summary>クラスのメンバーが、参照できる基底クラスのメンバーと、override を付けずに同じ名前になっていないことを調べる。</summary>
	static void checkInheritedNames(const Node& declaration)
	{
		const Node* base = baseClassOf(declaration);
		if (!base) return;
		std::set<std::string_view> names;
		for (size_t i = 1; i < declaration.children.size(); ++i) {
			if (declaration.children[i]->kind != NodeKind::ReferenceConstructor && !declaration.children[i]->has(NodeFlagOverride)) names.insert(declaration.children[i]->text);
		}
		for (; base; base = baseClassOf(*base)) {
			for (size_t i = 1; i < base->children.size(); ++i) {
				const Node& member = *base->children[i];
				if (member.kind == NodeKind::ReferenceConstructor || member.access == Access::Private || member.access == Access::Owner) continue;
				require(!names.contains(member.text));
			}
		}
	}

	/// <summary>型を読み、Type のノードを作る。</summary>
	/// <param name="isOwner">所有者を表す箇所の型、または継承元かどうか。その場合は、所有権の対象になる型でなければならない。</param>
	Node* readType(Reader& payload, bool isOwner = false)
	{
		const std::string_view text = payload.text();
		Node* const node = createType(text);
		// 「?」の有無だけが違う引数は、同じ引数とする
		typeTexts_.emplace(node, node->has(NodeFlagNullable) ? text.substr(0, text.size() - 1) : text);
		if (isOwner) ownerTypes_.insert(node);
		return node;
	}

	/// <summary>クラスまたはインタフェースの継承元の型を読み、Type のノードを作る。</summary>
	Node* readBaseType(Reader& payload)
	{
		Node* const node = readType(payload, true);
		require(!node->has(NodeFlagNullable) && !isString(node->type));
		return node;
	}

	/// <summary>型の、Type のノードを作る。</summary>
	/// <param name="text">型の名前。null を許す型の場合は、後ろに「?」を付ける。</param>
	Node* createType(std::string_view text)
	{
		const bool isNullable = text.ends_with('?');
		if (isNullable) text.remove_suffix(1);
		Node* const node = text.starts_with(arrayBegin) ? createArrayType(text) : createNamedType(text);
		if (isNullable) {
			node->flags |= NodeFlagNullable;
			node->type.isNullable = true;
			nullableTypes_.push_back(node);
		}
		return node;
	}

	/// <summary>配列ではない型の、Type のノードを作る。</summary>
	Node* createNamedType(std::string_view name)
	{
		const std::optional<Type> type = findType(name);
		Node* const node = create(NodeKind::Type, name);
		if (type) {
			node->type = *type;
		} else {
			unresolved_.push_back(node);
		}
		node->children = { nullptr };
		return node;
	}

	/// <summary>配列の型の、Type のノードを作る。</summary>
	/// <param name="text">「array&lt;T&gt;」または「array&lt;const T&gt;」。T がクラスまたはインタフェースの場合は「$T」。文字列型の場合は、要素が所有するときに「$T」。</param>
	Node* createArrayType(std::string_view text)
	{
		constexpr std::string_view constMark = "const ";
		require(text.ends_with('>'));
		text = text.substr(arrayBegin.size(), text.size() - arrayBegin.size() - 1);
		const bool isConst = text.starts_with(constMark);
		if (isConst) text.remove_prefix(constMark.size());
		const bool isOwner = text.starts_with('$');
		if (isOwner) text.remove_prefix(1);
		require(!text.starts_with(arrayBegin));
		Node* const element = createType(text);
		element->isConst = isConst;
		if (isOwner) element->flags |= NodeFlagOwner;
		(isOwner ? ownerTypes_ : elements_).insert(element);
		if (isOwner) ownedElements_.insert(element);
		Node* const node = create(NodeKind::Type, "array");
		node->children = { element };
		node->type = Type(ValueType::Array, *node);
		return node;
	}

	Reference& reference_;
	bool allowsUnknown_ = false; // 未知の種類のレコードと、レコードの末尾の余分なデータを読み飛ばす
	bool allowsFunctionPointer_ = false; // 関数ポインタ型のレコードを使える
	bool allowsOwnedString_ = false; // 文字列型の所有者を使える
	bool allowsAbi_ = false; // マイナーバージョンが 4 以上かどうか
	std::unordered_map<uint32_t, Package> packages_; // キーはレコードの番号
	std::set<std::string_view> packageNames_;
	std::unordered_map<std::string, Type> types_; // キーは「パッケージ名.型名」
	std::unordered_map<std::string, ExternalType> externalTypes_; // キーは types_ と同じ
	std::vector<Node*> unresolved_; // 構造体・列挙・クラス・インタフェース・関数ポインタ型を表す Type のノード
	std::vector<const Node*> structures_;
	std::vector<const Node*> classes_;
	std::vector<const Node*> interfaces_;
	std::vector<const Node*> comInterfaces_;
	std::vector<const Node*> functionPointers_;
	std::set<const Node*> ownerTypes_; // 所有権の対象になる型でなければならない箇所の、Type のノード
	std::unordered_map<const Node*, std::string_view> typeTexts_; // readType で作ったノードの、メタデータの中での書き方
	std::set<const Node*> elements_; // 「$」の無い配列の要素の型の、Type のノード
	std::set<const Node*> ownedElements_; // 「$」の付いた配列の要素の型の、Type のノード
	std::vector<const Node*> nullableTypes_; // 「?」の付いた型の、Type のノード
};

} // namespace

bool isSameLibrary(std::string_view left, std::string_view right)
{
	const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
	return std::equal(left.begin(), left.end(), right.begin(), right.end(), [&](char a, char b) { return lower(a) == lower(b); });
}

Status readMetadata(std::string_view name, std::string_view metadata, Reference& reference)
{
	try {
		MetadataReader(reference).read(name, metadata);
		return Status::Ok;
	} catch (const MetadataError& error) {
		return error.status;
	}
}

} // namespace yca
