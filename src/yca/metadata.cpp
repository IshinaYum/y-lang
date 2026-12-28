// metadata.cpp : 参照する DLL のメタデータの読み取り（形式は docs/implementation/meta-data.md）
#include "pch.h"
#include "metadata.h"

#include <unordered_map>

#include "lexer.h"
#include "types.h"

namespace yca {
namespace {

constexpr std::string_view magic = "YLANGMD1";
constexpr uint16_t supportedMajorVersion = 1;

constexpr uint16_t packageKind = 1;
constexpr uint16_t functionKind = 2;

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
		if (reader.integer<uint16_t>() != supportedMajorVersion) throw MetadataError{ Status::UnsupportedMetadata };
		allowsUnknown_ = reader.integer<uint16_t>() != 0;
		require(reader.integer<uint32_t>() == metadata.size());
		const uint32_t recordCount = reader.integer<uint32_t>();
		require(reader.integer<uint32_t>() == 0); // reserved

		for (uint32_t i = 0; i < recordCount; ++i) {
			const uint16_t kind = reader.integer<uint16_t>();
			const uint16_t flags = reader.integer<uint16_t>();
			Reader payload(reader.bytes(reader.integer<uint32_t>()));
			if (kind != packageKind && kind != functionKind) {
				require(allowsUnknown_);
				continue;
			}
			require(flags == 0);
			if (kind == packageKind) {
				readPackage(i, payload);
			} else {
				readFunction(payload);
			}
			require(payload.atEnd() || allowsUnknown_);
		}
		require(reader.atEnd());
	}

private:
	/// <summary>読み取ったパッケージ。</summary>
	struct Package {
		/// <summary>ReferencePackage のノード。</summary>
		Node* node = nullptr;
		/// <summary>読み取った関数の名前。</summary>
		std::set<std::string_view> functions;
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
		const auto package = packages_.find(payload.integer<uint32_t>());
		require(package != packages_.end());
		const std::string_view name = payload.text();
		require(isIdentifierShape(name) && package->second.functions.insert(name).second);
		const uint8_t visibility = payload.integer<uint8_t>();
		require(visibility == publicVisibility || visibility == internalVisibility);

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
			parameter->type = type->type;
			parameter->children = { type };
			parameters->children.push_back(parameter);
		}

		if (name == entrypointName) return;
		Node& packageNode = *package->second.node;
		if (visibility == internalVisibility) {
			reference_.internals[packageNode.text].emplace(name);
			return;
		}
		Node* const function = create(NodeKind::ReferenceFunction, name);
		function->access = Access::Public;
		function->children = { parameters, returnType };
		packageNode.children.push_back(function);
	}

	/// <summary>型を読み、Type のノードを作る。</summary>
	Node* readType(Reader& payload)
	{
		const std::string_view name = payload.text();
		const std::optional<ValueType> type = findType(name);
		require(type.has_value());
		Node* const node = create(NodeKind::Type, name);
		node->type = *type;
		node->children = { nullptr };
		return node;
	}

	Reference& reference_;
	bool allowsUnknown_ = false; // 未知の種類のレコードと、レコードの末尾の余分なデータを読み飛ばす
	std::unordered_map<uint32_t, Package> packages_; // キーはレコードの番号
	std::set<std::string_view> packageNames_;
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
