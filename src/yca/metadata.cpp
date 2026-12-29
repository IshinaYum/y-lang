// metadata.cpp : 参照する DLL のメタデータの読み取り（形式は docs/implementation/meta-data.md）
#include "pch.h"
#include "metadata.h"

#include <unordered_map>

#include "lexer.h"
#include "types.h"

namespace yca {
namespace {

constexpr std::string_view magic = "YLANGMD1";
// 構造体・列挙の宣言を含まないメタデータのバージョンと、含むメタデータのバージョン
constexpr uint16_t functionMajorVersion = 1;
constexpr uint16_t typeMajorVersion = 2;

constexpr uint16_t packageKind = 1;
constexpr uint16_t functionKind = 2;
constexpr uint16_t structKind = 3;
constexpr uint16_t enumKind = 4;
constexpr uint16_t externalTypeKind = 5;

constexpr uint8_t publicVisibility = 1;
constexpr uint8_t internalVisibility = 3;

// 参照する側からは見えない関数
constexpr std::string_view entrypointName = "entrypoint";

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
		const uint16_t majorVersion = reader.integer<uint16_t>();
		if (majorVersion != functionMajorVersion && majorVersion != typeMajorVersion) throw MetadataError{ Status::UnsupportedMetadata };
		const uint16_t lastKind = majorVersion == functionMajorVersion ? functionKind : externalTypeKind;
		allowsUnknown_ = reader.integer<uint16_t>() != 0;
		require(reader.integer<uint32_t>() == metadata.size());
		const uint32_t recordCount = reader.integer<uint32_t>();
		require(reader.integer<uint32_t>() == 0); // reserved

		for (uint32_t i = 0; i < recordCount; ++i) {
			const uint16_t kind = reader.integer<uint16_t>();
			const uint16_t flags = reader.integer<uint16_t>();
			Reader payload(reader.bytes(reader.integer<uint32_t>()));
			if (kind < packageKind || kind > lastKind) {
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
			default:
				readExternalType(payload);
				break;
			}
			require(payload.atEnd() || allowsUnknown_);
		}
		require(reader.atEnd());
		resolveTypes();
		checkStructures();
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

		const bool hasReturnType = payload.boolean();
		const uint16_t parameterCount = payload.integer<uint16_t>();
		Node* const returnType = hasReturnType ? readType(payload) : nullptr;
		Node* const parameters = create(NodeKind::ParameterList, {});
		std::set<std::string_view> parameterNames;
		for (uint16_t i = 0; i < parameterCount; ++i) {
			const std::string_view parameterName = payload.text();
			require(isIdentifierShape(parameterName) && parameterNames.insert(parameterName).second);
			Node* const parameter = create(NodeKind::Parameter, parameterName);
			parameter->isConst = payload.boolean();
			Node* const type = readType(payload);
			parameter->children = { type };
			parameters->children.push_back(parameter);
		}

		if (declaration.name == entrypointName) return;
		add(declaration, NodeKind::ReferenceFunction, { parameters, returnType });
	}

	/// <summary>関数・構造体・列挙に共通の、レコードの先頭の項目。</summary>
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
		const uint8_t visibility = payload.integer<uint8_t>();
		require(visibility == publicVisibility || visibility == internalVisibility);
		return { package->second.node, name, visibility == publicVisibility };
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

	/// <summary>別の DLL の型のレコードを読む。</summary>
	void readExternalType(Reader& payload)
	{
		ExternalType type;
		type.library = payload.text();
		type.package = payload.text();
		type.name = payload.text();
		require(!type.library.empty() && isQualifiedName(type.package) && isIdentifierShape(type.name));
		std::string name = type.package + "." + type.name;
		require(!types_.contains(name) && externalTypes_.emplace(std::move(name), std::move(type)).second);
	}

	/// <summary>この DLL の型を、型の名前から探せるようにする。</summary>
	void addType(const Declaration& declaration, Type type)
	{
		std::string name = declaration.package->text + "." + std::string(declaration.name);
		require(!externalTypes_.contains(name));
		types_.emplace(std::move(name), type);
	}

	/// <summary>すべてのレコードを読んだ後で、構造体と列挙を表す型を決める。</summary>
	void resolveTypes()
	{
		for (Node* node : unresolved_) {
			if (const auto type = types_.find(node->text); type != types_.end()) {
				node->type = type->second;
				continue;
			}
			const auto external = externalTypes_.find(node->text);
			require(external != externalTypes_.end());
			ExternalType& use = reference_.externalTypes.emplace_back(external->second);
			use.node = node;
			node->type = ValueType::Unknown;
		}
	}

	/// <summary>public な宣言が、internal な型を使っていないことを調べる。</summary>
	void checkExposure() const
	{
		const auto check = [](const Node* type) { require(!type || !type->type.declaration || type->type.declaration->access == Access::Public); };
		for (const Node* package : reference_.ast.root->children) {
			for (const Node* node : package->children) {
				if (node->kind == NodeKind::ReferenceFunction) {
					for (const Node* parameter : node->children[0]->children) check(parameter->children[0]);
					check(node->children[1]);
				} else if (node->kind == NodeKind::ReferenceStruct) {
					check(node->children[0]);
					for (size_t i = 1; i < node->children.size(); ++i) check(node->children[i]->children[0]);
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
		}
		orderStructures(structures_, [](const Node&, Node&) { require(false); });
		for (const Node* structure : structures_) {
			const Node* const base = baseOf(*structure);
			for (size_t i = 1; base && i < structure->children.size(); ++i) {
				require(!findField(base, structure->children[i]->text));
			}
		}
	}

	/// <summary>型を読み、Type のノードを作る。</summary>
	Node* readType(Reader& payload)
	{
		const std::string_view name = payload.text();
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

	Reference& reference_;
	bool allowsUnknown_ = false; // 未知の種類のレコードと、レコードの末尾の余分なデータを読み飛ばす
	std::unordered_map<uint32_t, Package> packages_; // キーはレコードの番号
	std::set<std::string_view> packageNames_;
	std::unordered_map<std::string, Type> types_; // キーは「パッケージ名.型名」
	std::unordered_map<std::string, ExternalType> externalTypes_; // キーは types_ と同じ
	std::vector<Node*> unresolved_; // 構造体または列挙を表す Type のノード
	std::vector<const Node*> structures_;
};

} // namespace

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
