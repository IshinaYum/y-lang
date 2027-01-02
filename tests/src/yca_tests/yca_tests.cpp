// yca_tests.cpp : yca の公開 API のテスト
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <CppUnitTest.h>

#include "yca.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yca_tests {
namespace {

/// <summary>IAnalyzer を release() で解放する削除子。</summary>
struct Releaser {
	/// <summary>解放する。</summary>
	void operator()(yca::IAnalyzer* analyzer) const noexcept
	{
		analyzer->release();
	}
};

/// <summary>Status を比べる。</summary>
void assertStatus(yca::Status expected, yca::Status actual)
{
	Assert::AreEqual(static_cast<int>(expected), static_cast<int>(actual));
}

/// <summary>整数をリトルエンディアンのバイト列にする。</summary>
template <typename Integer>
std::string little(Integer value)
{
	return std::string(reinterpret_cast<const char*>(&value), sizeof(value));
}

/// <summary>メタデータの文字列（長さと内容）を作る。</summary>
std::string metadataText(std::string_view text)
{
	return little(static_cast<uint32_t>(text.size())) + std::string(text);
}

/// <summary>メタデータのレコードを作る。</summary>
std::string metadataRecord(uint16_t kind, std::string_view payload, uint16_t flags = 0)
{
	return little(kind) + little(flags) + metadataText(payload);
}

/// <summary>パッケージのレコードを作る。</summary>
std::string packageRecord(std::string_view name)
{
	return metadataRecord(1, metadataText(name));
}

/// <summary>関数のレコードを作る。</summary>
/// <param name="package">パッケージのレコードの番号。</param>
/// <param name="visibility">1 は public、3 は internal。</param>
/// <param name="name">関数名。</param>
/// <param name="parameters">引数の型。名前は a0 から順に付け、最初の引数だけを const にする。</param>
/// <param name="returnType">戻り値の型。無い場合は空。</param>
std::string functionRecord(uint32_t package, uint8_t visibility, std::string_view name,
	const std::vector<std::string>& parameters = {}, std::string_view returnType = {})
{
	std::string payload = little(package) + metadataText(name) + little(visibility) + little(static_cast<uint8_t>(returnType.empty() ? 0 : 1))
		+ little(static_cast<uint16_t>(parameters.size()));
	if (!returnType.empty()) payload += metadataText(returnType);
	for (size_t i = 0; i < parameters.size(); ++i) {
		payload += metadataText("a" + std::to_string(i)) + little(static_cast<uint8_t>(i == 0 ? 1 : 0)) + metadataText(parameters[i]);
	}
	return metadataRecord(2, payload);
}

/// <summary>関数ポインタ型のレコードを作る。引数は functionRecord と同じ。</summary>
std::string functionPointerRecord(uint32_t package, uint8_t visibility, std::string_view name,
	const std::vector<std::string>& parameters = {}, std::string_view returnType = {})
{
	std::string record = functionRecord(package, visibility, name, parameters, returnType);
	record[0] = 9; // 種類の番号のほかは、関数のレコードと同じ
	return record;
}

/// <summary>構造体のレコードを作る。</summary>
/// <param name="package">パッケージのレコードの番号。</param>
/// <param name="visibility">1 は public、3 は internal。</param>
/// <param name="name">構造体名。</param>
/// <param name="base">継承元の型。無い場合は空。</param>
/// <param name="fields">フィールドの名前と型。</param>
std::string structRecord(uint32_t package, uint8_t visibility, std::string_view name, std::string_view base,
	const std::vector<std::pair<std::string, std::string>>& fields)
{
	std::string payload = little(package) + metadataText(name) + little(visibility) + little(static_cast<uint8_t>(base.empty() ? 0 : 1))
		+ little(static_cast<uint32_t>(fields.size()));
	if (!base.empty()) payload += metadataText(base);
	for (const auto& [field, type] : fields) {
		payload += metadataText(field) + metadataText(type);
	}
	return metadataRecord(3, payload);
}

/// <summary>列挙のレコードを作る。</summary>
std::string enumRecord(uint32_t package, uint8_t visibility, std::string_view name, const std::vector<std::pair<std::string, uint32_t>>& members)
{
	std::string payload = little(package) + metadataText(name) + little(visibility) + little(static_cast<uint32_t>(members.size()));
	for (const auto& [member, value] : members) {
		payload += metadataText(member) + little(value);
	}
	return metadataRecord(4, payload);
}

/// <summary>別の DLL の型のレコードを作る。</summary>
std::string externalRecord(std::string_view library, std::string_view package, std::string_view name)
{
	return metadataRecord(5, metadataText(library) + metadataText(package) + metadataText(name));
}

/// <summary>クラスのレコードのプロパティ。</summary>
struct PropertyItem {
	/// <summary>名前。</summary>
	std::string name;
	/// <summary>可視性の番号。</summary>
	uint8_t visibility;
	/// <summary>型。</summary>
	std::string type;
	/// <summary>1 は所有者、2 は static、4 は readonly、8 はアクセサ、16 は set がある、32 は override。</summary>
	uint8_t flags;
	/// <summary>set の可視性の番号。</summary>
	uint8_t setterVisibility;
	/// <summary>オブジェクトの先頭からの位置。</summary>
	uint32_t offset;
};

/// <summary>クラスのレコードのコンストラクタ。</summary>
struct ConstructorItem {
	/// <summary>可視性の番号。</summary>
	uint8_t visibility;
	/// <summary>引数の型。所有者の場合は、先頭に「$」を付ける。</summary>
	std::vector<std::string> parameters;
};

/// <summary>クラスのレコードのメソッドまたは関数。</summary>
struct MethodItem {
	/// <summary>名前。</summary>
	std::string name;
	/// <summary>可視性の番号。</summary>
	uint8_t visibility;
	/// <summary>1 はクラスの関数、2 は override。</summary>
	uint8_t flags;
	/// <summary>引数の型。所有者の場合は、先頭に「$」を付ける。</summary>
	std::vector<std::string> parameters;
	/// <summary>戻り値の型。所有権付きの場合は先頭に「$」を付け、無い場合は空。</summary>
	std::string returnType;
};

/// <summary>「$」で始まる場合があるクラスの型の名前を、「$」を除いて返す。</summary>
std::string withoutOwner(const std::string& type)
{
	return type.starts_with('$') ? type.substr(1) : type;
}

/// <summary>クラスまたはインタフェースのレコードの、引数の列を作る。</summary>
std::string parameterItems(const std::vector<std::string>& types)
{
	std::string result;
	for (size_t i = 0; i < types.size(); ++i) {
		result += metadataText("a" + std::to_string(i)) + little(static_cast<uint8_t>(types[i].starts_with('$') ? 2 : 0)) + metadataText(withoutOwner(types[i]));
	}
	return result;
}

/// <summary>クラスまたはインタフェースのレコードの、プロパティの列を作る。</summary>
std::string propertyItems(const std::vector<PropertyItem>& properties)
{
	std::string result = little(static_cast<uint32_t>(properties.size()));
	for (const PropertyItem& item : properties) {
		result += metadataText(item.name) + little(item.visibility) + metadataText(item.type) + little(item.flags) + little(item.setterVisibility) + little(item.offset);
	}
	return result;
}

/// <summary>クラスまたはインタフェースのレコードの、メソッドの列を作る。</summary>
std::string methodItems(const std::vector<MethodItem>& methods)
{
	std::string result = little(static_cast<uint32_t>(methods.size()));
	for (const MethodItem& item : methods) {
		result += metadataText(item.name) + little(item.visibility) + little(item.flags)
			+ little(static_cast<uint8_t>(item.returnType.empty() ? 0 : item.returnType.starts_with('$') ? 2 : 1)) + little(static_cast<uint16_t>(item.parameters.size()));
		if (!item.returnType.empty()) result += metadataText(withoutOwner(item.returnType));
		result += parameterItems(item.parameters);
	}
	return result;
}

/// <summary>クラスのレコードを作る。</summary>
/// <param name="base">継承元の型。無い場合は空。</param>
/// <param name="interfaces">新しく実装するインタフェースの型と、表へのポインタの位置。</param>
std::string classRecord(uint32_t package, uint8_t visibility, std::string_view name, uint32_t size, const std::vector<PropertyItem>& properties,
	const std::vector<ConstructorItem>& constructors, const std::vector<MethodItem>& methods, std::string_view base = {},
	const std::vector<std::pair<std::string, uint32_t>>& interfaces = {})
{
	std::string payload = little(package) + metadataText(name) + little(visibility) + little(static_cast<uint8_t>(base.empty() ? 0 : 1));
	if (!base.empty()) payload += metadataText(base);
	payload += little(size) + little(static_cast<uint32_t>(interfaces.size()));
	for (const auto& [type, offset] : interfaces) payload += metadataText(type) + little(offset);
	payload += propertyItems(properties) + little(static_cast<uint32_t>(constructors.size()));
	for (const ConstructorItem& item : constructors) {
		payload += little(item.visibility) + little(static_cast<uint16_t>(item.parameters.size())) + parameterItems(item.parameters);
	}
	return metadataRecord(6, payload + methodItems(methods));
}

/// <summary>インタフェースのレコードを作る。</summary>
/// <param name="bases">継承元の型。</param>
std::string interfaceRecord(uint32_t package, uint8_t visibility, std::string_view name, const std::vector<std::string>& bases,
	const std::vector<PropertyItem>& properties, const std::vector<MethodItem>& methods)
{
	std::string payload = little(package) + metadataText(name) + little(visibility) + little(static_cast<uint32_t>(bases.size()));
	for (const std::string& base : bases) payload += metadataText(base);
	return metadataRecord(7, payload + propertyItems(properties) + methodItems(methods));
}

/// <summary>COM インタフェースのレコードを作る。</summary>
/// <param name="iid">Windows の GUID の配置の 16 バイト。</param>
std::string comInterfaceRecord(uint32_t package, uint8_t visibility, std::string_view name, std::string_view iid, const std::vector<MethodItem>& methods)
{
	return metadataRecord(8, little(package) + metadataText(name) + little(visibility) + std::string(iid) + methodItems(methods));
}

/// <summary>レコードにヘッダーを付けて、メタデータを作る。</summary>
std::string metadataOf(const std::vector<std::string>& records, uint16_t majorVersion = 6, uint16_t minorVersion = 0)
{
	std::string body;
	for (const std::string& record : records) {
		body += record;
	}
	return "YLANGMD1" + little(majorVersion) + little(minorVersion) + little(static_cast<uint32_t>(24 + body.size()))
		+ little(static_cast<uint32_t>(records.size())) + little(uint32_t{ 0 }) + body;
}

/// <summary>参照する DLL を追加する。</summary>
yca::Status addReference(yca::IAnalyzer& analyzer, std::string_view name, std::string_view metadata)
{
	return analyzer.addReference(name.data(), static_cast<uint32_t>(name.size()), metadata.data(), static_cast<uint32_t>(metadata.size()));
}

/// <summary>ソースを解析し、結果を取り出しやすくする。</summary>
class Analysis {
public:
	/// <summary>ソースを解析する。</summary>
	/// <param name="sources">ソースの内容。</param>
	/// <param name="options">解析の指定。</param>
	/// <param name="references">参照する DLL のメタデータ。名前は 0.dll から順に付ける。</param>
	explicit Analysis(const std::vector<std::string>& sources, const yca::Options& options = {}, const std::vector<std::string>& references = {})
		: sources_(sources)
	{
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		analyzer_.reset(created);
		for (size_t i = 0; i < references.size(); ++i) {
			assertStatus(yca::Status::Ok, addReference(*analyzer_, std::to_string(i) + ".dll", references[i]));
		}
		for (const std::string& source : sources_) {
			assertStatus(yca::Status::Ok, analyzer_->addSource("test.y", 6, source.data(), static_cast<uint32_t>(source.size())));
		}
		assertStatus(yca::Status::Ok, analyzer_->analyze(&result_));
	}

	/// <summary>診断を「ソース番号:コード(行,列)」を空白で区切った形にする。</summary>
	/// <param name="maxCode">対象にするコードの最大値。</param>
	std::string errors(uint32_t maxCode = UINT32_MAX) const
	{
		const yca::Diagnostic* items = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, result_->getDiagnostics(&items, &count));
		std::string text;
		for (uint32_t i = 0; i < count; ++i) {
			if (items[i].code > maxCode) continue;
			char buffer[64];
			sprintf_s(buffer, "%s%u:%x(%u,%u)", text.empty() ? "" : " ", items[i].sourceIndex, items[i].code, items[i].line, items[i].column);
			text += buffer;
			Assert::AreNotEqual(0u, items[i].messageLength);
		}
		return text;
	}

	/// <summary>字句エラーと構文エラーだけを、errors と同じ形にする。</summary>
	std::string syntaxErrors() const
	{
		return errors(0x0002ffff);
	}

	/// <summary>最初のソースの診断を「コード@行」を空白で区切った形にする。</summary>
	std::string codes() const
	{
		const yca::Diagnostic* items = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, result_->getDiagnostics(&items, &count));
		std::string text;
		for (uint32_t i = 0; i < count; ++i) {
			char buffer[64];
			sprintf_s(buffer, "%s%x@%u", i == 0 ? "" : " ", items[i].code, items[i].line);
			text += buffer;
		}
		return text;
	}

	/// <summary>構文木の文字列を返す。</summary>
	std::string ast(uint32_t index = 0) const
	{
		const char* text = nullptr;
		uint64_t length = 0;
		assertStatus(yca::Status::Ok, result_->getAstDump(index, &text, &length));
		return std::string(text, static_cast<size_t>(length));
	}

	/// <summary>トークンの一覧を返す。</summary>
	std::vector<yca::Token> tokens(uint32_t index = 0) const
	{
		const yca::Token* items = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, result_->getTokens(index, &items, &count));
		return std::vector<yca::Token>(items, items + count);
	}

	/// <summary>最初のソースから、指定した文字列のトークンのうち occurrence 番目（0 から）を返す。</summary>
	yca::Token token(std::string_view text, size_t occurrence = 0) const
	{
		for (const yca::Token& item : tokens()) {
			if (std::string_view(sources_[0]).substr(item.offset, item.length) == text && occurrence-- == 0) return item;
		}
		Assert::Fail(L"トークンが見つからない");
	}

	/// <summary>解析結果を返す。</summary>
	const yca::IResult& result() const
	{
		return *result_;
	}

	/// <summary>解析器を返す。</summary>
	yca::IAnalyzer& analyzer() const
	{
		return *analyzer_;
	}

private:
	std::vector<std::string> sources_;
	std::unique_ptr<yca::IAnalyzer, Releaser> analyzer_;
	const yca::IResult* result_ = nullptr;
};

/// <summary>関数の本体にするソースを、パッケージ宣言と関数で囲む。本体は 2 行目の 1 列目から始まる。</summary>
std::string inFunction(std::string_view body)
{
	return "package p; public func f() {\n" + std::string(body) + "\n}";
}

/// <summary>関数の本体を解析し、字句エラーと構文エラーを比べる。</summary>
void assertBody(std::string_view expected, std::string_view body)
{
	Assert::AreEqual(std::string(expected), Analysis({ inFunction(body) }).syntaxErrors(), std::wstring(body.begin(), body.end()).c_str());
}

/// <summary>ソース全体を解析し、診断を比べる。</summary>
void assertSource(std::string_view expected, std::string_view source)
{
	Assert::AreEqual(std::string(expected), Analysis({ std::string(source) }).errors());
}

/// <summary>引数 n（int32）と k（const int32）を持つ関数の本体を解析し、診断を「コード@行」の形で比べる。本体は 2 行目から始まる。</summary>
void assertSemantic(std::string_view expected, std::string_view body)
{
	const std::string source = "package p; public func nothing() { } public func take(a: int32) { } public func f(n: int32, k: const int32) {\n"
		+ std::string(body) + "\n}";
	Assert::AreEqual(std::string(expected), Analysis({ source }).codes(), std::wstring(body.begin(), body.end()).c_str());
}

/// <summary>ソース全体を解析し、診断を「コード@行」の形で比べる。</summary>
void assertCodes(std::string_view expected, std::string_view source)
{
	Assert::AreEqual(std::string(expected), Analysis({ std::string(source) }).codes(), std::wstring(source.begin(), source.end()).c_str());
}

/// <summary>構造体と列挙を使う関数の本体を解析し、診断を「コード@行」の形で比べる。本体は 2 行目から始まる。</summary>
void assertTypes(std::string_view expected, std::string_view body)
{
	const std::string source = "package p; public enum E { A, B = 5, C } public enum F { A } public struct P { x: int32; y: int64; } "
		"public struct Q: P { p: P; e: E; s: string16; } public func takeP(p: P) { } public func makeP(): P { { x = 1 } } "
		"public func f(p: const P, q: Q) {\n" + std::string(body) + "\n}";
	Assert::AreEqual(std::string(expected), Analysis({ source }).codes(), std::wstring(body.begin(), body.end()).c_str());
}

/// <summary>INode::getText の内容を返す。</summary>
std::string textOf(const yca::INode* node)
{
	uint32_t length = 0;
	const char* const text = node->getText(&length);
	return std::string(text, length);
}

/// <summary>構文木から位置と字下げを除き、本体の文だけを 1 行にする。</summary>
std::string compactBody(std::string_view body, const yca::Options& options = {}, std::string_view errors = "")
{
	const Analysis analysis({ inFunction(body) }, options);
	Assert::AreEqual(std::string(errors), analysis.syntaxErrors());
	const std::string dump = analysis.ast();

	// 子ノードをかっこで囲んで、木の形が分かるようにする
	std::string out;
	size_t depth = 0;
	bool started = false;
	size_t blockIndent = 0;
	for (size_t begin = 0; begin < dump.size();) {
		const size_t end = dump.find('\n', begin);
		std::string line = dump.substr(begin, end - begin);
		begin = end + 1;
		const size_t indent = line.find_first_not_of(' ') / 2;
		line = line.substr(indent * 2);
		if (line != "(none)") line = line.substr(0, line.rfind(" ("));
		if (!started) {
			if (line == "Block") {
				started = true;
				blockIndent = indent + 1;
				depth = 0;
			}
			continue;
		}
		const size_t current = indent - blockIndent;
		if (!out.empty()) {
			if (current > depth) out += "[";
			for (size_t i = current; i < depth; ++i) out += "]";
			if (current <= depth) out += ", ";
		}
		depth = current;
		out += line;
	}
	out.append(depth, ']');
	return out;
}

/// <summary>式を解析し、構文木を比べる。</summary>
void assertExpression(std::string_view expected, std::string_view expression)
{
	Assert::AreEqual(std::string(expected), compactBody(expression));
}

} // namespace

/// <summary>API の使い方に関するテスト。</summary>
TEST_CLASS(ApiTests)
{
public:
	/// <summary>対応していないバージョンでは失敗すること。</summary>
	TEST_METHOD(UnsupportedVersion)
	{
		const yca::Options options;
		yca::IAnalyzer* analyzer = nullptr;
		assertStatus(yca::Status::UnsupportedVersion, ycaCreateAnalyzer(YCA_API_VERSION + 1, &options, &analyzer));
		Assert::IsNull(analyzer);
	}

	/// <summary>正しくない引数を拒否すること。</summary>
	TEST_METHOD(InvalidArguments)
	{
		yca::Options options;
		yca::IAnalyzer* analyzer = nullptr;
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, nullptr, &analyzer));
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, &options, nullptr));
		options.size = 4;
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, &options, &analyzer));
		options = {};
		options.intType = static_cast<yca::IntType>(99);
		assertStatus(yca::Status::InvalidArgument, ycaCreateAnalyzer(YCA_API_VERSION, &options, &analyzer));

		const Analysis analysis({ "package p;" });
		const yca::Token* tokens = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::InvalidArgument, analysis.result().getTokens(1, &tokens, &count));
	}

	/// <summary>解析の後は、ソースの追加と再解析ができないこと。</summary>
	TEST_METHOD(InvalidState)
	{
		const Analysis analysis({ "package p;" });
		const yca::IResult* result = nullptr;
		assertStatus(yca::Status::InvalidState, analysis.analyzer().addSource("a", 1, "", 0));
		assertStatus(yca::Status::InvalidState, analysis.analyzer().analyze(&result));
	}

	/// <summary>編集と削除の後で診断とトークンが更新されること。</summary>
	TEST_METHOD(EditableAnalyzer)
	{
		const yca::Options options;
		yca::IEditableAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateEditableAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const std::string first = "package p; public func f() { }";
		const std::string invalid = "";
		assertStatus(yca::Status::Ok, created->addSource("a", 1, first.data(), static_cast<uint32_t>(first.size())));
		assertStatus(yca::Status::Ok, created->addSource("b", 1, invalid.data(), 0));
		const yca::IResult* result = nullptr;
		assertStatus(yca::Status::Ok, created->reanalyze(&result));
		const yca::Diagnostic* diagnostics = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, result->getDiagnostics(&diagnostics, &count));
		Assert::AreEqual(uint32_t{ 1 }, count);
		const std::string fixed = "package p;";
		assertStatus(yca::Status::Ok, created->updateSource(1, fixed.data(), static_cast<uint32_t>(fixed.size())));
		assertStatus(yca::Status::Ok, created->reanalyze(&result));
		assertStatus(yca::Status::Ok, result->getDiagnostics(&diagnostics, &count));
		Assert::AreEqual(uint32_t{ 0 }, count);
		const yca::Token* tokens = nullptr;
		assertStatus(yca::Status::Ok, result->getTokens(1, &tokens, &count));
		Assert::IsTrue(count > 0);
		assertStatus(yca::Status::Ok, created->removeSource(0));
		assertStatus(yca::Status::Ok, created->reanalyze(&result));
		assertStatus(yca::Status::Ok, result->getTokens(0, &tokens, &count));
		Assert::IsTrue(count > 0);
		assertStatus(yca::Status::InvalidArgument, result->getTokens(1, &tokens, &count));
		assertStatus(yca::Status::Ok, created->appendSource("c", 1, invalid.data(), 0));
		assertStatus(yca::Status::Ok, created->reanalyze(&result));
		assertStatus(yca::Status::Ok, result->getDiagnostics(&diagnostics, &count));
		Assert::AreEqual(uint32_t{ 1 }, count);
		Assert::AreEqual(uint32_t{ 1 }, diagnostics[0].sourceIndex);
	}

	/// <summary>ソースが 0 件でも成功すること。</summary>
	TEST_METHOD(NoSources)
	{
		Assert::AreEqual(std::string(), Analysis(std::vector<std::string>{}).errors());
	}

	/// <summary>空のソースは、パッケージ宣言がないエラーになること。</summary>
	TEST_METHOD(EmptySource)
	{
		const Analysis analysis({ "" });
		Assert::AreEqual(std::string("0:20008(1,1)"), analysis.errors());
		Assert::AreEqual(size_t{ 0 }, analysis.tokens().size());
	}

	/// <summary>完了した段階。</summary>
	TEST_METHOD(CompletedStage)
	{
		Assert::IsTrue(Analysis({ "package p;" }).result().getCompletedStage() == yca::AnalysisStage::Semantic);
		Assert::IsTrue(Analysis({ "package p;", "" }).result().getCompletedStage() == yca::AnalysisStage::Syntax);
	}

	/// <summary>入れ子が深すぎる場合に、異常終了せずに失敗を返すこと。</summary>
	TEST_METHOD(DeepNesting)
	{
		std::string mixed;
		for (int i = 0; i < 5000; ++i) mixed += "1||1^^1&&1|1^1&1==1<1<<1+1*(";
		std::string elseIf;
		for (int i = 0; i < 5000; ++i) elseIf += "if (a) { } else ";
		std::string blocks;
		for (int i = 0; i < 5000; ++i) blocks += "loop {";
		std::string calls = "a";
		for (int i = 0; i < 5000; ++i) calls += "()";
		std::string types = "var a: ";
		for (int i = 0; i < 5000; ++i) types += "array<";
		for (const std::string& body : { std::string(5000, '('), std::string(5000, '-') + "1", mixed, elseIf, blocks, calls, types,
			"var a = " + elseIf }) {
			const std::string source = inFunction(body);
			const yca::Options options;
			yca::IAnalyzer* created = nullptr;
			assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
			const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
			assertStatus(yca::Status::Ok, analyzer->addSource("a", 1, source.data(), static_cast<uint32_t>(source.size())));
			const yca::IResult* result = nullptr;
			assertStatus(yca::Status::NestingTooDeep, analyzer->analyze(&result));
			Assert::IsNull(result);
		}
	}

	/// <summary>実用的な深さの入れ子は解析できること。</summary>
	TEST_METHOD(PracticalNesting)
	{
		std::string elseIf;
		for (int i = 0; i < 200; ++i) elseIf += "if (a) { } else ";
		assertBody("", elseIf + "{ }");
		assertBody("", std::string(100, '(') + "a" + std::string(100, ')'));
	}

	/// <summary>長い式は、入れ子の深さの制限を受けないこと。</summary>
	TEST_METHOD(LongExpression)
	{
		std::string body = "var a = 1; a";
		for (int i = 0; i < 5000; ++i) body += " + a";
		body += ";";
		const Analysis analysis({ inFunction(body) });
		Assert::AreEqual(std::string(), analysis.errors());
		Assert::IsFalse(analysis.ast().empty());
	}
};

/// <summary>文字コードと字句解析のテスト。</summary>
TEST_CLASS(LexerTests)
{
public:
	/// <summary>UTF-8 として正しくないソースは最初の 1 件だけを報告し、他のソースは解析すること。</summary>
	TEST_METHOD(InvalidUtf8)
	{
		const Analysis analysis({ "package p;\n// あ\xFF\xFF", "using a;" });
		Assert::AreEqual(std::string("0:1000c(2,5) 1:20008(1,1)"), analysis.errors());
		Assert::AreEqual(size_t{ 0 }, analysis.tokens(0).size());
		Assert::AreEqual(std::string(), analysis.ast(0));
		Assert::AreEqual(size_t{ 3 }, analysis.tokens(1).size());

		// 途中で切れた列、冗長な表現、サロゲート、U+10FFFF を超える値
		for (const char* bytes : { "\xE3\x81", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF0\x80\x80\x80", "\x80" }) {
			assertSource("0:1000c(1,1)", bytes);
		}
	}

	/// <summary>BOM は列に数えず、トークンの位置には含めること。</summary>
	TEST_METHOD(Bom)
	{
		const Analysis analysis({ "\xEF\xBB\xBFpackage p; #" });
		Assert::AreEqual(std::string("0:10001(1,12)"), analysis.errors());
		Assert::AreEqual(3u, analysis.tokens()[0].offset);
	}

	/// <summary>列はコードポイント数、トークンの位置はバイト数であること。</summary>
	TEST_METHOD(ColumnsAndOffsets)
	{
		const Analysis analysis({ "package p; /* あ\r\n😀 */ #" });
		Assert::AreEqual(std::string("0:10001(2,6)"), analysis.errors());
		const auto tokens = analysis.tokens();
		Assert::AreEqual(size_t{ 5 }, tokens.size());
		Assert::IsTrue(tokens[3].kind == yca::TokenKind::Comment);
		Assert::AreEqual(11u, tokens[3].offset);
		Assert::AreEqual(15u, tokens[3].length);
		Assert::IsTrue(tokens[4].kind == yca::TokenKind::Unknown);
		Assert::AreEqual(27u, tokens[4].offset);
	}

	/// <summary>コメントと、使えない文字のエラー。</summary>
	TEST_METHOD(CommentsAndInvalidCharacters)
	{
		assertSource("", "// a\npackage p; /* b * / */ // c");
		assertSource("0:10002(1,12)", "package p; /* b");
		assertBody("0:10001(2,5)", "var あい = 1;");
		assertBody("0:10001(2,3)", "a # b;");
	}

	/// <summary>数値リテラル。</summary>
	TEST_METHOD(Numbers)
	{
		assertBody("", "a = 300; a = 300i64; a = 255u8; a = 123.; a = 1.25e-4; a = 3.14f32; a = 1e10; a = 300f32; a = 1.5e+3f64;");
		assertBody("", "a = 0xffu8; a = 0b101010i16;");
		assertBody("0:10003(2,1)", "1.25E-4;");
		assertBody("0:10003(2,1)", "300I64;");
		assertBody("0:10003(2,1)", "1.5u8;");
		assertBody("0:10003(2,1)", "300i64x;");
		assertBody("0:10003(2,1)", "0Xff;");
		assertBody("0:10003(2,1)", "0B101;");
		assertBody("0:10003(2,1)", "0xAB;");
		assertBody("0:10003(2,1)", "0b102;");
		assertBody("0:10003(2,1)", "0x;");
		assertBody("0:10003(2,1)", "0b;");
		assertBody("0:10003(2,1)", "1east;");
		assertBody("0:10004(2,1)", "1.0e+;");
		assertBody("0:10004(2,1)", "1e;");
		assertBody("0:20002(2,14)", "var g = 1000 i64;");
		assertBody("0:2000f(2,9)", "var h = .5;");
		assertExpression("Member ToString[Integer 123]", "123.ToString");
		assertExpression("Float 123.", "123.");
	}

	/// <summary>文字列リテラルの内容。</summary>
	TEST_METHOD(StringValues)
	{
		assertExpression("String \"say \\\"hi\\\"\\n\"", R"("say \"hi\"\n")");
		assertExpression("String \"abcdef\"", "\"abc\"\n\t\"def\"");
		assertExpression("String \"abcdef\" u8", R"("abc"u8 "def"u8)");
		assertExpression("String \"あ😀A\"", R"("\u3042\u{1F600}\u{00000041}")");
		assertExpression("String \"'\\\\\\u{00}\\r\\t\"", R"("\'\\\0\r\t")");
		assertExpression("String \"line1\\nline2\"", "\"line1\\\r\nline2\"");

		yca::Options options;
		options.stringNewline = yca::StringNewline::CrLf;
		Assert::AreEqual(std::string("String \"a\\r\\nb\\n\""), compactBody("\"a\\\nb\\n\"", options));
	}

	/// <summary>文字列リテラルのエラー。</summary>
	TEST_METHOD(StringErrors)
	{
		assertBody("0:10005(2,6)", "\"abc\"U8;");
		assertBody("0:10006(2,2)", R"("\x41";)");
		assertBody("0:10007(2,2)", R"("\u304";)");
		assertBody("0:10008(2,2)", R"("\u{}";)");
		assertBody("0:10008(2,2)", R"("\u{000000041}";)");
		assertBody("0:10009(2,2)", R"("\uD83D";)");
		assertBody("0:10009(2,2)", R"("\u{D83D}";)");
		assertBody("0:1000a(2,2)", R"("\u{110000}";)");
		assertBody("0:1000b(2,5)", "foo(\"abc);\nbar();");
		assertBody("0:1000b(2,1)", "\"abc\\");
		assertBody("0:1000b(2,5) 0:1000b(3,4)", "a = \"abc\ndef\";");
		assertBody("0:20010(2,9)", R"("abc"u8 "def"u16;)");
		assertBody("0:20010(2,7)", R"("abc" "def"u16;)");
		// 間にコメントがある場合は連結しない
		assertBody("0:20002(2,13)", R"("abc" /* */ "def";)");
	}

	/// <summary>文字リテラルの値とエラー。</summary>
	TEST_METHOD(CharacterLiterals)
	{
		for (const char* valid : { "'a';", "'\"';", "'\\'';", "'\\\\'u8;", "'\\u{1F600}'u32;", "'あ';", "'😀'u32;", "'\\0'u16;", "' ';" }) assertBody("", valid);
		assertBody("0:1000d(2,5)", "a = '';");
		assertBody("0:1000d(2,1)", "'ab';");
		// 結合文字は、画面では 1 文字に見えても 2 つの文字
		assertBody("0:1000d(2,1)", "'e\u0301';");
		assertBody("0:1000e(2,5)", "foo('a);\nbar();");
		assertBody("0:1000e(2,1)", "'");
		// 行継続は使えない
		assertBody("0:1000e(2,1)", std::string_view("'\\\n").substr(0, 3));
		assertBody("0:10005(2,4)", "'a'U8;");
		assertBody("0:10006(2,2)", "'\\x';");
		assertBody("0:10009(2,2)", "'\\uD83D';");
		// 隣り合うリテラルは連結しない
		assertBody("0:20002(2,5)", "'a' 'b';");
		const Analysis analysis({ "package p; public func f() { 'a'u8; 'b }" });
		Assert::IsTrue(analysis.token("'a'u8").kind == yca::TokenKind::String);
	}

	/// <summary>トークンの種類と修飾。</summary>
	TEST_METHOD(TokenKinds)
	{
		const Analysis analysis({
			"package a.b; using c;\n"
			"public func foo(x: const int32, y: T) { const v = x + 1; var w = \"s\"; }" });
		Assert::AreEqual(std::string(), analysis.syntaxErrors());

		const auto check = [&](std::string_view text, yca::TokenKind kind, uint32_t modifiers, size_t occurrence = 0) {
			const yca::Token token = analysis.token(text, occurrence);
			Assert::AreEqual(static_cast<uint32_t>(kind), static_cast<uint32_t>(token.kind), std::wstring(text.begin(), text.end()).c_str());
			Assert::AreEqual(modifiers, token.modifiers);
		};
		check("package", yca::TokenKind::Keyword, 0);
		check("b", yca::TokenKind::Package, yca::TokenModifierDeclaration);
		check("c", yca::TokenKind::Package, 0);
		check("foo", yca::TokenKind::Function, yca::TokenModifierDeclaration);
		check("x", yca::TokenKind::Parameter, yca::TokenModifierDeclaration | yca::TokenModifierReadonly);
		check("y", yca::TokenKind::Parameter, yca::TokenModifierDeclaration);
		check("int32", yca::TokenKind::PrimitiveType, 0);
		check("T", yca::TokenKind::Identifier, 0);
		check("v", yca::TokenKind::Variable, yca::TokenModifierDeclaration | yca::TokenModifierReadonly);
		check("w", yca::TokenKind::Variable, yca::TokenModifierDeclaration);
		check("x", yca::TokenKind::Parameter, yca::TokenModifierReadonly, 1);
		check("1", yca::TokenKind::Number, 0);
		check("\"s\"", yca::TokenKind::String, 0);
		check("+", yca::TokenKind::Operator, 0);
		check("{", yca::TokenKind::Punctuation, 0);

		const auto tokens = analysis.tokens();
		for (size_t i = 1; i < tokens.size(); ++i) {
			Assert::IsTrue(tokens[i - 1].offset + tokens[i - 1].length <= tokens[i].offset);
		}
	}

	/// <summary>エラーがあってもトークンを取得でき、エラーの部分は Unknown になること。</summary>
	TEST_METHOD(TokensWithErrors)
	{
		const Analysis analysis({ "package p; public func f( { # \"a" });
		Assert::IsTrue(analysis.token("#").kind == yca::TokenKind::Unknown);
		Assert::IsTrue(analysis.token("\"a").kind == yca::TokenKind::Unknown);
		Assert::IsTrue(analysis.token("f").kind == yca::TokenKind::Function);
	}
};

/// <summary>構文解析のテスト。</summary>
TEST_CLASS(ParserTests)
{
public:
	/// <summary>優先順位と結合性。</summary>
	TEST_METHOD(Precedence)
	{
		assertExpression("Binary ||[Name a, Binary &&[Name b, Binary ==[Name c, Binary +[Name d, Binary *[Name e, Name f]]]]]",
			"a || b && c == d + e * f");
		assertExpression("Assignment =[Name a, Assignment +=[Name b, Integer 1]]", "a = b += 1");
		assertExpression("Prefix -[Postfix ++[Index[Call[Member y[Name x], Integer 1], Integer 0]]]", "-x.y(1)[0]++");
		Assert::AreEqual(std::string("Move[Member p[Name o]]"), compactBody("$o.p"));
		assertExpression("Binary -[Binary -[Name a, Name b], Name c]", "a - b - c");
		assertExpression("Binary +[Name a, Binary *[Binary %[Binary /[Name b, Name c], Name d], Name e]]", "a + b / c % d * e");
		assertExpression("Assignment %=[Name a, Assignment <<=[Name b, Assignment >>=[Name c, Binary >>[Name d, Name e]]]]", "a %= b <<= c >>= d >> e");
		assertExpression("Binary ||[Name a, Binary ^^[Name b, Binary &&[Name c, Binary |[Name d, Binary ^[Name e, Binary &[Name f, "
			"Binary !=[Name g, Binary <[Name h, Binary <<[Name i, Name j]]]]]]]]]",
			"a || b ^^ c && d | e ^ f & g != h < i << j");
		assertExpression("Binary *[Parenthesized[Binary +[Name a, Name b]], Name c]", "(a + b) * c");
		assertExpression("Prefix -[Integer 128i8]", "-128i8");
		assertExpression("Binary ||[NullTest is null[Name a], Binary &&[NullTest is not null[Binary +[Name b, Name c]], Name d]]", "a is null || b + c is not null && d");
		assertExpression("Binary ==[NullTest is null[Prefix ![Name a]], NullTest is null[Binary <[Name b, NullLiteral]]]", "!a is null == b < null is null");
	}

	/// <summary>cast と型引数。</summary>
	TEST_METHOD(CastAndTypes)
	{
		assertExpression("Cast[Type handle[(none)], Integer 0]", "cast<handle>(0)");
		assertExpression("Variable a[Type array[Type array[Type int[(none)]]], Integer 1]", "var a: array<array<int>>= 1;");
		assertBody("0:20004(2,6)", "cast<1>(a);");
		assertExpression("Variable a[Type array?[Type array[Type $ b?[(none)]]], Integer 1]", "var a: array<$b?>[]?= 1;");
	}

	/// <summary>配列の型、リテラル、添え字。</summary>
	TEST_METHOD(ArraySyntax)
	{
		assertExpression("Variable $ a[Type array[Type int8[(none)]], ArrayLiteral[Integer 1, Binary +[Name b, Integer 2]]]", "var $a: int8[] = [1, b + 2];");
		assertExpression("Variable a[Type array[Type int8[(none)]], Name b]", "var a: array<int8> = b;");
		assertExpression("Variable a[Type array[Type array[Type int8[(none)]]], Name b]", "var a: int8[][] = b;");
		assertExpression("Member length[Index[Member b[Name a], Member c[Index[Name d, Integer 0]]]]", "a.b[d[0].c].length");
		// 文の先頭の [ はリテラル、式の直後の [ は、改行の後でも添え字
		assertExpression("ArrayLiteral[ArrayLiteral[Integer 1], StructInitializer[FieldInitializer x[Integer 2]]]", "[[1], { x = 2 }]");
		assertExpression("Index[Name a, Integer 1]", "a\n[1]");
		assertExpression("Variable $ a[Type array[Type int8[(none)]], ArrayLiteral]", "var $a: int8[] = [];");
		assertExpression("Member handle[Member b[Name a]]", "a.b.handle");
		assertExpression("Move[Index[Name a, Integer 0]]", "$a[0]");
		for (const char* body : { "a = [,];", "a = [;", "a = [1,];", "a = [1;", "a[];", "a[1;", "a[1, 2];", "var b: int8[1];", "var b: int8[;", "var b: array;", "var b: array<>;",
			"var b: array<const>;", "var b: array<$const int8>;", "var b: handle<const int8>;", "var b: const int8[];" }) {
			Assert::IsFalse(Analysis({ inFunction(body) }).syntaxErrors().empty(), std::wstring(body, body + strlen(body)).c_str());
		}
	}

	/// <summary>所有者の交換。優先順位は代入と同じで、右結合。</summary>
	TEST_METHOD(SwapSyntax)
	{
		assertExpression("Swap[Index[Name a, Integer 2], Name b]", "a[2] $$ b");
		assertExpression("Swap[Member x[Name a], Swap[Name b, Name c]]", "a.x $$ b $$c");
		assertExpression("Assignment =[Name a, Swap[Name b, Name c]]", "a = b$$c");
		assertExpression("Swap[Binary ||[Name a, Name b], Assignment =[Name c, Name d]]", "a || b $$ c = d");
		assertExpression("IfStatement[Name c, ExpressionStatement[Swap[Name a, Name b]], (none)]", "if (c) a $$ b;");
		for (const char* body : { "a $$;", "$$ a;", "$$a;", "a $ $ b;", "var $$a: C = b;" }) {
			Assert::IsFalse(Analysis({ inFunction(body) }).syntaxErrors().empty(), std::wstring(body, body + strlen(body)).c_str());
		}
	}

	/// <summary>if 式の値の範囲。</summary>
	TEST_METHOD(IfExpression)
	{
		assertExpression("Variable x[(none), IfExpression[Name c, Name a, Binary +[Name b, Integer 1]]]", "var x = if (c) a else b + 1;");
		assertExpression("Variable x[(none), Binary +[Parenthesized[IfExpression[Name c, Name a, Name b]], Integer 1]]",
			"var x = (if (c) a else b) + 1;");
		assertExpression("Variable x[(none), IfExpression[Name c, Block[Integer 1], IfExpression[Name d, Block[Integer 2], Block[Integer 3]]]]",
			"var x = if (c) { 1 } else if (d) { 2 } else { 3 };");
	}

	/// <summary>if 文の本体の省略と、else の対応。</summary>
	TEST_METHOD(IfStatement)
	{
		assertExpression("IfStatement[Name c, Name a, Name b]", "if (c) a else b");
		assertExpression("IfStatement[Name c, Name a, ExpressionStatement[Name b]]", "if (c) a else b;");
		assertExpression("IfStatement[Name c, IfStatement[Name d, ExpressionStatement[Name a], ExpressionStatement[Name b]], (none)]",
			"if (c) if (d) a; else b;");
		assertExpression("IfStatement[Name c, Break, Return[Integer 1]]", "if (c) break; else return 1;");
	}

	/// <summary>繰り返し。</summary>
	TEST_METHOD(Loops)
	{
		assertExpression("While[Name c, Block], While[Name c, Block]", "while (c) {} loop while (c) {}");
		assertExpression("Loop[Block[Break], (none)], Loop[Block, Name c]", "loop { break; } loop {} while (c);");
		assertExpression("For[Variable i[(none), Integer 0], Name c, Prefix ++[Name i], Block[Continue]]", "for (var i = 0; c; ++i) { continue; }");
		assertExpression("For[(none), (none), (none), Block]", "for (;;) {}");
		assertBody("0:20011(2,11)", "while (c) a;");
		assertBody("0:20011(2,6)", "loop a;");
		assertBody("0:20011(2,10)", "for (;;) a;");
	}

	/// <summary>宣言の構文木。</summary>
	TEST_METHOD(Declarations)
	{
		const Analysis analysis({
			"package a.b;\n"
			"using c;\n"
			"import \"x.dll\" { public func g(h: handle): int32 as \"G\"; internal func i(); }\n"
			"internal func f(a: const int32): int32 { a }" });
		Assert::AreEqual(std::string(), analysis.errors());
		Assert::AreEqual(std::string(
			"CompilationUnit (1,1)\n"
			"  Package a.b (1,1)\n"
			"  Using c (2,1)\n"
			"  Import \"x.dll\" (3,1)\n"
			"    ExternFunction public g as \"G\" (3,18)\n"
			"      ParameterList (3,31)\n"
			"        Parameter h (3,32) : handle\n"
			"          Type handle (3,35) : handle\n"
			"            (none)\n"
			"      Type int32 (3,44) : int32\n"
			"        (none)\n"
			"    ExternFunction internal i (3,58)\n"
			"      ParameterList (3,73)\n"
			"      (none)\n"
			"  Function internal f (4,1)\n"
			"    ParameterList (4,16)\n"
			"      Parameter const a (4,17) : int32\n"
			"        Type int32 (4,26) : int32\n"
			"          (none)\n"
			"    Type int32 (4,34) : int32\n"
			"      (none)\n"
			"    Block (4,40)\n"
			"      Name a (4,42) : int32\n"), analysis.ast());
	}

	/// <summary>ファイルの直下の誤り。</summary>
	TEST_METHOD(DeclarationErrors)
	{
		assertSource("0:20008(1,1)", "public func f() {}");
		assertSource("0:20009(1,12)", "package p; package q;");
		assertSource("0:2000a(1,10)", "using a; package p;");
		assertSource("0:2000b(1,31)", "package p; public func f() {} using a;");
		assertSource("0:20007(1,14)", "package a.my.package;");
		assertSource("0:2000c(1,12)", "package p; func f() {}");
		assertSource("0:2000d(1,12)", "package p; private func f() {}");
		assertSource("0:20006(1,24)", "package p; public func if() {}");
		assertSource("0:20003(1,24)", "package p; public func () {}");
		assertSource("0:20004(1,29)", "package p; public func f(a: ) {}");
		assertSource("0:20001(1,27)", "package p; public func f(a int32) {}");
		assertSource("0:20001(1,11)", "package pp\npublic func f() {}");
		assertSource("0:20002(2,1)", "package p;\n} public func f() {}");
		assertSource("0:20001(1,31)", "package p; public func f() { a");
	}

	/// <summary>まだ対応していない構文は、1 件だけ報告して後ろの解析を続けること。</summary>
	TEST_METHOD(UnsupportedSyntax)
	{
		assertSource("0:20002(1,19) 0:2000c(1,60)", "package p; public abstract class C { method x(): int32; }  func f() {}");
		assertBody("0:20002(2,1) 0:20005(3,5)", "switch (a) { case 1: b; }\na = ;");

		assertBody("0:20002(2,3)", "a is b;");
	}

	/// <summary>文の誤りと、その後ろの解析の継続。</summary>
	TEST_METHOD(StatementErrors)
	{
		assertBody("0:2000e(2,6)", "var a;");
		assertBody("0:20006(2,5)", "var if = 1;");
		assertBody("0:20001(2,6)", "a = 1\nb = 2;");
		assertBody("0:20005(2,5)", "a = ;");
		assertBody("0:20005(2,5) 0:20005(3,5)", "a = ;\nb = ;");
		assertBody("0:20001(2,6)", "foo(1;\nb = 2;");
		assertBody("0:20005(2,14) 0:20005(3,5)", "for (var i = ; i < 3; ++i) {\nb = ;\n}");
		assertBody("0:20005(2,5) 0:20005(2,13)", "if () { a = ; }");
	}

	/// <summary>'}' が無い関数の後ろでも、次の関数を解析すること。</summary>
	TEST_METHOD(MissingBrace)
	{
		const Analysis analysis({ "package p; public func f() { loop {\npublic func g() { }" });
		Assert::AreEqual(std::string("0:20001(1,36)"), analysis.errors());
		Assert::IsTrue(analysis.ast().find("Function public g") != std::string::npos);
	}
};

/// <summary>意味解析のテスト。</summary>
TEST_CLASS(SemanticTests)
{
public:
	/// <summary>entrypoint の数と宣言。</summary>
	TEST_METHOD(Entrypoint)
	{
		yca::Options options;
		Assert::AreEqual(std::string(), Analysis({ "package p;" }, options).errors());
		options.requireEntrypoint = 1;
		Assert::AreEqual(std::string("0:30002(1,1)"), Analysis({ "package p;" }, options).errors());
		Assert::AreEqual(std::string(), Analysis({ "package p;", "package q; public func entrypoint(): int { 0 }" }, options).errors());
		options.intType = yca::IntType::Int64;
		Assert::AreEqual(std::string("0:30004(1,38)"), Analysis({ "package p; public func entrypoint(): int { 0 }" }, options).errors());

		// サイズに requireEntrypoint を含まない構造体では、既定値を使う
		options = {};
		options.requireEntrypoint = 1;
		options.size = offsetof(yca::Options, requireEntrypoint);
		Assert::AreEqual(std::string(), Analysis({ "package p;" }, options).errors());

		const std::string entrypoint = "public func entrypoint(): int32 { 0 }";
		Assert::AreEqual(std::string("1:30001(1,24)"), Analysis({ "package p; " + entrypoint, "package q; " + entrypoint }).errors());
		assertSource("0:30001(1,61)", "package p; " + entrypoint + entrypoint);
		assertSource("0:30004(1,24) 0:30003(1,35)", "package p; public func entrypoint(a: int32) { }");
	}

	/// <summary>複数のソースにまたがる定義の重複と参照。</summary>
	TEST_METHOD(Packages)
	{
		const std::string a = "package a.b; public func f() { g(); } internal func g() { }";
		Assert::AreEqual(std::string("1:30005(1,26)"), Analysis({ a, "package a.b; public func f() { }" }).errors());
		// 後ろのソースの定義も参照できる
		Assert::AreEqual(std::string(), Analysis({ "package a.b; public func h() { f(); }", a }).errors());
		// 他のパッケージの定義は、using するか完全修飾名で書く
		Assert::AreEqual(std::string("1:30007(1,30)"), Analysis({ a, "package c; public func h() { f(); }" }).errors());
		Assert::AreEqual(std::string(), Analysis({ a, "package c; using a.b; public func h() { f(); }" }).errors());
		Assert::AreEqual(std::string(), Analysis({ a, "package c; public func h() { a.b.f(); }" }).errors());
		Assert::AreEqual(std::string("1:30008(3,1)"), Analysis({ a,
			"package c; using a.b; using a.b; public func f() { }\npublic func h() {\nf(); a.b.f(); c.f(); }" }).errors());
		// 存在しないパッケージの using はエラーにしない（扱いは未確定）
		assertSource("", "package p; using none;");
		assertSource("0:30005(1,54)", "package p; import \"x\" { public func f(); public func f(); }");
	}

	/// <summary>文字列は、外部関数の引数には使えるが、戻り値の型には使えないこと。</summary>
	TEST_METHOD(ExternStrings)
	{
		for (const char* type : { "string", "string8", "string16", "string32" }) {
			assertSource("0:3002d(2,18)", std::string("package p; import \"x.dll\" {\npublic func f(): ") + type + "; }");
			assertSource("", std::string("package p; import \"x.dll\" { public func f(a: ") + type + "): handle; }");
			assertSource("", std::string("package p; public func f(a: ") + type + "): " + type + " { a }");
		}
	}

	/// <summary>型の名前とエイリアス。</summary>
	TEST_METHOD(Types)
	{
		assertSemantic("30006@2 30006@3", "var a: T = 1;\nvar b: int32<int32> = 1;");
		assertSource("0:30006(1,29) 0:30006(1,33)", "package p; public func f(a: T): U { a }");

		yca::Options options;
		options.intType = yca::IntType::Int64;
		options.charType = yca::CharType::Char8;
		options.stringType = yca::StringType::String32;
		// commandline.md の --int-type の例
		Assert::AreEqual(std::string("0:3000c(5,16)"), Analysis({ inFunction(
			"var a: int = 1; var b = 1; a = b;\nvar c: uint = 1u32;\nvar x: uint64 = c;\nvar d: int32 = 1;\nvar e: int32 = 1i32;\n"
			"var s: string = \"a\"; var t: string32 = s; var u: char8 = cast<char>(1);") }, options).errors());
	}

	/// <summary>リテラルの型と範囲。</summary>
	TEST_METHOD(Literals)
	{
		assertSemantic("", "var a: int32 = 2147483647; a = -2147483648; var b: int8 = -128i8; var c: uint64 = 18446744073709551615u64; var d = -0u8;");
		assertSemantic("", "var value: uint32 = 0x10cf0000u32;");
		assertSemantic("", "var a: float = 3.14f32; var b: double = 1e308; var c: double = 123.; var d = 1e-400; var e = 300f32;");
		assertSemantic("", "var a: string16 = \"a\"; var b: string8 = \"a\"u8; var c: string32 = \"a\"u32; var d: bool = true;");
		for (const char* literal : { "2147483648", "-2147483649", "256u8", "128i8", "-129i8", "-1u8", "18446744073709551616u64", "99999999999999999999" }) {
			assertSemantic("3000a@2", std::string("var a = ") + literal + ";");
		}
		assertSemantic("3000b@2 3000b@3", "var a = 1e39f32;\nvar b = 1e309;");
	}

	/// <summary>暗黙変換の表のすべての組み合わせ。</summary>
	TEST_METHOD(ImplicitConversions)
	{
		const std::vector<std::string> types = { "int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float", "double",
			"bool", "char8", "char16", "char32", "string8", "string16", "string32", "handle" };
		const std::vector<std::pair<std::string, std::string>> table = {
			{ "int64", " int8 int16 int32 uint8 uint16 uint32 " },
			{ "int32", " int8 int16 uint8 uint16 " },
			{ "int16", " int8 uint8 " },
			{ "uint64", " uint8 uint16 uint32 " },
			{ "uint32", " uint8 uint16 " },
			{ "uint16", " uint8 " },
			{ "double", " int8 int16 int32 uint8 uint16 uint32 float " },
			{ "float", " int8 int16 uint8 uint16 " },
		};
		for (const std::string& to : types) {
			for (const std::string& from : types) {
				bool expected = from == to;
				for (const auto& [target, sources] : table) {
					if (target == to && sources.find(" " + from + " ") != std::string::npos) expected = true;
				}
				const std::string source = "package p; public func f(a: " + from + ") { var b: " + to + " = a; }";
				Assert::AreEqual(expected, Analysis({ source }).errors().empty(), std::wstring(source.begin(), source.end()).c_str());
			}
		}
	}

	/// <summary>代入・引数・戻り値の型。</summary>
	TEST_METHOD(ConversionErrors)
	{
		assertSemantic("3000c@2 3000c@3", "var b: int32 = 1i64;\nvar c: bool = 1;");
		assertSemantic("3000d@3 3000f@4 3000f@5", "take(1i16);\ntake(1.5);\ntake();\ntake(1, 2);");
		assertSource("", "package p; public func f(): int64 { 1 }");
		assertSource("0:3000e(1,37)", "package p; public func f(): int32 { 1.5 }");
		// syntax.md の returnSample3 と returnSample4
		assertSource("0:3000e(3,20) 0:30011(4,13)",
			"package p; public func f(a: int32): int64 {\nif (a < 0) return 0;\nif (a == 0) return 1.5;\nif (a == 1) return;\n1 }");
		assertSemantic("30025@2 30012@3", "if (n < 0) return 0;\nreturn nothing();");
		assertSemantic("30025@2", "n + 1");
		assertSemantic("", "nothing()");
	}

	/// <summary>cast の表。</summary>
	TEST_METHOD(Casts)
	{
		assertSemantic("", "var a: handle = cast<handle>(-1); var b: uint8 = cast<uint8>(258); var c: int32 = cast<int32>(2.9);"
			"var d: char16 = cast<char16>(65); var e: int32 = cast<int32>(d); var f: char8 = cast<char8>(d); var g: int8 = cast<int8>(a);"
			"var h: float = cast<float>(1.1); var i: bool = cast<bool>(true); var j: string16 = cast<string>(\"a\");");
		for (const char* expression : { "cast<int32>(\"123\")", "cast<int32>(true)", "cast<bool>(1)", "cast<string16>(\"a\"u8)", "cast<char8>(1.0)",
			"cast<handle>(1.0)", "cast<double>(cast<handle>(0))", "cast<float>(cast<char8>(0))", "cast<handle>(cast<char8>(0))" }) {
			assertSemantic("30028@2", std::string(expression) + ";");
		}
	}

	/// <summary>名前の検索と、値にならない名前。</summary>
	TEST_METHOD(Names)
	{
		assertSemantic("30007@2 30007@3 30007@4 30007@5", "none;\nnone();\nnone.x();\nn.x;");
		assertSemantic("30010@2 30010@3 30012@4 30007@5", "n();\n1();\nvar a = nothing();\nvar b = take;");
	}

	/// <summary>変数の有効範囲（syntax.md の scopeSample）。</summary>
	TEST_METHOD(Scopes)
	{
		assertSemantic("30026@2 30026@4 30007@9 30007@13",
			"x = 1;\nvar x: int32 = 0;\nvar y: int32 = y + 1;\nif (n > 0) {\nvar z: int32 = x;\n}\n\nx = z;\n"
			"for (var i: int32 = 0; i < n; ++i) {\nx += i;\n}\nx = i;");
		assertSemantic("30027@3 30027@4 30027@6", "var a = 0;\nvar a = 1;\nvar n = 2;\nif (n > 0) {\nvar a = 3;\nvar b = 4;\n} else {\nvar b = 5;\n}");
		assertSource("0:30027(1,36)", "package p; public func f(a: int32, a: int32) { }");
		// 内側の変数の有効範囲が終わった後なら、同じ名前を宣言できる
		assertSemantic("", "if (n > 0) { var a = 1; }\nvar a = 2;");
	}

	/// <summary>変更できないものの変更。</summary>
	TEST_METHOD(Constants)
	{
		assertSemantic("30013@3 30013@4 30014@5 30015@6 30015@7 30015@8", "const a = 1;\na = 2;\n++a;\nk += 1;\n1 = n;\n(n + 1)++;\ntake = 1;");
		assertSemantic("", "n = 1; (n) = 2; n++; --n;");
	}

	/// <summary>算術演算子と比較演算子。</summary>
	TEST_METHOD(ArithmeticOperators)
	{
		assertSemantic("", "var a: int64 = 1 + 1i64; var b: double = 1 / 2.0; var c: bool = 1i8 < 2i16; var d = -n; var e = +1.5;");
		assertSemantic("30018@2 30018@3 30018@4", "1i64 + 1u64;\n1i8 * 1u8;\n1 + 1f32;");
		assertSemantic("30029@2 30029@3 30029@4", "true + 1;\n\"a\" - \"b\";\n-true;");
		assertSemantic("30019@2 3002b@3", "1i64 < 1u64;\ntrue < false;");
		assertSemantic("3001a@2 3001a@3", "1 == 1i64;\n1 != true;");
		assertSemantic("", "\"a\" == \"b\"; true != false;");
		assertSemantic("3002a@3 3002a@4", "var d = 1.0;\nd++;\n--d;");
		// 剰余は整数だけ
		assertSemantic("", "var a: int64 = 7 % 2i64; var b: uint8 = 7u8 % 2u8;");
		assertSemantic("30029@2 30029@3 30029@4 30018@5", "1.5 % 2.0;\n1 % 2.0;\ntrue % 1;\n1i64 % 1u64;");
		// エラーは 1 件だけで、外側の演算には広がらない
		assertSemantic("30029@2", "var a: string = (true + 1) * 2 - 3;");
	}

	/// <summary>論理演算子と bit 演算子。</summary>
	TEST_METHOD(LogicalAndBitOperators)
	{
		assertSemantic("", "true && false || true ^^ !false; 1 & 2 | 3 ^ ~4;");
		assertSemantic("3001b@2 3001b@3", "1 && true;\n!1;");
		assertSemantic("3001c@2 3001c@3 3001c@4 3001d@5", "true & false;\n~1.0;\ntrue << 1u8;\n1 & 1i64;");
		// operators.md のシフトの例
		assertSemantic("3001e@3 3001f@5 3001f@6", "n << 3u8;\nn << 3;\nn << 31u8;\nn << 32u8;\nn << 33u8;");
	}

	/// <summary>シフト量には、すべての符号なし整数だけを使えること。結果の型は左側の型になること。</summary>
	TEST_METHOD(ShiftAmounts)
	{
		for (const char* suffix : { "u8", "u16", "u32", "u64" }) {
			const std::string s = suffix;
			assertSemantic("", "var a: int8 = 1i8 << 7" + s + "; var b: int64 = 1i64 >> 63" + s + "; var c = 33" + s + "; n >> c;");
			assertSemantic("3001f@2 3001f@3 3001f@4", "1i8 << 8" + s + ";\n1u16 >> (16" + s + ");\n1i64 << 64" + s + ";");
		}
		for (const char* amount : { "1i8", "1i16", "1i32", "1i64", "1.0", "true", "\"a\"", "cast<char8>(1)", "cast<handle>(1)" }) {
			assertSemantic("3001e@2", std::string("n << ") + amount + ";");
		}
		// 型の範囲に収まらないリテラルは、リテラルのエラーだけを報告する
		assertSemantic("3000a@2", "n << 256u8;");
	}

	/// <summary>複合代入。</summary>
	TEST_METHOD(CompoundAssignments)
	{
		assertSemantic("30020@4 30018@6 30029@7", "var l = 1i64;\nl += n;\nn += l;\nvar u = 1u8;\nu -= 1i8;\nn *= true;");
		assertSemantic("30020@4 30029@6 30018@7", "var l = 1i64;\nl %= n;\nn %= l;\nvar d = 1.5;\nd %= 2.0;\nn %= 1u32;");
		assertSemantic("30013@3", "const a = 7;\na %= 2;");
		// シフト量の規則は、<< と >> と同じ
		assertSemantic("", "var a = 1i8; a <<= 7u64; a >>= 1u8; n <<= 31u8; var c = 33u32; n >>= c;");
		assertSemantic("3001e@2 3001f@3 3001f@4 3001c@6", "n <<= 1;\nn <<= 32u8;\nn >>= (33u64);\nvar d = 1.5;\nd <<= 1u8;");
		assertSemantic("3001b@2 3001c@4 3001d@5", "n &&= true;\nvar b = true; b ||= false;\nb &= true;\nn |= 1i64;");
	}

	/// <summary>条件式と、繰り返しの外の break・continue。</summary>
	TEST_METHOD(ConditionsAndJumps)
	{
		assertSemantic("30016@2 30016@3 30016@4 30016@5", "if (1) { }\nwhile (1) { }\nloop { } while (1);\nfor (; 1; ) { }");
		assertSemantic("30017@2 30017@3", "break;\nif (n > 0) continue;");
	}

	/// <summary>if の値（syntax.md の 4.2 と 5.1）。</summary>
	TEST_METHOD(IfValues)
	{
		const std::string head = "package p; public func f(a: int32, b: int64, c: bool): int32 {\n";
		assertSource("0:40001(2,1)", "package p; public func f(a: int32, b: int64): int64 {\nif (a > b) a else b }");
		assertSource("0:30023(2,1)", head + "if (c) a else c }");
		assertSource("0:30022(2,15)", head + "if (c) a else a; }");
		assertSource("0:30021(2,1)", head + "if (c) a }");
		assertSource("", head + "if (a < 0) { return 0; } else { a } }");
		assertSource("", head + "var s = 0; loop { s += if (a == 3) { continue; } else { a }; } }");
		assertSource("0:30022(2,19)", head + "if (a > 0) 1 else if (a == 0) { return 0; } else { return -1; } }");
		assertSemantic("30024@2 30012@3", "var z = if (n > 0) { nothing(); } else { nothing(); };\nvar y = 1 + nothing();");
	}

	/// <summary>すべての分岐が同じ文で終わる if。</summary>
	TEST_METHOD(UniformIfExits)
	{
		assertSemantic("3002c@3", "loop {\nif (n > 1) { nothing(); break; } else if (n == 1) { break; } else break;\n}");
		assertSemantic("", "loop { if (n > 1) break; else continue; }");
		assertSemantic("", "loop { if (n > 1) break; else if (n > 2) continue; else break; }");
		assertSource("0:3002c(2,1)", "package p; public func f(a: int32): int32 {\nif (a > 0) return a; else return 1; }");
	}

	/// <summary>末尾の値を省略できる場合（syntax.md の 5.6）。</summary>
	TEST_METHOD(MissingReturnValues)
	{
		const std::string head = "package p; public func f(a: int32): int32 {\n";
		assertSource("0:30011(2,1)", head + "}");
		assertSource("", head + "return 0; }");
		assertSource("", head + "loop { if (a > 1) return a; while (a > 3) { break; } loop { break; } } }");
		assertSource("0:30011(2,1)", head + "loop { if (a > 1) break; }\n}");
		assertSource("0:30011(2,1)", head + "while (true) { return 0; }\n}");
		assertSource("0:30011(2,1)", head + "loop { return 0; } while (true);\n}");
		assertSource("0:30011(2,1)", head + "if (a > 0) { return 0; }\n}");
	}

	/// <summary>警告は、エラーと区別して報告すること。</summary>
	TEST_METHOD(WarningSeverity)
	{
		const Analysis analysis({ inFunction("var a = if (true) 1 else 1i64;") });
		const yca::Diagnostic* items = nullptr;
		uint32_t count = 0;
		assertStatus(yca::Status::Ok, analysis.result().getDiagnostics(&items, &count));
		Assert::AreEqual(1u, count);
		Assert::IsTrue(items[0].severity == yca::Severity::Warning);
		Assert::IsTrue(analysis.result().getCompletedStage() == yca::AnalysisStage::Semantic);
	}

	/// <summary>式の型を構文木に書き込むこと。</summary>
	TEST_METHOD(TypedAst)
	{
		const std::string dump = Analysis({ inFunction("var a = 1 + 2 * 3i64;") }).ast();
		Assert::IsTrue(dump.find("Variable a (2,1) : int64") != std::string::npos);
		Assert::IsTrue(dump.find("Binary + (2,9) : int64") != std::string::npos);
		Assert::IsTrue(dump.find("Integer 1 (2,9) : int32") != std::string::npos);
	}

	/// <summary>暗黙変換した後の型を、値を作る式に書き込むこと。</summary>
	TEST_METHOD(ConvertedTypes)
	{
		const std::string dump = Analysis({
			"package p; public func g(a: int64): double {\n"
			"g(1);\n"
			"var b: int64 = 2;\n"
			"b += 3;\n"
			"b = if (4 < 5i64) { 6 } else 7i16;\n"
			"if (true) return 8;\n"
			"9 }" }).ast();
		for (const char* expected : { "Integer 1 (2,3) : int32 -> int64", "Integer 2 (3,16) : int32 -> int64", "Integer 3 (4,6) : int32 -> int64",
			"Integer 4 (5,9) : int32 -> int64", "IfExpression (5,5) : int32 -> int64", "Integer 6 (5,21) : int32\n",
			"Integer 7i16 (5,30) : int16 -> int32", "Integer 8 (6,18) : int32 -> double", "Integer 9 (7,1) : int32 -> double" }) {
			Assert::IsTrue(dump.find(expected) != std::string::npos, std::wstring(expected, expected + strlen(expected)).c_str());
		}
	}

	/// <summary>公開した構文木から、宣言とリテラルの値を読めること。</summary>
	TEST_METHOD(NodeInterface)
	{
		const Analysis analysis({ "package p; public func f(a: const uint64): float { f(a); f(300u64); p.f(1u64); 0.1f32 }" });
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* function = root->getChild(1);
		Assert::IsTrue(function->getKind() == yca::NodeKind::Function && function->getAccess() == yca::Access::Public);
		uint32_t length = 0;
		const char* text = function->getText(&length);
		Assert::AreEqual(std::string("f"), std::string(text, length));
		const yca::INode* parameter = function->getChild(0)->getChild(0);
		Assert::IsTrue(parameter->isConstant() && parameter->getType() == yca::ValueType::UInt64);

		const yca::INode* block = function->getChild(2);
		Assert::AreEqual(4u, block->getChildCount());
		const yca::INode* call = block->getChild(0)->getChild(0);
		Assert::IsTrue(call->getChild(0)->getDeclaration() == function);
		Assert::IsTrue(call->getChild(1)->getDeclaration() == parameter);
		Assert::IsTrue(call->getChild(2) == nullptr);
		Assert::AreEqual(uint64_t{ 300 }, block->getChild(1)->getChild(0)->getChild(1)->getIntegerValue());
		Assert::IsTrue(block->getChild(2)->getChild(0)->getChild(0)->getDeclaration() == function);
		Assert::AreEqual(static_cast<double>(0.1f), block->getChild(3)->getFloatValue());
		Assert::AreEqual(1u, block->getLocation().line);

		const Analysis lines({ "package p; internal func g() {\n	g();\n  }" });
		assertStatus(yca::Status::Ok, lines.result().getRoot(0, &root));
		const yca::INode* body = root->getChild(1)->getChild(2);
		Assert::IsTrue(body->getEndLocation().line == 3 && body->getEndLocation().column == 3);
		Assert::IsTrue(body->getChild(0)->getEndLocation().line == 2 && body->getChild(0)->getEndLocation().column == 2);

		assertStatus(yca::Status::InvalidArgument, analysis.result().getRoot(1, &root));
		assertStatus(yca::Status::InvalidState, Analysis({ "" }).result().getRoot(0, &root));
	}

	/// <summary>使用箇所のトークンの種類。</summary>
	TEST_METHOD(UsageTokens)
	{
		const Analysis analysis({ "package p.q; public func f(a: const int32) { const b = a; p.q.f(b); none; }" });
		const auto check = [&](std::string_view text, size_t occurrence, yca::TokenKind kind, uint32_t modifiers) {
			const yca::Token token = analysis.token(text, occurrence);
			Assert::AreEqual(static_cast<uint32_t>(kind), static_cast<uint32_t>(token.kind), std::wstring(text.begin(), text.end()).c_str());
			Assert::AreEqual(modifiers, token.modifiers);
		};
		check("a", 1, yca::TokenKind::Parameter, yca::TokenModifierReadonly);
		check("b", 1, yca::TokenKind::Variable, yca::TokenModifierReadonly);
		check("p", 1, yca::TokenKind::Package, 0);
		check("q", 1, yca::TokenKind::Package, 0);
		check("f", 1, yca::TokenKind::Function, 0);
		check("none", 0, yca::TokenKind::Identifier, 0);
	}

	/// <summary>continueOnSyntaxError は、診断を変えずに使用箇所の分類だけを続けること。</summary>
	TEST_METHOD(ContinueOnSyntaxError)
	{
		const std::vector<std::string> sources = { "package p; public func f(a: int32) { a; none; a = ; f(a); }", "package p; public func g() { 1 = true; }" };
		yca::Options options;
		const Analysis disabled(sources, options);
		options.continueOnSyntaxError = 1;
		const Analysis enabled(sources, options);
		Assert::AreEqual(std::string("0:20005(1,51)"), disabled.errors());
		Assert::AreEqual(disabled.errors(), enabled.errors());
		Assert::IsTrue(disabled.token("a", 1).kind == yca::TokenKind::Identifier);
		Assert::IsTrue(enabled.token("a", 1).kind == yca::TokenKind::Parameter);
		Assert::IsTrue(enabled.token("f", 1).kind == yca::TokenKind::Function);
		Assert::IsTrue(enabled.token("none").kind == yca::TokenKind::Identifier);
		Assert::IsTrue(enabled.result().getCompletedStage() == yca::AnalysisStage::Syntax);

		// UTF-8 として正しくないソースがある場合は行わない
		const Analysis invalid({ sources[0], "\xFF" }, options);
		Assert::IsTrue(invalid.token("a", 1).kind == yca::TokenKind::Identifier);
	}
};

/// <summary>構造体と列挙のテスト。</summary>
TEST_CLASS(StructEnumTests)
{
public:
	/// <summary>宣言と初期化の構文エラー。後ろの解析を続けること。</summary>
	TEST_METHOD(SyntaxErrors)
	{
		assertCodes("20012@3 20012@4 20012@5", "package p; internal struct S {\n a: int8;\n var b: int8;\n public readonly c: int8;\n const d: int8; }\n"
			"internal func f(s: S): bool { s.a == s.b && s.c == s.d }");
		assertCodes("20013@2 20013@3", "package p; internal struct A { a: int8; }\ninternal struct B: A, A { }\ninternal struct C: A, A { b: int8; }");
		assertCodes("20014@3 20014@4", "package p; internal struct S { a: int32; }\ninternal func f() {\nvar s: S { a = 1 };\nvar t: S = { a = 1 }\n}");
		assertCodes("20015@2", "package p;\ninternal enum E: int32 { A }\ninternal func f(): E { E.A }");
		assertCodes("2000c@2 2000c@3 2000d@4 2000d@5", "package p;\nstruct S { a: int8; }\nenum E { A }\nprivate struct T { a: int8; }\nprotected enum F { A }");
		assertCodes("20001@2 20004@3", "package p; internal struct S {\na int8;\nb: ;\nc: int8; }\ninternal func f(s: S) { s.c;\ns.d; }");
		assertCodes("20003@2 20005@3", "package p;\ninternal enum E { }\ninternal enum F { A = , B }\ninternal func f(): F { F.B }");
		assertCodes("20001@1", "package p; internal enum E { A\nB, C }");
		assertCodes("20006@1 20006@2", "package p; internal struct sizeof { a: int8; }\ninternal func f() { var addressof = 1; }");
		assertCodes("20001@1", "package p; internal struct S { a: int8;\ninternal func f() { }");
		assertTypes("20003@2", "takeP({ });");
		assertTypes("20003@2 20005@3", "takeP({ = 1, y = 2, });\nq = ;");
		assertTypes("20005@2", "takeP({ x = , y = 2 });");
		assertTypes("20004@2 20003@3", "sizeof();\naddressof(1);");
		// 文の先頭の { は、構造体の初期化の形だけを受け付ける
		assertTypes("20002@2", "{ q; }");
	}

	/// <summary>宣言の検査。</summary>
	TEST_METHOD(Declarations)
	{
		assertCodes("", "package p; public func f(d: D): B { d.b }\npublic struct D: C { } public struct C { b: B; e: E; } public struct B { a: int8; } public enum E { A }");
		assertCodes("30055@2", "package p;\npublic struct S { }");
		assertCodes("3002e@3", "package p; public struct A { a: int8; } public struct B: A { b: int8; }\npublic struct C: B { c: int8;\na: int64; }");
		assertCodes("30057@3 30057@4", "package p; public struct A { a: int8;\nb: int8;\na: int16; }\npublic enum E { A, B, A }");
		assertCodes("30054@2 30054@3", "package p; public struct A {\na: int8[];\nb: array<int8>;\nc: int8; }");
		assertCodes("30006@2 30006@3 30006@4", "package p; public enum E { A }\npublic struct A: E { a: int8; }\npublic struct B: int32 { a: int8; }\npublic struct C { a: None; }");
		assertCodes("30005@2 30005@3 30005@4", "package p; public func a() { } public struct b { x: int8; }\npublic struct a { x: int8; }\npublic enum b { A }\npublic func b() { }");
		assertCodes("3005b@2 3005b@3 3005b@4 3005b@5 3005b@6", "package p; internal struct S { a: int8; } internal enum E { A } internal struct T: S { e: E; }\n"
			"public struct A: S { }\npublic struct B { e: E; }\npublic func f(s: S) { }\npublic func g(): E { E.A }\nimport \"a.dll\" { public func h(s: S); }\n"
			"internal func i(s: S): E { E.A }");
		// 別のパッケージの同じ名前の型
		Assert::AreEqual(std::string("0:30008(1,47)"), Analysis({ "package p; using a; using b; public func f(s: S) { }",
			"package a; public struct S { a: int8; }", "package b; public enum S { A }" }).errors());
		Assert::AreEqual(std::string("0:30006(1,29)"), Analysis({ "package p; public func f(s: S) { }", "package a; public struct S { a: int8; }" }).errors());
		// 名前が同じでも、宣言が違えば別の型
		Assert::AreEqual(std::string("0:3000d(1,38)"), Analysis({ "package p; public func f(s: S) { a.f(s); } public struct S { a: int8; }",
			"package a; public struct S { a: int8; } public func f(s: S) { }" }).errors());
	}

	/// <summary>自分自身を含む構造体の検査。多数の構造体が連なる場合も調べられること。</summary>
	TEST_METHOD(Recursion)
	{
		assertCodes("30056@2", "package p; public struct A {\na: A;\n}");
		assertCodes("30056@2", "package p; public struct A\n: A { a: int8; }");
		assertCodes("30056@3", "package p; public struct A { b: B; }\npublic struct B: C { }\npublic struct C { a: A; }");
		assertCodes("30056@1 30056@2", "package p; public struct A { a: A; }\npublic struct B { x: A; y: B; } public func f(b: B) { b.x.a; b.y.x; }");
		for (const bool isCyclic : { false, true }) {
			constexpr int count = 20000;
			std::string source = "package p;";
			for (int i = 0; i < count; ++i) source += "internal struct S" + std::to_string(i) + "{a:S" + std::to_string(i + 1) + ";}";
			source += "\ninternal struct S" + std::to_string(count) + "{a:" + (isCyclic ? "S0" : "int8") + ";}";
			Assert::AreEqual(std::string(isCyclic ? "30056@2" : ""), Analysis({ source }).codes());
		}
	}

	/// <summary>列挙の採番と、uint32 の範囲の検査。</summary>
	TEST_METHOD(EnumValues)
	{
		const Analysis analysis({ "package p; public enum E { A, B, C = 0x10, D = 0b11, E = 1, F = 4294967294u32, G, }" });
		const std::string errors = analysis.errors();
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const node = root->getChild(1);
		std::string values = errors;
		for (uint32_t i = 0; i < node->getChildCount(); ++i) {
			values += textOf(node->getChild(i)) + "=" + std::to_string(node->getChild(i)->getIntegerValue()) + " ";
		}
		Assert::AreEqual(std::string("A=0 B=1 C=16 D=3 E=1 F=4294967294 G=4294967295 "), values);

		assertCodes("30030@2", "package p; public enum E { A = 4294967295u32,\nB, C }");
		assertCodes("30030@2 30030@3 3002f@4 3002f@5", "package p; public enum E {\nA = 4294967296i64,\nB = 99999999999999999999,\nC = -1,\nD = -0, F }");
		assertCodes("20005@2 20001@3", "package p; public enum E {\nA = B,\nC = 1 + 1 }");
	}

	/// <summary>構造体と列挙を使う式の検査。</summary>
	TEST_METHOD(Expressions)
	{
		assertTypes("", "q.p = p; q.p.x = 1; q.x++; q.y += 1; (q.p).x = p.x; var a: P = { y = 2, x = 1, }; takeP({ x = 3 }); a = { x = makeP().x };\n"
			"const z: P = if (a.x == 1) { { x = 1 } } else { p }; q.e = E.B;");
		assertTypes("", "E.A == E.B; q.e != E.C; q.s == \"\"; cast<int8>(E.A); cast<uint64>(q.e); cast<P>(p); var n: int64 = sizeof(Q); sizeof(E); sizeof(int);");
		assertTypes("", "var v = 1; var h: handle = addressof(v); h = addressof(takeP); cast<handle>(addressof(takeP)) == h;");
		for (const auto& [code, bodies] : std::vector<std::pair<const char*, std::vector<const char*>>>{
			{ "30014", { "p.x = 1;", "p.x++;", "p = q.p;", "(p).x += 1;" } },
			{ "30013", { "const c: P = { x = 1 }; c.x = 2;", "const c: Q = q; --c.p.x;" } },
			{ "30015", { "makeP().x = 1;", "E.A = E.B;", "takeP = p;", "(if (true) p else q.p).x = 1;" } },
			{ "30007", { "q.none = 1;", "q.p.z;", "E.Z;", "E.A.x;", "q.x.y;", "P;", "E;", "P.x;", "p.E.Z;", "takeP({ z = 1 });", "addressof(none);", "addressof(E);", "makeP().z;" } },
			{ "30010", { "P();", "E.A();", "q.x();" } },
			{ "30059", { "var a = { x = 1 };", "var a: int32 = { x = 1 };", "{ x = 1 };", "const a = if (true) { { x = 1 } } else { p };", "({ x = 1 }) == p;" } },
			{ "30058", { "takeP({ x = 1, x = 2 });" } },
			{ "3000c", { "takeP({ x = 1.5 });", "var a: Q = p;", "var a: P = q;", "var a: P = 1;", "var i: int64 = addressof(takeP);", "var n: int32 = sizeof(P);", "q.e = 1;", "q.e = F.A;",
				"var n: uint32 = E.A;" } },
			{ "3000d", { "takeP(q);", "takeP(E.A);" } },
			{ "3005a", { "p == p;", "q != q;" } },
			{ "3001a", { "p == q;", "E.A == F.A;", "E.A == 0u32;" } },
			{ "3002b", { "E.A < E.B;", "p < p;" } },
			{ "30029", { "E.A + E.B;", "p + p;" } },
			{ "3002a", { "q.e++;", "q.p++;" } },
			{ "30028", { "cast<E>(1);", "cast<float>(E.A);", "cast<F>(E.A);", "cast<Q>(p);", "cast<handle>(E.A);", "cast<int64>(addressof(takeP));", "cast<P>(1);" } },
			{ "30045", { "addressof(p);", "addressof(q);" } },
			{ "30046", { "var takeP = 1; var h: handle = addressof(takeP);" } },
			{ "30016", { "if (q.p) { }", "while (E.A) { }" } },
			{ "30006", { "sizeof(None);", "cast<None>(1);", "sizeof(takeP);" } } }) {
			for (const char* body : bodies) {
				assertTypes(std::string(code) + "@2", body);
			}
		}
		// { } の中の式も調べる
		assertTypes("30059@2 30007@3", "var a = { x =\nnone };");
		assertSource("0:3000e(1,80)", "package p; public struct P { x: int32; } public func f(): P { if (true) return 1; { x = 1 } }");
	}

	/// <summary>トークンの種類と修飾。</summary>
	TEST_METHOD(Tokens)
	{
		const Analysis analysis({ "package p; public struct Data: Base { field: Kind; } public struct Base { b: int8; } public enum Kind { One }\n"
			"public func f(d: Data) { d.field = p.Kind.One; var e: Data = { b = 1i8 }; sizeof(Kind); addressof(e); }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const auto check = [&](std::string_view text, size_t occurrence, yca::TokenKind kind, uint32_t modifiers = 0) {
			const yca::Token token = analysis.token(text, occurrence);
			Assert::AreEqual(static_cast<uint32_t>(kind), static_cast<uint32_t>(token.kind), std::wstring(text.begin(), text.end()).c_str());
			Assert::AreEqual(modifiers, token.modifiers, std::wstring(text.begin(), text.end()).c_str());
		};
		check("Data", 0, yca::TokenKind::Struct, yca::TokenModifierDeclaration);
		check("Base", 0, yca::TokenKind::Struct);
		check("field", 0, yca::TokenKind::Property, yca::TokenModifierDeclaration);
		check("Kind", 0, yca::TokenKind::Enum);
		check("Kind", 1, yca::TokenKind::Enum, yca::TokenModifierDeclaration);
		check("One", 0, yca::TokenKind::EnumMember, yca::TokenModifierDeclaration | yca::TokenModifierReadonly);
		check("Data", 1, yca::TokenKind::Struct);
		check("field", 1, yca::TokenKind::Property);
		check("p", 1, yca::TokenKind::Package);
		check("Kind", 2, yca::TokenKind::Enum);
		check("One", 1, yca::TokenKind::EnumMember, yca::TokenModifierReadonly);
		check("b", 1, yca::TokenKind::Property);
		check("sizeof", 0, yca::TokenKind::Keyword);
		check("Kind", 3, yca::TokenKind::Enum);
		check("addressof", 0, yca::TokenKind::Keyword);
		check("e", 1, yca::TokenKind::Variable);
	}

	/// <summary>公開した構文木から、型の宣言とメンバーを読めること。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis analysis({ "package p; public struct A { x: int8; } internal struct B: A { a: A; k: K; } public enum K { One, Two = 9 }\n"
			"internal func f(): int8 { var b: B = { k = K.Two, x = 1i8 }; addressof(b); sizeof(A); b.a.x }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const a = root->getChild(1);
		const yca::INode* const b = root->getChild(2);
		const yca::INode* const k = root->getChild(3);
		Assert::IsTrue(a->getKind() == yca::NodeKind::Struct && textOf(a) == "A" && a->getAccess() == yca::Access::Public && !a->getChild(0));
		const yca::INode* const x = a->getChild(1);
		Assert::IsTrue(x->getKind() == yca::NodeKind::Field && textOf(x) == "x" && x->getType() == yca::ValueType::Int8 && !x->getTypeDeclaration());
		Assert::IsTrue(b->getAccess() == yca::Access::Internal && b->getChildCount() == 3 && b->getChild(0)->getTypeDeclaration() == a);
		Assert::IsTrue(b->getChild(1)->getType() == yca::ValueType::Struct && b->getChild(1)->getTypeDeclaration() == a);
		Assert::IsTrue(b->getChild(2)->getType() == yca::ValueType::Enum && b->getChild(2)->getTypeDeclaration() == k);
		Assert::IsTrue(k->getKind() == yca::NodeKind::Enum && k->getChild(1)->getKind() == yca::NodeKind::EnumMember && k->getChild(1)->getIntegerValue() == 9);

		const yca::INode* const block = root->getChild(4)->getChild(2);
		const yca::INode* const variable = block->getChild(0);
		Assert::IsTrue(variable->getTypeDeclaration() == b);
		const yca::INode* const initializer = variable->getChild(1);
		Assert::IsTrue(initializer->getKind() == yca::NodeKind::StructInitializer && initializer->getTypeDeclaration() == b && initializer->getChildCount() == 2);
		Assert::IsTrue(initializer->getChild(0)->getKind() == yca::NodeKind::FieldInitializer && initializer->getChild(0)->getDeclaration() == b->getChild(2));
		Assert::IsTrue(initializer->getChild(0)->getChild(0)->getDeclaration() == k->getChild(1));
		Assert::IsTrue(initializer->getChild(1)->getDeclaration() == x);
		const yca::INode* const address = block->getChild(1)->getChild(0);
		Assert::IsTrue(address->getKind() == yca::NodeKind::AddressOf && address->getDeclaration() == variable && address->getType() == yca::ValueType::VariablePointer);
		const yca::INode* const size = block->getChild(2)->getChild(0);
		Assert::IsTrue(size->getKind() == yca::NodeKind::SizeOf && size->getType() == yca::ValueType::Int64 && size->getChild(0)->getTypeDeclaration() == a);
		const yca::INode* const member = block->getChild(3);
		Assert::IsTrue(member->getDeclaration() == x && member->getChild(0)->getDeclaration() == b->getChild(1) && member->getType() == yca::ValueType::Int8);
	}
};

/// <summary>参照する DLL のテスト。</summary>
TEST_CLASS(ReferenceTests)
{
public:
	/// <summary>public な関数を、同じパッケージ・using・完全修飾名で使えること。</summary>
	TEST_METHOD(Names)
	{
		const std::string library = metadataOf({ packageRecord("a.b"), packageRecord("p"),
			functionRecord(0, 1, "f", { "int64", "string8" }, "string16"), functionRecord(1, 1, "g") });
		const auto errors = [&](const std::string& source) { return Analysis({ source }, {}, { library }).errors(); };
		Assert::AreEqual(std::string(), errors("package p; public func t() { g(); p.g(); a.b.f(1, \"\"u8) == \"\"; }"));
		Assert::AreEqual(std::string(), errors("package q; using p; using a.b; public func t() { g(); var s: string = f(1, \"\"u8); }"));
		Assert::AreEqual(std::string("0:30007(1,30) 0:30007(1,35)"), errors("package q; public func t() { g(); p.h(); }"));
		Assert::AreEqual(std::string("0:30007(1,30)"), Analysis({ "package q; public func t() { p.g(); }" }).errors());
		// 引数の数と型、戻り値の型の検査
		Assert::AreEqual(std::string("0:3000f(1,30) 0:3000d(1,46) 0:3000c(1,74) 0:30012(1,98)"),
			errors("package q; public func t() { a.b.f(1); a.b.f(true, \"\"u8); var x: int32 = a.b.f(1, \"\"u8); var y = p.g(); }"));
	}

	/// <summary>同じ名前の関数が複数ある場合。</summary>
	TEST_METHOD(Duplicates)
	{
		const std::string first = metadataOf({ packageRecord("p"), packageRecord("q"), functionRecord(0, 1, "f"), functionRecord(0, 3, "h"), functionRecord(1, 1, "g") });
		const std::string second = metadataOf({ packageRecord("p"), functionRecord(0, 1, "f"), functionRecord(0, 1, "g") });
		const auto errors = [](const std::vector<std::string>& sources, const std::vector<std::string>& references) {
			return Analysis(sources, {}, references).errors();
		};
		// ソースと DLL の両方にある場合は、ソースの定義だけを報告する。外部関数も同じ
		Assert::AreEqual(std::string("0:30005(1,24)"), errors({ "package p; public func f() { f(); p.f(); }" }, { first }));
		Assert::AreEqual(std::string("0:30005(1,24)"), errors({ "package p; public func f() { f(); }" }, { first, second }));
		Assert::AreEqual(std::string("0:30005(1,41)"), errors({ "package p; import \"a.dll\" { public func f(); }" }, { first }));
		Assert::AreEqual(std::string("0:30005(1,24) 1:30005(1,26)"), errors({ "package p; public func f() { }", "package p; internal func f() { }" }, { first }));
		// 2 つの DLL にある場合は、使った場所で報告する
		Assert::AreEqual(std::string(), errors({ "package p; public func t() { g(); }" }, { first, second }));
		Assert::AreEqual(std::string("0:30008(1,30) 0:30008(1,35)"), errors({ "package p; public func t() { f(); p.f(); }" }, { first, second }));
		Assert::AreEqual(std::string("0:30008(1,30)"), errors({ "package p; public func t() { f(); }" }, { second, first }));
		// 違うパッケージにある場合
		Assert::AreEqual(std::string("0:30008(1,39)"), errors({ "package p; using q; public func t() { g(); p.g(); q.g(); }" }, { first, second }));
		Assert::AreEqual(std::string("0:30008(1,66)"), errors({ "package r; using q; public func g() { } public func t() { r.g(); g(); }" }, { first }));
		// DLL の internal は重複にならない
		Assert::AreEqual(std::string(), errors({ "package p; public func h() { h(); }" }, { first }));
	}

	/// <summary>DLL の internal な関数は使えないこと。</summary>
	TEST_METHOD(Internal)
	{
		const std::string library = metadataOf({ packageRecord("p"), functionRecord(0, 3, "f"), functionRecord(0, 3, "g") });
		const std::string other = metadataOf({ packageRecord("q"), functionRecord(0, 1, "g") });
		const Analysis analysis({ "package p; using q; public func t() { f(); p.f(); g(); f; var f = 1; }" }, {}, { library, other });
		Assert::AreEqual(std::string("0:30026(1,39) 0:30009(1,44) 0:30026(1,56)"), analysis.errors());
		Assert::AreEqual(std::string("0:30009(1,30)"), Analysis({ "package p; public func t() { f(); }" }, {}, { library }).errors());
		Assert::AreEqual(std::string("0:30007(1,30)"), Analysis({ "package q; public func t() { f(); }" }, {}, { library }).errors());
	}

	/// <summary>DLL の entrypoint は無いものとして扱うこと。</summary>
	TEST_METHOD(Entrypoint)
	{
		const std::string library = metadataOf({ packageRecord("p"), functionRecord(0, 1, "entrypoint", {}, "int32"), functionRecord(0, 1, "f") });
		yca::Options options;
		options.requireEntrypoint = 1;
		Assert::AreEqual(std::string("0:30002(1,1) 0:30007(1,30)"), Analysis({ "package p; public func t() { entrypoint(); }" }, options, { library }).errors());
		Assert::AreEqual(std::string(), Analysis({ "package p; public func entrypoint(): int32 { f(); 0 }" }, options, { library }).errors());
	}

	/// <summary>宣言のノードの内容。</summary>
	TEST_METHOD(Nodes)
	{
		const std::vector<std::string> references = { metadataOf({}),
			metadataOf({ packageRecord("a.b"), packageRecord("c"), functionRecord(1, 1, "f", { "int8", "string32" }, "bool"), functionRecord(1, 3, "h"), functionRecord(1, 1, "g") }) };
		const Analysis analysis({ "package p; public func t() { c.f(1i8, \"\"u32); }" }, {}, references);
		const auto text = [](const yca::INode* node) {
			uint32_t length = 0;
			const char* value = node->getText(&length);
			return std::string(value, length);
		};
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getReferenceRoot(0, &root));
		Assert::IsTrue(root->getKind() == yca::NodeKind::Reference && text(root) == "0.dll" && root->getChildCount() == 0);
		assertStatus(yca::Status::Ok, analysis.result().getReferenceRoot(1, &root));
		Assert::IsTrue(text(root) == "1.dll" && root->getChildCount() == 2);
		Assert::IsTrue(text(root->getChild(0)) == "a.b" && root->getChild(0)->getChildCount() == 0);
		const yca::INode* package = root->getChild(1);
		Assert::IsTrue(package->getKind() == yca::NodeKind::ReferencePackage && text(package) == "c" && package->getChildCount() == 2);
		Assert::IsTrue(text(package->getChild(1)) == "g" && package->getChild(1)->getChildCount() == 2 && !package->getChild(1)->getChild(1));

		const yca::INode* function = package->getChild(0);
		Assert::IsTrue(function->getKind() == yca::NodeKind::ReferenceFunction && text(function) == "f" && function->getAccess() == yca::Access::Public);
		Assert::IsTrue(function->getLocation().line == 0 && function->getLocation().column == 0);
		Assert::IsTrue(function->getChild(1)->getType() == yca::ValueType::Bool);
		const yca::INode* parameters = function->getChild(0);
		Assert::IsTrue(parameters->getKind() == yca::NodeKind::ParameterList && parameters->getChildCount() == 2);
		Assert::IsTrue(text(parameters->getChild(0)) == "a0" && parameters->getChild(0)->isConstant() && parameters->getChild(0)->getType() == yca::ValueType::Int8);
		Assert::IsTrue(!parameters->getChild(1)->isConstant() && text(parameters->getChild(1)->getChild(0)) == "string32");

		const yca::INode* source = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &source));
		const yca::INode* callee = source->getChild(1)->getChild(2)->getChild(0)->getChild(0)->getChild(0);
		Assert::IsTrue(callee->getDeclaration() == function);
		Assert::IsTrue(analysis.token("c").kind == yca::TokenKind::Package && analysis.token("f").kind == yca::TokenKind::Function);

		assertStatus(yca::Status::InvalidArgument, analysis.result().getReferenceRoot(2, &root));
		assertStatus(yca::Status::InvalidArgument, analysis.result().getReferenceRoot(0, nullptr));
		assertStatus(yca::Status::InvalidState, Analysis({ "" }, {}, references).result().getReferenceRoot(0, &root));
	}

	/// <summary>DLL の構造体と列挙を使えること。</summary>
	TEST_METHOD(Types)
	{
		const std::string library = metadataOf({ packageRecord("a.b"), structRecord(0, 1, "D", "a.b.S", { { "k", "a.b.K" }, { "s", "a.b.S" } }), structRecord(0, 1, "S", "", { { "x", "int8" } }),
			structRecord(0, 3, "Hidden", "", { { "x", "int8" } }), enumRecord(0, 1, "K", { { "One", 1 }, { "Two", UINT32_MAX } }),
			functionRecord(0, 1, "make", { "a.b.K" }, "a.b.D"), functionRecord(0, 3, "hide", { "a.b.Hidden" }) });
		const Analysis analysis({ "package p; using a.b; public struct E: D { y: S; } public func f(d: D): S { var e: E = { x = 1i8, k = K.Two, s = make(a.b.K.One).s }; e.s }" }, {}, { library });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getReferenceRoot(0, &root));
		const yca::INode* const package = root->getChild(0);
		Assert::AreEqual(4u, package->getChildCount());
		const yca::INode* const derived = package->getChild(0);
		const yca::INode* const structure = package->getChild(1);
		const yca::INode* const enumeration = package->getChild(2);
		Assert::IsTrue(derived->getKind() == yca::NodeKind::ReferenceStruct && textOf(derived) == "D" && derived->getChild(0)->getTypeDeclaration() == structure);
		Assert::IsTrue(derived->getChild(1)->getTypeDeclaration() == enumeration && derived->getChild(1)->getType() == yca::ValueType::Enum);
		Assert::IsTrue(enumeration->getKind() == yca::NodeKind::ReferenceEnum && enumeration->getChild(1)->getIntegerValue() == UINT32_MAX);
		Assert::IsTrue(package->getChild(3)->getChild(1)->getTypeDeclaration() == derived);

		const auto errors = [&](const std::string& source) { return Analysis({ source }, {}, { library }).errors(); };
		Assert::AreEqual(std::string("0:30009(1,40)"), errors("package p; using a.b; public func f(h: Hidden) { }"));
		Assert::AreEqual(std::string("0:30005(1,26)"), errors("package a.b; public enum S { A }"));
		Assert::AreEqual(std::string("0:30007(1,48)"), errors("package p; public func f() { cast<int32>(a.b.K.Three); }"));
	}

	/// <summary>別の DLL の型を、指定の順序によらず見つけること。無い場合は、使った場所で報告すること。</summary>
	TEST_METHOD(ExternalTypes)
	{
		// DLL の名前は、指定の順に 0.dll、1.dll になる
		const auto user = [](const std::string& library) {
			return metadataOf({ packageRecord("u"), externalRecord(library, "t", "S"), externalRecord(library, "t", "K"), structRecord(0, 1, "D", "t.S", { { "k", "t.K" } }),
				structRecord(0, 1, "W", "", { { "d", "u.D" } }), functionRecord(0, 1, "f", { "t.S" }), functionRecord(0, 1, "g", {}, "u.W"), functionRecord(0, 1, "h") });
		};
		const std::string types = metadataOf({ packageRecord("t"), structRecord(0, 1, "S", "", { { "x", "int8" } }), enumRecord(0, 1, "K", { { "A", 0 } }) });
		const std::string source = "package p; using u; using t; public func a(s: S): int8 { f(s); h(); g().d.k == K.A; g().d.x }";
		Assert::AreEqual(std::string(), Analysis({ source }, {}, { user("1.DLL"), types }).errors());
		Assert::AreEqual(std::string(), Analysis({ source }, {}, { types, user("0.dll") }).errors());
		// 別の DLL の同じ名前の型は、違う型
		Assert::AreEqual(std::string("0:3000d(1,54)"), Analysis({ "package p; using u; using w; public func a(s: V) { f(s); u.f(s); }" }, {},
			{ types, user("0.dll"), metadataOf({ packageRecord("w"), structRecord(0, 1, "V", "", { { "x", "int8" } }) }) }).errors().substr(0, 13));

		for (const std::vector<std::string>& references : { std::vector<std::string>{ user("types.dll") }, std::vector<std::string>{ user("types.dll"), types },
			std::vector<std::string>{ user("1.dll"), metadataOf({ packageRecord("t") }) } }) {
			Assert::AreEqual(std::string(), Analysis({ "package p; using u; public func a() { h(); }" }, {}, references).errors());
			Assert::AreEqual(std::string("3005c@2 3005c@3 3005c@4 3005c@5"),
				Analysis({ "package p; using u; public func a(\nd: D,\nw: W) {\nf(1);\ng(); h(); }" }, {}, references).codes());
		}
		// 作り直した DLL どうしで循環している場合
		const std::string left = metadataOf({ packageRecord("l"), externalRecord("1.dll", "r", "R"), structRecord(0, 1, "L", "", { { "r", "r.R" } }) });
		const std::string right = metadataOf({ packageRecord("r"), externalRecord("0.dll", "l", "L"), structRecord(0, 1, "R", "", { { "l", "l.L" } }) });
		Assert::AreEqual(std::string("3005c@2 3005c@3"), Analysis({ "package p; using l; using r; public func a(\na: L,\nb: R) { }" }, {}, { left, right }).codes());
	}

	/// <summary>構造体と列挙の壊れたメタデータを拒否すること。</summary>
	TEST_METHOD(InvalidTypes)
	{
		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		const std::string package = packageRecord("p");
		const std::string structure = structRecord(0, 1, "S", "", { { "x", "int8" } });
		const std::string enumeration = enumRecord(0, 1, "E", { { "A", 0 } });
		const auto invalid = [&](const std::vector<std::string>& records) {
			std::vector<std::string> all{ package };
			all.insert(all.end(), records.begin(), records.end());
			check(yca::Status::InvalidMetadata, metadataOf(all));
		};

		const std::string valid = metadataOf({ package, externalRecord("b.dll", "q", "X"), structure, structRecord(0, 1, "T", "p.S", { { "e", "p.E" }, { "x2", "q.X" } }), enumeration,
			functionRecord(0, 1, "f", { "p.S" }, "p.E") });
		for (size_t length = 0; length < valid.size(); ++length) {
			std::string cut = valid.substr(0, length);
			check(yca::Status::InvalidMetadata, cut);
			if (length < 24) continue;
			cut.replace(12, 4, little(static_cast<uint32_t>(length)));
			check(yca::Status::InvalidMetadata, cut);
		}
		// どのバイトが変わっていても、異常終了しないこと
		for (size_t i = 0; i < valid.size(); ++i) {
			std::string broken = valid;
			broken[i] ^= 0xFF;
			addReference(*analyzer, "a.dll", broken);
		}

		invalid({ structure, structure });
		invalid({ structure, enumRecord(0, 1, "S", { { "A", 0 } }) });
		invalid({ structure, functionRecord(0, 1, "S") });
		invalid({ structure, externalRecord("b.dll", "p", "S") });
		invalid({ externalRecord("b.dll", "q", "X"), externalRecord("c.dll", "q", "X") });
		for (const std::string& external : { externalRecord("", "q", "X"), externalRecord("b.dll", "", "X"), externalRecord("b.dll", "q", ""), externalRecord("b.dll", "q", "a.b") }) invalid({ external });
		invalid({ structRecord(1, 1, "S", "", { { "x", "int8" } }) });
		invalid({ structRecord(0, 2, "S", "", { { "x", "int8" } }) });
		invalid({ structRecord(0, 1, "S", "", {}) });
		invalid({ structRecord(0, 1, "S", "", { { "x", "int8" }, { "x", "int16" } }) });
		invalid({ structRecord(0, 1, "S", "", { { "1", "int8" } }) });
		for (const std::string type : { "S", "p.S", "p.T", "", ".", "p.", "q.X" }) invalid({ structRecord(0, 1, "S", "", { { "x", type } }) });
		invalid({ structRecord(0, 1, "S", "p.T", {}), structRecord(0, 1, "T", "", { { "s", "p.S" } }) }); // 循環
		invalid({ structRecord(0, 1, "S", "p.E", {}), enumeration });
		invalid({ structRecord(0, 1, "S", "int32", {}) });
		invalid({ structure, structRecord(0, 1, "T", "p.S", { { "x", "int8" } }) }); // 継承元と同じ名前
		invalid({ enumRecord(0, 1, "E", {}) });
		invalid({ enumRecord(0, 1, "E", { { "A", 0 }, { "A", 1 } }) });
		invalid({ enumRecord(0, 1, "E", { { "", 0 } }) });
		invalid({ functionRecord(0, 1, "f", { "p.S" }) });
		// public な宣言が internal な型を使う場合
		const std::string hidden = structRecord(0, 3, "H", "", { { "x", "int8" } });
		invalid({ hidden, structRecord(0, 1, "S", "p.H", {}) });
		invalid({ hidden, structRecord(0, 1, "S", "", { { "h", "p.H" } }) });
		invalid({ hidden, functionRecord(0, 1, "f", { "p.H" }) });
		invalid({ hidden, functionRecord(0, 1, "f", {}, "p.H") });
		check(yca::Status::Ok, metadataOf({ package, hidden, functionRecord(0, 3, "f", { "p.H" }) }));
		check(yca::Status::Ok, valid);
	}

	/// <summary>壊れたメタデータと、対応していないバージョンを拒否すること。</summary>
	TEST_METHOD(InvalidMetadata)
	{
		const Analysis finished({ "package p;" });
		const std::string valid = metadataOf({ packageRecord("p"), functionRecord(0, 1, "f", { "int8", "bool" }, "bool") });
		assertStatus(yca::Status::InvalidState, addReference(finished.analyzer(), "a.dll", valid));

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		assertStatus(yca::Status::InvalidArgument, analyzer->addReference(nullptr, 1, valid.data(), static_cast<uint32_t>(valid.size())));
		assertStatus(yca::Status::InvalidArgument, analyzer->addReference("a", 1, nullptr, 1));
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		const auto invalid = [&](const std::vector<std::string>& records) { check(yca::Status::InvalidMetadata, metadataOf(records)); };

		// 途中で切れている場合。全体の長さを実際の長さに合わせた場合も確認する
		for (size_t length = 0; length < valid.size(); ++length) {
			std::string cut = valid.substr(0, length);
			check(yca::Status::InvalidMetadata, cut);
			if (length < 24) continue;
			cut.replace(12, 4, little(static_cast<uint32_t>(length)));
			check(yca::Status::InvalidMetadata, cut);
		}
		check(yca::Status::InvalidMetadata, valid + '\0');
		// 5 以下は、例外処理に対応していないコンパイラが作ったもの
		for (const uint16_t version : { 0, 1, 2, 3, 4, 5, 7 }) check(yca::Status::UnsupportedMetadata, metadataOf({}, version));
		// ヘッダー：magic、totalLength、recordCount、reserved
		for (const size_t offset : { 0, 7, 12, 15, 16, 19, 20, 23 }) {
			std::string broken = valid;
			broken[offset] ^= 1;
			check(yca::Status::InvalidMetadata, broken);
		}

		const std::string package = packageRecord("p");
		for (const std::string_view name : { "", ".", "a.", ".a", "a..b", "1a", "a b", "a-b", "\xE3\x81\x82", "\xFF" }) {
			invalid({ packageRecord(name) });
		}
		for (const std::string_view name : { "", "a.b", "1", "f\n", "!" }) {
			invalid({ package, functionRecord(0, 1, name) });
		}
		for (const std::string type : { "int", "string", "Int32", "void", "p", "" }) {
			invalid({ package, functionRecord(0, 1, "f", { type }) });
			if (!type.empty()) invalid({ package, functionRecord(0, 1, "f", {}, type) });
		}
		for (const uint8_t visibility : { 0, 2, 4, 9, 255 }) {
			invalid({ package, functionRecord(0, visibility, "f") });
		}
		invalid({ package, package });
		invalid({ package, functionRecord(0, 1, "f"), functionRecord(0, 3, "f") });
		invalid({ package, functionRecord(1, 1, "f") });
		invalid({ package, functionRecord(UINT32_MAX, 1, "f") });
		invalid({ functionRecord(1, 1, "f"), package });
		invalid({ metadataRecord(1, metadataText("p"), 1) });
		invalid({ metadataRecord(1, metadataText("p") + "x") });
		invalid({ metadataRecord(3, "") });
		invalid({ package, metadataRecord(2, little(uint32_t{ 0 }) + metadataText("f") + "\x01\x02" + little(uint16_t{ 0 })) }); // hasReturnType
		invalid({ package, metadataRecord(2, little(uint32_t{ 0 }) + metadataText("f") + '\x01' + '\0' + little(uint16_t{ 1 })
			+ metadataText("a") + '\x02' + metadataText("int8")) }); // isConst
		invalid({ package, metadataRecord(2, little(uint32_t{ 0 }) + metadataText("f") + '\x01' + '\0' + little(uint16_t{ 2 })
			+ metadataText("a") + '\0' + metadataText("int8") + metadataText("a") + '\0' + metadataText("int8")) }); // 引数の名前の重複

		// 失敗した DLL は数えず、続けて使えること
		check(yca::Status::Ok, valid);
		assertStatus(yca::Status::Ok, analyzer->addSource("a", 1, "package p; public func t() { f(1i8, true); }", 44));
		const yca::IResult* result = nullptr;
		assertStatus(yca::Status::Ok, analyzer->analyze(&result));
		const yca::Diagnostic* diagnostics = nullptr;
		uint32_t count = 1;
		assertStatus(yca::Status::Ok, result->getDiagnostics(&diagnostics, &count));
		Assert::AreEqual(0u, count);
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, result->getReferenceRoot(0, &root));
		assertStatus(yca::Status::InvalidArgument, result->getReferenceRoot(1, &root));
	}

	/// <summary>ABI ID のレコードを読み、正しくないものを拒否すること。</summary>
	TEST_METHOD(AbiIds)
	{
		std::string id;
		for (char c = 1; c <= 16; ++c) id += c;
		const std::string own = metadataRecord(10, id);
		const auto used = [&](std::string_view library) { return metadataRecord(11, metadataText(library) + id); };
		const Analysis analysis({ "package a;" }, {}, { metadataOf({ packageRecord("p"), own, used("x.dll"), used("y.dll") }, 6, 4), metadataOf({ packageRecord("q") }) });
		const yca::INode* root = nullptr;
		uint32_t length = 0;
		assertStatus(yca::Status::Ok, analysis.result().getReferenceRoot(0, &root));
		const char* const text = root->getDetail(&length);
		Assert::AreEqual(std::string("04030201-0605-0807-090a-0b0c0d0e0f10"), std::string(text, length));
		assertStatus(yca::Status::Ok, analysis.result().getReferenceRoot(1, &root));
		root->getDetail(&length);
		Assert::AreEqual(0u, length);

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto invalid = [&](const std::vector<std::string>& records, uint16_t minor = 4) { assertStatus(yca::Status::InvalidMetadata, addReference(*analyzer, "a.dll", metadataOf(records, 6, minor))); };
		for (const uint16_t minor : { uint16_t{ 0 }, uint16_t{ 3 } }) {
			invalid({ own }, minor);
			invalid({ used("x.dll") }, minor);
		}
		invalid({ own, own });
		invalid({ metadataRecord(10, id.substr(1)) });
		invalid({ metadataRecord(10, std::string(16, '\0')) });
		invalid({ metadataRecord(10, id, 1) });
		invalid({ used("") });
		invalid({ used("x.dll"), used("X.DLL") });
		invalid({ metadataRecord(11, metadataText("x.dll") + id.substr(1)) });
		invalid({ metadataRecord(11, metadataText("x.dll") + std::string(16, '\0')) });
	}

	/// <summary>一緒に使えない ABI ID の DLL を、追加する順序によらず拒否すること。</summary>
	TEST_METHOD(AbiConflicts)
	{
		const std::string first(16, '\x11');
		const std::string second(16, '\x22');
		const std::string firstText = "11111111-1111-1111-1111-111111111111";
		const std::string secondText = "22222222-2222-2222-2222-222222222222";
		const auto own = [](const std::string& id) { return metadataOf({ metadataRecord(10, id) }, 6, 4); };
		const auto user = [](std::string_view library, const std::string& id) { return metadataOf({ metadataRecord(11, metadataText(library) + id) }, 6, 4); };
		const std::string plain = metadataOf({});

		using Library = std::pair<std::string, std::string>;
		struct Case {
			Library left;
			Library right;
			/// <summary>合わない DLL の名前。一緒に使える場合は空。</summary>
			std::string library;
			/// <summary>left と right の ABI ID。</summary>
			std::string leftId;
			std::string rightId;
		};
		const Case cases[] = {
			{ { "std.dll", own(second) }, { "a.dll", user("STD.dll", first) }, "std.dll", secondText, firstText },
			{ { "std.dll", plain }, { "a.dll", user("std.dll", first) }, "std.dll", "", firstText },
			{ { "a.dll", user("std.dll", first) }, { "b.dll", user("std.dll", second) }, "std.dll", firstText, secondText },
			{ { "std.dll", own(first) }, { "a.dll", user("std.dll", first) }, "", "", "" },
			{ { "std.dll", own(first) }, { "a.dll", plain }, "", "", "" },
			{ { "std.dll", own(first) }, { "a.dll", user("other.dll", second) }, "", "", "" },
			{ { "a.dll", user("std.dll", first) }, { "b.dll", user("std.dll", first) }, "", "", "" },
			{ { "a.dll", user("std.dll", first) }, { "b.dll", user("other.dll", second) }, "", "", "" },
		};
		for (const Case& item : cases) {
			for (const bool isReversed : { false, true }) {
				const yca::Options options;
				yca::IAnalyzer* created = nullptr;
				assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
				const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
				const Library& before = isReversed ? item.right : item.left;
				const Library& after = isReversed ? item.left : item.right;
				yca::AbiConflict conflict{};
				assertStatus(yca::Status::InvalidState, ycaGetAbiConflict(analyzer.get(), &conflict));
				assertStatus(yca::Status::Ok, addReference(*analyzer, before.first, before.second));
				if (item.library.empty()) {
					assertStatus(yca::Status::Ok, addReference(*analyzer, after.first, after.second));
					assertStatus(yca::Status::InvalidState, ycaGetAbiConflict(analyzer.get(), &conflict));
					continue;
				}
				assertStatus(yca::Status::AbiMismatch, addReference(*analyzer, after.first, after.second));
				assertStatus(yca::Status::Ok, ycaGetAbiConflict(analyzer.get(), &conflict));
				Assert::AreEqual(item.library, std::string(conflict.library));
				Assert::AreEqual(before.first, std::string(conflict.firstUser));
				Assert::AreEqual(isReversed ? item.rightId : item.leftId, std::string(conflict.firstId));
				Assert::AreEqual(after.first, std::string(conflict.secondUser));
				Assert::AreEqual(isReversed ? item.leftId : item.rightId, std::string(conflict.secondId));
				// 失敗した後も、続けて使えること
				assertStatus(yca::Status::Ok, addReference(*analyzer, "last.dll", plain));
				assertStatus(yca::Status::InvalidState, ycaGetAbiConflict(analyzer.get(), &conflict));
			}
		}
		yca::AbiConflict conflict{};
		assertStatus(yca::Status::InvalidArgument, ycaGetAbiConflict(nullptr, &conflict));
	}

	/// <summary>新しいマイナーバージョンでは、未知のレコードと、レコードの末尾のデータを読み飛ばすこと。</summary>
	TEST_METHOD(NewerMinorVersion)
	{
		const std::string metadata = metadataOf({ metadataRecord(99, "unknown", 1), metadataRecord(1, metadataText("p") + "extra"), functionRecord(1, 1, "f") }, 6, 1);
		Assert::AreEqual(std::string(), Analysis({ "package p; public func t() { f(); }" }, {}, { metadata }).errors());
	}
};

/// <summary>クラスのテスト。</summary>
TEST_CLASS(ClassTests)
{
public:
	/// <summary>クラスの構文木。</summary>
	TEST_METHOD(Syntax)
	{
		const Analysis analysis({ "package p; public class C { public prop $o: D = new(1); private static readonly prop n: int32 = 1; "
			"public prop a: int32 { private set { value; } get { 1 } } public C($d: D) { } protected ~C() { } "
			"instance method $m(): D { new(2) } owner func f() { this; $m(); } } public class D { public D(n: int32) { } }" });
		Assert::AreEqual(std::string("3003a@1 3003a@1"), analysis.codes());
		std::string text = analysis.ast();
		// 位置を除く
		for (size_t begin = 0; (begin = text.find(" (", begin)) != std::string::npos;) {
			if (text[begin + 2] == 'n') ++begin;
			else text.erase(begin, text.find(')', begin) + 1 - begin);
		}
		Assert::AreEqual(std::string(R"(CompilationUnit
  Package p
  Class public C
    (none)
    Property public $ o : D
      Type D : D
        (none)
      New : D
        Integer 1 : int32
      (none)
      (none)
    Property private static readonly n : int32
      Type int32 : int32
        (none)
      Integer 1 : int32
      (none)
      (none)
    Property public a : int32
      Type int32 : int32
        (none)
      (none)
      Block
        Integer 1 : int32
      Setter private
        Parameter value : int32
          Type int32 : int32
            (none)
        Block
          ExpressionStatement
            Name value : int32
    Constructor public C
      ParameterList
        Parameter $ d : D
          Type D : D
            (none)
      (none)
      Block
    Destructor protected C
      Block
    Method instance $ m
      ParameterList
      Type D : D
        (none)
      Block
        New : D
          Integer 2 : int32
    ClassFunction owner f
      ParameterList
      (none)
      Block
        ExpressionStatement
          This : unknown
        ExpressionStatement
          Move : unknown
            Call : unknown
              Name m
  Class public D
    (none)
    Constructor public D
      ParameterList
        Parameter n : int32
          Type int32 : int32
            (none)
      (none)
      Block
)"), text);
	}

	/// <summary>構文エラーと、その後ろの解析の継続。</summary>
	TEST_METHOD(SyntaxErrors)
	{
		const auto check = [](std::string_view expected, std::string_view members) {
			assertCodes(expected, "package p; public class M { }\npublic class C {\n" + std::string(members) + "\n}");
		};
		check("", "");
		check("20016@3 20016@4 20016@5 20016@6", "prop x: int32 = 0;\nmethod f() { }\nfunc g() { }\nC() { }");
		check("20017@3", "public prop x: int32 { set { } }");
		check("20001@3", "public prop x: int32 { }");
		check("20018@3", "public prop $x: M { get { this.y } } public prop $y: M = new();");
		check("20019@3 20019@4 20019@5", "public readonly method f() { }\npublic static method g() { }\npublic static func h() { }");
		check("20002@3", "public readonly prop x: int32 { get { 1 } set { } }");
		check("20002@3", "public readonly static prop x: int32 { get { 1 } }");
		check("20002@3", "public prop x: int32 = if (true) { return; } else 1;");
		check("", "public static readonly prop x: int32 = 1; public readonly static prop y: int32 = 2;");
		check("20001@2 20001@4", "public class D { }\npublic var x: int32 = 0;");
		// override は、static と readonly の付かないメソッドとプロパティだけ
		check("20002@3 20002@4 20002@5 20002@6", "public override func f() { }\npublic override static prop s: int8 = 0i8;\npublic readonly override prop r: int8 { get { 1i8 } }\npublic override C() { }");
		check("20002@3", "public abstract method f() { }");
		// 基底クラスのコンストラクタの呼び出し
		constexpr const char* derived = "package p; public class B { public B(x: int32) { } } public class D: B { public D()\n";
		const auto checkBase = [&](std::string_view expected, const std::string& initializer) { assertCodes(expected, derived + initializer + " { }\n}"); };
		checkBase("", ": base(1)");
		checkBase("20002@2", ": foo(1)");
		checkBase("20002@2", ": base(if (true) { return; } else 1)");
		// get・set・value は、プロパティ以外の名前に使える
		assertCodes("", "package p; public class get { public method set() { var value = 1; } public func value(get: int32) { } }");
		assertCodes("2001b@1", "package p; import \"a.dll\" { public func f($h: handle); }");
	}

	/// <summary>宣言の検査。</summary>
	TEST_METHOD(Declarations)
	{
		const auto check = [](std::string_view expected, std::string_view members) {
			assertCodes(expected, "package p; public class M { } internal class H { } internal struct HS { x: int32; }\npublic class C {\n" + std::string(members) + "\n}");
		};
		// 名前の重複
		check("30031@4 30031@5 30031@6", "public prop count: int32 = 0;\npublic method count(): int32 { 0 }\npublic func count(a: int32) { }\nprivate prop count: int8 = 1i8;");
		check("30031@4", "public ~C() { }\npublic ~C() { }");
		check("3004b@4 3004b@5", "public C(a: int32, $m: M) { }\npublic C(b: const int32, m: M) { }\nprivate C(a: int32, m: M) { }");
		check("30065@3 30065@4", "public D() { }\npublic ~D() { }");
		check("30032@3 30032@4 30032@5", "public prop get: int32 = 0;\npublic prop set: int32 = 0;\npublic prop value: int32 = 0;");
		// set の範囲
		check("30033@3 30033@4 30033@5", "private prop a: int32 { get { 1 } public set { } }\ninternal prop b: int32 { get { 1 } protected set { } }\ninstance prop c: int32 { get { 1 } private set { } }");
		check("", "public prop a: int32 { get { 1 } owner set { } } publicted prop b: int32 { get { 1 } internal set { } } private prop c: int32 { private set { } get { 1 } }");
		// 所有権
		check("30034@3", "public prop m: M = new();");
		check("30060@3 30060@4 30060@5", "public prop $m: int32 = 0;\npublic method f($a: int8) { }\npublic func $g(): int32 { 1 }");
		check("30060@3", "public func $g() { }");
		// 公開範囲
		check("3005b@3 3005b@4 3005b@5 3005b@6", "public prop $m: H = new();\nprotected method f(h: H) { }\npublicted func g(): HS { { x = 1 } }\ninstance C(h: H) { }");
		check("", "internal prop $m: H = new(); private method f(h: H) { } intected func g(): HS { { x = 1 } } inside prop h: HS = { x = 1 }; owner C(h: H) { }");
		assertCodes("3005b@1", "package p; internal class H { } public func f(h: H) { }");
		assertCodes("", "package p; internal class H { public prop $o: O = new(); } internal class O { }");
		assertCodes("30005@1", "package p; public class A { } public func A() { }");
		assertCodes("30054@1", "package p; public class A { } public struct S { a: A; }");
		assertCodes("30064@1 30064@1", "package p; public class A { } import \"a.dll\" { public func f(a: A): A; }");
		check("30007@3", "public prop x: int32 = Missing.x;");
	}

	/// <summary>プロパティの初期化。</summary>
	TEST_METHOD(Initialization)
	{
		const auto check = [](std::string_view expected, std::string_view members) {
			assertCodes(expected, "package p; public class M { public method f(): int32 { 1 } }\npublic class C {\n" + std::string(members) + "\n}");
		};
		check("30036@3", "public prop x: int32;");
		check("30036@4", "public prop x: int32;\npublic C() { }");
		check("30036@5", "public prop x: int32;\npublic C(a: int32) { x = a; }\npublic C() { }");
		check("30036@4", "public prop x: int32;\npublic C(a: int32) { if (a == 1) { return; } x = a; }");
		check("30036@4", "public prop x: int32;\npublic C(a: int32) { if (a == 1) { x = 1; } }");
		check("", "public prop x: int32;\npublic C(a: int32) { if (a == 1) { x = 1; } else if (a == 2) { this.x = 2; } else { x = 3; } }");
		check("", "public prop x: int32;\npublic C(a: int32) { loop { if (a == 1) { x = 1; break; } } }");
		check("30036@4", "public prop x: int32;\npublic C(a: int32) { while (a == 1) { x = 1; } }");
		check("", "public prop x: int32;\npublic C(a: int32) { loop { } }");
		check("30036@4", "public prop x: int32;\npublic C(a: int32) { a == 1 && (x = 1) == 1; }");
		// 初期化する前の使用
		check("3005d@4", "public prop x: int32; public prop y: int32;\npublic C() { y = x; x = 1; }");
		check("3005d@4 3005d@5", "public prop x: int32;\npublic C() { f();\nconst c: C = this; x = 1; f(); g(this); }\npublic method f() { } public func g(c: C) { }");
		check("3005d@4", "public prop x: int32; public prop a: int32 { get { 1 } }\npublic C() { x = a; }");
		check("3005d@4", "public prop x: int32;\npublic C() { x += 1; }");
		check("", "public prop x: int32; public prop y: int32 = 1;\npublic C() { x = y + g(); this.x += x; } public func g(): int32 { 1 }");
		check("", "public prop $m: M; public prop n: int32;\npublic C() { m = new(); n = m.f(); }");
		// 直接初期化の式
		check("3005e@3 3005e@4 3005e@5", "public prop x: int32 = y;\npublic prop y: int32 = f();\npublic prop z: int32 = this.x;\npublic method f(): int32 { 1 }");
		check("", "public prop x: int32 = g() + s; public static prop s: int32 = 1; public func g(): int32 { 1 }");
		// readonly
		check("30035@3", "public readonly prop x: int32 = 1;");
		check("30035@5", "public readonly prop x: int32;\npublic C() { x = 1; x = 2; ++x; }\npublic method f() { x = 3; }");
		check("30049@4", "public prop x: int32 { get { 1 } }\npublic method f() { x = 1; }");
		// 静的プロパティ
		check("2000e@3", "public static prop x: int32;");
		check("", "public static prop a: int32 = -1; public static prop b: M2 = M2.A; public static prop c: int64 = sizeof(int32); public static prop d: int8 = cast<int8>(-1); "
			"public static prop e: string = \"a\"; }\npublic enum M2 { A");
		check("30062@3 30062@4 30062@5", "public static prop a: int32 = 1 + 1;\npublic static prop b: int32 = f();\npublic static prop c: int32 = d;\npublic func f(): int32 { 1 } public static prop d: int32 = 1;");
		check("30037@4 30037@5", "public prop x: int32 = 0; public method f(): int32 { 1 } public static prop s: int32 {\nget { x }\nset { f(); } }");
	}

	/// <summary>this と、クラスのメンバーの参照。</summary>
	TEST_METHOD(Members)
	{
		const auto check = [](std::string_view expected, std::string_view body, std::string_view outside = "") {
			assertCodes(expected, "package p; public class C { public prop x: int32 = 0; public static prop s: int32 = 0; public func g(): int32 { 1 } public method m(o: C) {\n"
				+ std::string(body) + "\n} public func h(o: C) {\n" + std::string(outside) + "\n} }");
		};
		check("", "this.x = 1; x = this.x; m(this); this.m(o); g(); C.g(); p.C.g(); C.s = p.C.s + s; o.x = 1;", "o.x = 2; g(); s = 1; C.g(); o.m(o);");
		check("30038@2 30038@3", "this = o;\n++this;");
		check("30039@2 30039@3", "this.g();\nthis.s = 1;");
		check("3003a@4 3003a@5 3003a@6", "", "this.x = 1;\nm(o);\nx = 1;");
		check("30007@2 30007@3 30007@4", "o.y;\nC.y;\nC.x = 1;");
		check("30007@2 30007@3", "o.g();\no.s = 1;");
		check("30007@2 30007@3 30007@4", "C.x;\nC.m(o);\nconst a = m;");
		// 変数、メンバー、パッケージの定義の順に探す
		assertCodes("3000c@1", "package p; public func f(): int32 { 1 } public class C { public func f(): string { \"\" } public method m() { var a: int32 = f(); } }");
		assertCodes("", "package p; public func f(): int32 { 1 } public class C { public func f(): string { \"\" } public method m() { var a: int32 = p.f(); const f: int8 = 1i8; var b: int8 = f; } }");
		assertCodes("3005a@1 3005a@1", "package p; public class C { public method m(o: C): bool { o == this } public func f(a: C): bool { a != a } }");
		assertCodes("30063@1", "package p; public class C { } public func f() { sizeof(C); }");
		assertCodes("", "package p; public class C { public func f() { } public method m() { const a: handle = addressof(f); } }");
		assertCodes("30007@1 30007@1", "package p; public class C { public prop x: int32 = 0; public method m() { const a: handle = addressof(m); const b: handle = addressof(x); } }");
		assertCodes("3003a@1", "package p; public func f() { this; }");
	}

	/// <summary>new() と、コンストラクタの選択。</summary>
	TEST_METHOD(New)
	{
		const auto check = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; public class M { public M(a: int64) { } public M(a: double) { } public M(a: int32, b: int32) { } public M(a: int32, b: int64) { } "
				"public M(a: int64, b: int32) { } public M(a: string) { } private M() { } } public class N { } public func take($m: M) { } public func borrow(m: M) { } public func f(o: M) {\n"
				+ std::string(body) + "\n}");
		};
		check("", "var $a: M = new(1i64); const $b: M = new(1.0); take(new(1, 2)); a = new(\"x\"); const $n: N = new();");
		check("30061@2 30061@3", "const $a: M = new(1);\nconst $b: M = new(1i8, 1i8);");
		check("", "const $a: M = new(1i8, 1i64);");
		check("3004a@2 3004a@3 3004a@4", "const $a: M = new(true);\nconst $b: M = new(1, 2, 3);\nconst $c: N = new(1);");
		check("30009@2", "const $a: M = new();");
		check("3004c@2", "const $a = new(1.0);");
		check("3003b@2 3003b@3 3003b@4", "const a: M = new(1.0);\nnew(1.0);\nborrow(new(1.0));");
		check("3000c@2", "const a: int32 = new();");
	}

	/// <summary>渡すものと受け取るものの、すべての組み合わせ（class.md の「4.1 式が渡すもの」）。</summary>
	TEST_METHOD(OwnershipTable)
	{
		// 所有権を渡す、所有者を指す、借りた参照、受け取らない戻り値
		const std::vector<std::vector<std::string>> values = {
			{ "new()", "$x", "$make()", "q.$create()", "if (b) $x else new()", "if (b) { const $t: M = new(); $t } else { $make() }", "($x)" },
			{ "x", "q.item", "(x)", "if (b) x else q.item" },
			{ "y", "peek(x)", "if (b) y else x" },
			{ "make()", "q.create()" },
		};
		const auto check = [&](const std::vector<std::string>& expected, const std::string& before, const std::string& after, bool isReturn = false) {
			for (size_t kind = 0; kind < values.size(); ++kind) {
				for (const std::string& value : values[kind]) {
					const std::string source = "package p; public class M { } public class Q { public prop $item: M = new(); public method $create(): M { new() } }\n"
						"public func $make(): M { new() } public func peek(m: M): M { m } public func take($m: M) { } public func borrow(m: M) { }\n"
						"public func " + std::string(isReturn ? "$" : "") + "f($x: M, y: M, q: Q, b: bool)" + (isReturn ? ": M" : "") + " { var $z: M = new(); var w: M = y;\n" + before + value + after + "\n}";
					const std::string codes = Analysis({ source }).codes();
					const std::string wanted = expected[kind].empty() ? "" : expected[kind] + "@4";
					Assert::AreEqual(wanted, codes.substr(0, codes.find(' ')), std::wstring(source.begin(), source.end()).c_str());
				}
			}
		};
		// 所有者で受け取る
		check({ "", "30041", "3003e", "3003d" }, "const $a: M = ", ";");
		check({ "", "30041", "3003e", "3003d" }, "z = ", ";");
		check({ "", "30042", "3003e", "3003d" }, "take(", ");");
		check({ "", "30047", "3003e", "3003d" }, "return ", ";", true);
		check({ "", "30047", "3003e", "3003d" }, "", "", true);
		// 所有者でない変数で受け取る
		check({ "3003b", "", "", "3003d" }, "const a: M = ", ";");
		check({ "3003b", "", "", "3003d" }, "w = ", ";");
		check({ "3003b", "", "", "" }, "borrow(", ");");
		for (const std::string value : { "new()", "$x", "$make()", "($x)", "x", "y", "make()", "q.create()" }) {
			const bool isMove = value == "new()" || value.find('$') != std::string::npos;
			assertCodes(isMove ? "3003b@2" : "", "package p; public class M { } public class Q { public method $create(): M { new() } } public func $make(): M { new() } public func f($x: M, y: M, q: Q) {\n" + value + "; }");
		}
	}

	/// <summary>$ の位置と、所有権を移せない場所。</summary>
	TEST_METHOD(Moves)
	{
		const auto check = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; public class M { public prop $next: M2 = new(); public method $make(): M { new() } public method use() { } } public class M2 { }\n"
				"public func $make(): M { new() } public func peek(m: M): M { m } public func take($m: M) { } public func take2($m: M2) { } public func swap(a: M, $b: M) { }\n"
				"public func f($x: M, y: M, n: int32) { var $z: M = new();\n" + std::string(body) + "\n}");
		};
		check("3003d@4 3003d@5", "const $a: M = $x.make();\nconst $b: M = $p.make();");
		check("", "const $a: M = x.$make(); const $b: M = p.$make();");
		check("3003e@4 3003e@5", "take($y);\ntake($peek(x));");
		check("3003f@4", "z = $z;");
		check("3003c@4", "take2(x.$next);");
		check("30060@4", "$n;");
		check("3003b@4 3003b@5", "$make();\n$x;");
		// 移した後の使用
		check("30040@4 30040@5 30040@6", "take($x); x.use();\nx = new();\ntake($x);");
		check("30040@4", "z = $x; const a: M = x;");
		check("30040@4", "take($x); swap(z, $x);");
		// 仕様の例：自分自身を所有させる代入
		assertCodes("3003f@1", "package p; public class N { public prop $child: N; public N($c: N) { child = $c; } } public func f($x: N) { x.child = $x; }");
		// プロパティからの移動は、デストラクタの中だけ
		assertCodes("3003c@3 30040@5", "package p; public class M { } public func take($m: M) { }\npublic class C { private prop $m: M = new(); public method f() {\ntake($m); }\npublic ~C() { take($m);\ntake($m); } }");
		assertCodes("", "package p; public class M { } public func take($m: M) { }\npublic class C { private prop $m: M = new(); private prop $n: M = new(); public ~C() { take($m); take(this.$n); } }");
		// 有効範囲を抜ける所有者
		assertCodes("3005f@1 30047@2", "package p; public class M { } public func f(): M { const $a: M = new(); a }\npublic func $g(): M { const $a: M = new(); return a; }");
		assertCodes("3005f@1", "package p; public class M { } public func f(m: M, b: bool) { const a: M = if (b) { const $t: M = new(); t } else m; }");
	}

	/// <summary>分岐と繰り返しの中での移動（class.md の「4.6 オブジェクトの所有権」の例を含む）。</summary>
	TEST_METHOD(Flow)
	{
		const auto check = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; public class M { public method g() { } public prop n: int32 = 0; } public func take($m: M) { } public func test($m: M): bool { true }\n"
				"public func f(a: int32, $ex: M) { var $xx: M = new();\n" + std::string(body) + "\n}");
		};
		check("30040@4", "if (a > 0) { xx = $ex; } else { ex.g(); }\nex.g();");
		check("30040@4", "if (a > 0) { xx = $ex; }\nex.g();");
		check("30040@4", "if (a > 0) { } else if (a < 0) { xx = $ex; } else { }\nex.g();");
		check("", "if (a > 0) { xx = $ex; return; }\nex.g();");
		check("", "if (a > 0) { take($ex); } else { take($ex); }");
		check("30040@4", "if (test($ex)) { }\nex.g();");
		check("30040@4", "a > 0 && test($ex);\nex.g();");
		check("30040@3", "test($ex) || ex.n == 0;");
		check("30040@3", "a == 0 || test($ex) && ex.n == 0;");
		// 繰り返し
		check("30040@4", "var i = 0; loop { if (i >= a) { xx = $ex; break; } ex.g(); ++i; }\nex.g();");
		check("30043@3", "for (var i: int32 = 0; i < a; ++i) { xx = $ex; }");
		check("", "for (var i: int32 = 0; i < a; ++i) { var $tmp: M = new(); xx = $tmp; }");
		check("30043@4", "while (a > 0) {\nif (a > 1) { take($ex); continue; } }");
		check("30043@4", "while (a > 0) { loop {\ntake($ex); break; } }");
		check("", "while (a > 0) { loop { take($ex); return; } }");
		check("30043@3", "while (test($ex)) { }");
		check("30043@4", "for (;;\ntest($ex)) { }");
		// 移す箇所を報告した場合は、その後での使用を重ねて報告しない
		check("30043@4", "loop {\ntake($ex); if (a > 0) { break; } }\nex.g();");
		check("", "loop { if (a > 0) { take($ex); break; } else { return; } }");
		// 到達しない場所では報告しない
		check("", "take($ex); return;");
	}

	/// <summary>多数の分岐と、深い繰り返しがあっても、短い時間で終わること。</summary>
	TEST_METHOD(LargeFlow)
	{
		std::string source = "package p; public class M { } public func take($m: M) { } public func f(n: int32) {\n";
		std::string moves;
		for (int i = 0; i < 300; ++i) source += "const $v" + std::to_string(i) + ": M = new(); ";
		for (int i = 0; i < 300; ++i) moves += (i % 50 == 0 ? "if" : " else if") + std::string(" (n == ") + std::to_string(i) + ") { take($v" + std::to_string(i) + "); }";
		source += "\n" + moves + "\n";
		std::string nested = "if (n == 1) { take($last); return; }";
		for (int i = 0; i < 25; ++i) nested = "loop { if (n > 0) { " + nested + " } else { break; } }";
		source += "const $last: M = new(); " + nested + "\ntake($v299); }";
		Assert::AreEqual(std::string("30040@5"), Analysis({ source }).codes());
	}

	/// <summary>アクセス修飾子の表（syntax.md の「7.1 参照できる範囲」）のうち、継承しない列。</summary>
	TEST_METHOD(AccessModifiers)
	{
		const std::vector<std::string> modifiers = { "public", "publicted", "internal", "protected", "intected", "instance", "inside", "private", "owner" };
		// 自クラス直接、自クラス x.、無関係・同一単位、無関係・別単位
		const std::vector<std::string> table = { "oooo", "ooox", "ooox", "ooxx", "ooxx", "oxxx", "oxxx", "ooxx", "oxxx" };
		for (size_t i = 0; i < modifiers.size(); ++i) {
			const std::string& modifier = modifiers[i];
			const auto expected = [&](size_t column) { return std::string(table[i][column] == 'o' ? "" : "30009@2 30009@3 30009@4"); };
			const std::string declaration = "package p; public class C { " + modifier + " prop x: int32 = 0; " + modifier + " method m() { } "
				+ modifier + " prop a: int32 { get { 1 } set { } } ";
			const std::wstring name(modifier.begin(), modifier.end());
			Assert::AreEqual(expected(0), Analysis({ declaration + "public method t() {\nx = 1;\nm();\nthis.a = 1; } }" }).codes(), name.c_str());
			Assert::AreEqual(expected(1), Analysis({ declaration + "public method t(o: C) {\no.x = 1;\no.m();\no.a = 1; } }" }).codes(), name.c_str());
			Assert::AreEqual(expected(2), Analysis({ declaration + "} public func t(o: C) {\no.x = 1;\no.m();\no.a = 1; }" }).codes(), name.c_str());

			const uint8_t visibility = static_cast<uint8_t>(std::vector<int>{ 1, 2, 3, 4, 5, 6, 7, 8, 9 }[i]);
			const std::string library = metadataOf({ packageRecord("q"), classRecord(0, 1, "C", 16,
				{ { "x", visibility, "int32", 0, visibility, 8 }, { "a", visibility, "int32", 24, visibility, 0 } }, { { 1, {} } }, { { "m", visibility, 0, {}, "" } }) });
			Assert::AreEqual(expected(3), Analysis({ "package p; using q; public func t(o: C) {\no.x = 1;\no.m();\no.a = 1; }" }, {}, { library }).codes(), name.c_str());
			// コンストラクタは、x. によるアクセスとして調べる
			const std::string constructor = "package p; public class C { " + modifier + " C() { }\npublic func t() { const $o: C = new(); }\n} public func t() { const $o: C = new(); }";
			Assert::AreEqual(std::string(table[i][1] == 'o' ? "" : "30009@2 ") + (table[i][2] == 'o' ? "" : "30009@3"), Analysis({ constructor }).codes(), name.c_str());
		}
		// 派生・同一単位 直接、派生・同一単位 x.、派生・別単位 直接、派生・別単位 x.
		const std::vector<std::string> derivedTable = { "oooo", "oooo", "ooxx", "oooo", "ooxx", "oxox", "oxxx", "xxxx", "xxxx" };
		for (size_t i = 0; i < modifiers.size(); ++i) {
			const std::string& modifier = modifiers[i];
			const std::wstring name(modifier.begin(), modifier.end());
			const uint8_t visibility = static_cast<uint8_t>(i + 1);
			const std::string library = metadataOf({ packageRecord("q"), classRecord(0, 1, "C", 16,
				{ { "x", visibility, "int32", 0, visibility, 8 }, { "a", visibility, "int32", 24, visibility, 0 }, { "s", visibility, "int32", 2, visibility, 0 } },
				{ { visibility, {} } }, { { "m", visibility, 0, {}, "" } }) });
			const std::string base = "package q; public class C { " + modifier + " C() { } " + modifier + " prop x: int32 = 0; " + modifier + " method m() { } "
				+ modifier + " prop a: int32 { get { 1 } set { } } " + modifier + " static prop s: int32 = 0; }";
			for (const bool isSameUnit : { true, false }) {
				const auto codes = [&](const std::string& members) {
					const std::string source = "package p; using q; public class E { } public class D: C {" + members + "} public class F: D { }";
					return isSameUnit ? Analysis({ source, base }).codes() : Analysis({ source }, {}, { library }).codes();
				};
				const auto expected = [&](bool isAllowed) { return std::string(isAllowed ? "" : "30009@3 30009@4 30009@5 30009@6"); };
				const bool isDirect = derivedTable[i][isSameUnit ? 0 : 2] == 'o';
				const bool isThrough = derivedTable[i][isSameUnit ? 1 : 3] == 'o';
				const bool isUnrelated = table[i][isSameUnit ? 2 : 3] == 'o';
				// コンストラクタを使えない場合は、それも報告する。省略した base() も、自己アクセスとして調べる
				const std::string constructor = isDirect ? "" : "30009@2 ";
				const auto both = [&](const std::string& rest) { return rest.empty() ? constructor.substr(0, constructor.empty() ? 0 : 7) : constructor + rest; };
				const std::string implicit = "\npublic D() { } ";
				Assert::AreEqual(both(expected(isDirect)), codes(implicit + "public method t() {\nx = 1;\nm();\nthis.a = 1;\ns = 1; }"), name.c_str());
				Assert::AreEqual(both(expected(isThrough)), codes(implicit + "public method t(o: D) {\no.x = 1;\no.m();\no.a = 1;\nD.s = 1; }"), name.c_str());
				Assert::AreEqual(both(expected(isThrough)), codes(implicit + "public method t(o: F) {\no.x = 1;\no.m();\no.a = 1;\nF.s = 1; }"), name.c_str());
				Assert::AreEqual(both(expected(isUnrelated)), codes(implicit + "public method t(o: C) {\no.x = 1;\no.m();\no.a = 1;\nC.s = 1; }"), name.c_str());
				Assert::AreEqual(both(""), codes(" public D()\n: base() { }"), name.c_str());
				// 参照できる場合だけ、同じ名前のメンバーを宣言できない
				Assert::AreEqual(both(isDirect ? "30051@3 30051@4" : ""), codes(implicit + "\npublic func x() { }\nprivate prop m: int8 = 0i8;"), name.c_str());
			}
		}
		// set だけが使えない場合
		assertCodes("30009@3", "package p; public class C { public prop a: int32 { get { 1 } private set { } } } public func f(o: C) {\no.a;\no.a = 1; }");
	}

	/// <summary>継承元の指定と、メンバーの名前の検査。</summary>
	TEST_METHOD(Inheritance)
	{
		assertCodes("", "package p; public class C: B { } public class B: A { } public class A { }");
		// 継承元の指定
		assertCodes("30006@2 30006@3 30006@4 3004e@5", "package p; public struct S { x: int8; } public enum E { X } public class A { } public class B { }\n"
			"public class C1: S { }\npublic class C2: int32 { }\npublic class C3: Unknown { }\npublic class C4: A, B { }");
		assertCodes("3005b@2", "package p; internal class A { } internal class I: A { }\npublic class B: A { }");
		// 循環は 1 回だけ報告する
		assertCodes("30056@1", "package p; public class A: A { public prop x: int8 = 0i8; public method f() { x; } }");
		assertCodes("30056@3", "package p;\npublic class A: B { }\npublic class B: A { }\npublic class D: A { }");
		// 同じ名前のメンバー。何段離れていても、種類や引数が違っても使えない
		assertCodes("30051@3 30051@4 30051@5", "package p; public class A { public prop x: int8 = 0i8; public method m() { } public static prop s: int8 = 0i8; private prop h: int8 = 0i8; }\n"
			"public class B: A { public prop h: int32 = 0; } public class C: B {\npublic method x() { }\npublic func m(n: int32) { }\npublic prop s: int8 = 0i8;\npublic prop y: int8 = 0i8; }");
		// 修飾なしの名前は、基底クラスのメンバー、パッケージの定義の順に探す
		assertCodes("3000d@3", "package p; public func g(n: int32) { } public func h() { } public class A { public method g() { } public static prop s: int32 = 0; }\n"
			"public class B: A { public method t(x: B) { g(); h(); s = 1; B.s = 2; this.g(); x.g(); take(this); take(x); } } public func take(a: A) { }\n"
			"public func u(a: A) { v(a); } public func v(b: B) { }");
		// 参照できないメンバーも、パッケージの定義より先に見つかる
		assertCodes("30009@2", "package p; public func g() { } public class A { private method g() { } } public class B: A { public method t() {\ng(); } }");

		// 多数のクラスが連なっていても、再帰が深くならないこと
		std::string source = "package p; public class C0 { public prop first: int32 = 1; }\n";
		for (int i = 1; i < 3000; ++i) source += "public class C" + std::to_string(i) + ": C" + std::to_string(i - 1) + " { }\n";
		assertCodes("", source + "public func f(c: C2999): C0 { c.first; c }");
	}

	/// <summary>派生クラスから基底クラスへの変換。</summary>
	TEST_METHOD(BaseConversion)
	{
		const auto check = [](std::string_view expected, const std::string& body) {
			assertCodes(expected, "package p; public class A { public prop $next: A; public A($a: A) { next = $a; } }\n"
				"public class B: A { public B($a: A): base($a) { } } public class C: A { public C($a: A): base($a) { } }\n"
				"public func take($a: A) { } public func borrow(a: A) { } public func $make(): B { loop { } } public func pick(): bool { true }\n"
				"public func f(a: A, b: B, c: C, $x: B, $y: C) {\n" + body + "\n}");
		};
		check("", "var v: A = b; v = c; borrow(b); take($x); a.next = $y; const $m: A = $make(); const w = cast<A>(b);");
		check("40001@5", "const v: A = if (pick()) a else b;"); // 型を揃えたことの警告
		check("3000c@5 3000d@6 30028@7", "var v: B = a;\nborrowB(a);\ncast<B>(a); } public func borrowB(b: B) {");
		check("3005a@5 3001a@6", "a == b;\nb == c;");
		// 所有権の誤りは、変換しても同じように報告する
		check("30041@5 30042@6 3003e@7", "const $m: A = x;\ntake(y);\ntake(b);");
		check("3003d@5", "const m = cast<A>(make());");
		assertCodes("3005f@2", "package p; public class A { } public class B: A { } public func f(): A { const $b: B = new();\ncast<A>(b) }");
	}

	/// <summary>基底クラスのコンストラクタの呼び出しと、派生クラスの初期化の検査。</summary>
	TEST_METHOD(BaseConstructors)
	{
		const std::string bases = "package p; public class N { } public class Z { public Z() { } } public class I { public I(n: int32) { } public I(a: N, b: N) { } }\n";
		assertCodes("", bases + "public class A: N { } public class B: N { public B(): base() { } } public class C: Z { } public class D: I { public D(n: int32): base(n) { } }");
		// 省略した base() と、受け付けない引数
		assertCodes("30053@2 30053@3 30053@4 30053@5", bases + "public class A: I { }\npublic class B: I { public B() { } }\n"
			"public class C: I { public C(): base(true) { } }\npublic class D: N { public D(): base(1) { } }");
		assertCodes("30053@2", bases + "public class A { public A(): base() { } }");
		assertCodes("30006@2", bases + "public class A: Unknown { public A(): base(1) { } }");
		// 選び方は new() と同じ
		assertCodes("30061@3", "package p; public class A { public A(x: int64) { } public A(x: double) { } public A(x: int8) { } }\n"
			"public class B: A { public B(): base(1i8) { } }\npublic class C: A { public C(): base(1i16) { } }");
		// 引数の式で使えるもの
		const std::string owner = "package p; public class A { public prop q: int32 = 0; public A(n: int32) { } public method m(): int32 { 1 } }\n"
			"public class B: A { public prop x: int32 = 0; public static prop s: int32 = 0; public func f(): int32 { 1 } public method g(): int32 { 1 }\npublic B(n: int32)";
		assertCodes("", owner + ": base(n + s + f() + B.s + (if (n == 1) { const k = n; k } else 2)) { const k = 1; } }");
		for (const char* argument : { "x", "g()", "this.x", "q", "m()" }) assertCodes("3005e@3", owner + ": base(" + argument + ") { } }");
		// 引数で移した所有権
		assertCodes("30040@3", "package p; public class A { public A($a: N) { } } public class N { }\npublic class B: A { public B($n: N): base($n) {\nn; } }");
		assertCodes("30042@2", "package p; public class A { public A($a: N) { } } public class N { }\npublic class B: A { public B($n: N): base(n) { } }");

		// 基底クラスのプロパティは初期化済み。readonly の代入と所有権の移動は、宣言したクラスだけ
		const std::string base = "package p; public class T { } public class A { public prop x: int32; public readonly prop r: int32; public prop $t: T = new(); public A() { x = 1; r = 1; } public method m() { } }\n";
		assertCodes("", base + "public class B: A { public prop y: int32; public B() { y = x + r; x = 2; t = new(); m(); } }");
		assertCodes("30036@2 30035@3 3005d@4", base + "public class B: A { public prop y: int32; public B() {\nr = 2;\nm(); } }");
		assertCodes("3003c@3", base + "public class B: A { public ~B() {\ntake($t); } } public func take($t: T) { }");
	}

	/// <summary>継承したクラスのノード。</summary>
	TEST_METHOD(InheritanceNodes)
	{
		const Analysis analysis({ "package p; public class A { public A(n: int32) { } } public class B: A { public B(): base(1) { } } public class C { } public class D: C { public D(): base() { } } public func f(b: B): A { b }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const base = root->getChild(1);
		const yca::INode* const derived = root->getChild(2);
		Assert::IsTrue(derived->getChild(0)->getKind() == yca::NodeKind::BaseList && derived->getChild(0)->getChildCount() == 1);
		Assert::IsTrue(derived->getChild(0)->getChild(0)->getType() == yca::ValueType::Class && derived->getChild(0)->getChild(0)->getTypeDeclaration() == base);
		const yca::INode* const initializer = derived->getChild(1)->getChild(1);
		Assert::IsTrue(initializer->getKind() == yca::NodeKind::BaseInitializer && initializer->getDeclaration() == base->getChild(1));
		Assert::IsTrue(!root->getChild(4)->getChild(1)->getChild(1)->getDeclaration()); // 省略したコンストラクタ
		const yca::INode* const value = root->getChild(5)->getChild(2)->getChild(0);
		Assert::IsTrue(value->getTypeDeclaration() == derived && value->getConvertedType() == yca::ValueType::Class && value->getConvertedTypeDeclaration() == base);
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Keyword), static_cast<uint32_t>(analysis.token("base", 0).kind));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Class), static_cast<uint32_t>(analysis.token("A", 2).kind));
	}

	/// <summary>参照する DLL のクラスの継承と、別々に作り直した DLL の組み合わせ。</summary>
	TEST_METHOD(InheritanceReferences)
	{
		const std::vector<ConstructorItem> constructors = { { 1, {} } };
		const auto baseOf = [&](uint32_t size, std::string_view base = {}) {
			return metadataOf({ packageRecord("a"), externalRecord("1.dll", "b", "B"), classRecord(0, 1, "A", size, { { "x", 1, "int32", 0, 1, 8 } }, constructors, { { "m", 1, 0, {}, "" } }, base) });
		};
		const std::string derived = metadataOf({ packageRecord("b"), externalRecord("0.dll", "a", "A"),
			classRecord(0, 1, "B", 24, { { "y", 1, "int32", 0, 1, 16 } }, constructors, {}, "a.A"), functionRecord(0, 1, "own", {}, "") });
		const std::string source = "package p; using a; using b; public class C: B { public C() { x = y; m(); } }\npublic func f(b: B): A { b.m(); b }";
		Assert::AreEqual(std::string(), Analysis({ source }, {}, { baseOf(16), derived }).codes());
		// 継承元のある DLL を参照していない場合は、継承したクラスを使えない
		const std::string user = "package p; using b; public func g() { own(); }\npublic func f(\nb: B) { }";
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { metadataOf({ packageRecord("c") }), derived }).codes());
		// 継承元の大きさが変わった場合、循環している場合、クラスではなくなった場合
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { baseOf(24), derived }).codes());
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { baseOf(32), derived }).codes());
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { baseOf(16, "b.B"), derived }).codes());
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { metadataOf({ packageRecord("a"), structRecord(0, 1, "A", "", { { "x", "int8" } }) }), derived }).codes());
	}

	/// <summary>メンバーのトークンの種類。</summary>
	TEST_METHOD(Tokens)
	{
		const Analysis analysis({ "package p; public class C { public readonly prop x: int32; public static prop s: int32 = 0; public C() { x = 1; } "
			"public method m() { x; s; this.m(); f(); } public func f() { } public prop a: C { get { this } set { value; } } }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const auto check = [&](std::string_view text, size_t occurrence, yca::TokenKind kind, uint32_t modifiers) {
			const yca::Token token = analysis.token(text, occurrence);
			Assert::AreEqual(static_cast<uint32_t>(kind), static_cast<uint32_t>(token.kind), std::wstring(text.begin(), text.end()).c_str());
			Assert::AreEqual(modifiers, token.modifiers, std::wstring(text.begin(), text.end()).c_str());
		};
		check("C", 0, yca::TokenKind::Class, yca::TokenModifierDeclaration);
		check("x", 0, yca::TokenKind::Property, yca::TokenModifierDeclaration | yca::TokenModifierReadonly);
		check("s", 0, yca::TokenKind::Property, yca::TokenModifierDeclaration | yca::TokenModifierStatic);
		check("x", 2, yca::TokenKind::Property, yca::TokenModifierReadonly);
		check("s", 1, yca::TokenKind::Property, yca::TokenModifierStatic);
		check("m", 0, yca::TokenKind::Method, yca::TokenModifierDeclaration);
		check("m", 1, yca::TokenKind::Method, 0);
		check("f", 0, yca::TokenKind::Function, 0);
		check("this", 0, yca::TokenKind::Keyword, 0);
		check("get", 0, yca::TokenKind::Keyword, 0);
		check("set", 0, yca::TokenKind::Keyword, 0);
		check("value", 0, yca::TokenKind::Parameter, 0);
	}

	/// <summary>公開 API で、クラスの宣言と使用箇所を読めること。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis analysis({ "package p; public class C { public prop $o: C; private static prop s: int32 = 0; public C($c: C) { o = $c; } } public func $f($x: C): C { new($x) }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const node = root->getChild(1);
		Assert::IsTrue(node->getKind() == yca::NodeKind::Class && textOf(node) == "C" && node->getAccess() == yca::Access::Public && !node->getChild(0));
		const yca::INode* const property = node->getChild(1);
		Assert::IsTrue(property->getKind() == yca::NodeKind::Property && property->getType() == yca::ValueType::Class && property->getTypeDeclaration() == node);
		Assert::AreEqual(static_cast<uint32_t>(yca::NodeFlagOwner), property->getFlags());
		Assert::AreEqual(static_cast<uint32_t>(yca::NodeFlagStatic), node->getChild(2)->getFlags());
		Assert::IsTrue(node->getChild(2)->getAccess() == yca::Access::Private);
		const yca::INode* const function = root->getChild(2);
		Assert::AreEqual(static_cast<uint32_t>(yca::NodeFlagOwner), function->getFlags());
		const yca::INode* const creation = function->getChild(2)->getChild(0);
		Assert::IsTrue(creation->getKind() == yca::NodeKind::New && creation->getTypeDeclaration() == node && creation->getDeclaration() == node->getChild(3));
		Assert::IsTrue(creation->getChild(0)->getKind() == yca::NodeKind::Move && creation->getChild(0)->getChild(0)->getDeclaration() == function->getChild(0)->getChild(0));
	}

	/// <summary>クラスのメタデータを読み、参照していない DLL の型を使うメンバーだけを使えないものとすること。</summary>
	TEST_METHOD(References)
	{
		const std::string library = metadataOf({ packageRecord("q"), externalRecord("other.dll", "o", "X"),
			classRecord(0, 1, "C", 32, { { "x", 1, "q.C", 1, 1, 8 }, { "s", 1, "int32", 2, 1, 0 }, { "e", 1, "o.X", 0, 1, 16 }, { "last", 8, "q.H", 1, 8, 24 } },
				{ { 1, {} }, { 1, { "o.X" } } }, { { "make", 1, 1, { "$q.C" }, "$q.C" }, { "use", 1, 0, { "o.X" }, "" } }),
			classRecord(0, 3, "H", 8, {}, { { 1, {} } }, {}) });
		const auto codes = [&](const std::string& body) { return Analysis({ "package p; using q; public func f(c: C) {\n" + body + "\n}" }, {}, { library }).codes(); };
		Assert::AreEqual(std::string(), codes("const $a: C = new(); c.x.x = C.$make($a); C.s += 1; C.make(new());"));
		Assert::AreEqual(std::string("3005c@2 3005c@3"), codes("c.e;\nc.use(1);"));
		Assert::AreEqual(std::string("30040@2"), codes("const $a: C = new(); c.x = $a; a.x;"));
		Assert::AreEqual(std::string("30009@2"), codes("c.last;"));
		Assert::AreEqual(std::string("30009@2"), Analysis({ "package p; using q; public func f(\nh: H) { }" }, {}, { library }).codes());

		// 参照する DLL の「所有者の型」が、クラスではなくなっている場合
		const std::string other = metadataOf({ packageRecord("o"), structRecord(0, 1, "X", "", { { "x", "int8" } }) });
		const std::string owner = metadataOf({ packageRecord("q"), externalRecord("0.dll", "o", "X"),
			classRecord(0, 1, "C", 8, {}, { { 1, {} } }, { { "make", 1, 1, {}, "$o.X" } }) });
		Assert::AreEqual(std::string("3005c@2"), Analysis({ "package p; using q; public func f() {\nC.make(); }" }, {}, { other, owner }).codes());
	}

	/// <summary>クラスの壊れたメタデータを拒否すること。</summary>
	TEST_METHOD(InvalidMetadata)
	{
		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		const std::string package = packageRecord("p");
		const std::string structure = structRecord(0, 1, "S", "", { { "x", "int8" } });
		const std::vector<ConstructorItem> constructors = { { 1, {} } };
		const auto properties = [&](const std::vector<PropertyItem>& items, uint32_t size = 32) {
			return metadataOf({ package, structure, classRecord(0, 1, "D", 8, {}, constructors, {}), classRecord(0, 3, "H", 8, {}, constructors, {}), classRecord(0, 1, "C", size, items, constructors, {}) });
		};
		const auto methods = [&](const std::vector<ConstructorItem>& items, const std::vector<MethodItem>& methodItems) {
			return metadataOf({ package, classRecord(0, 3, "H", 8, {}, constructors, {}), classRecord(0, 1, "C", 16, { { "x", 1, "int8", 0, 1, 8 } }, items, methodItems) });
		};

		const std::string valid = metadataOf({ package, externalRecord("b.dll", "q", "X"), structure,
			classRecord(0, 1, "C", 48, { { "a", 1, "int8", 0, 1, 8 }, { "b", 9, "p.C", 1, 9, 16 }, { "s", 2, "p.S", 2, 2, 0 }, { "r", 1, "int32", 4, 1, 24 }, { "acc", 1, "p.C", 24, 8, 0 }, { "x", 1, "q.X", 0, 1, 28 }, { "e", 1, "p.S", 0, 1, 29 }, { "l", 1, "double", 0, 1, 40 } },
				{ { 1, { "int8", "$p.C" } }, { 8, {} } }, { { "m", 1, 0, { "$p.C", "p.C" }, "$p.C" }, { "f", 3, 1, {}, "p.C" } }),
			classRecord(0, 1, "E", 56, { { "z", 1, "int8", 0, 1, 48 } }, constructors, {}, "p.C"),
			functionRecord(0, 1, "f", { "p.C" }, "p.C") });
		check(yca::Status::Ok, valid);
		for (size_t length = 0; length < valid.size(); ++length) {
			std::string cut = valid.substr(0, length);
			check(yca::Status::InvalidMetadata, cut);
			if (length < 24) continue;
			cut.replace(12, 4, little(static_cast<uint32_t>(length)));
			check(yca::Status::InvalidMetadata, cut);
		}
		// どのバイトが変わっていても、異常終了しないこと
		for (size_t i = 0; i < valid.size(); ++i) {
			for (const char mask : { '\xFF', '\x01', '\x02' }) {
				std::string broken = valid;
				broken[i] ^= mask;
				addReference(*analyzer, "a.dll", broken);
			}
		}

		check(yca::Status::Ok, properties({}, 8));
		for (const uint32_t size : { 0u, 4u, 9u, 0x80000000u }) check(yca::Status::InvalidMetadata, properties({}, size));
		// 位置
		check(yca::Status::Ok, properties({ { "a", 1, "int64", 0, 1, 24 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int64", 0, 1, 0 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int64", 0, 1, 12 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int64", 0, 1, 32 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int64", 0, 1, UINT32_MAX - 7 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int64", 0, 1, 8 }, { "b", 1, "int32", 0, 1, 12 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "p.S", 0, 1, 8 }, { "b", 1, "p.S", 0, 1, 8 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int32", 2, 1, 8 } })); // 静的プロパティの位置は 0
		// 修飾、型、名前
		for (const uint8_t flags : { 1, 16, 20, 28, 64, 255 }) check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int32", flags, 1, static_cast<uint32_t>(flags & 10 ? 0 : 8) } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "p.D", 0, 1, 8 } })); // 所有者ではない
		for (const uint8_t flags : { 3, 5, 9 }) check(yca::Status::InvalidMetadata, properties({ { "a", 1, "p.D", flags, 1, static_cast<uint32_t>(flags & 10 ? 0 : 8) } }));
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "int8", 0, 1, 8 }, { "a", 1, "int8", 0, 1, 9 } }));
		for (const uint8_t visibility : { 0, 10, 255 }) check(yca::Status::InvalidMetadata, properties({ { "a", visibility, "int8", 0, 1, 8 } }));
		check(yca::Status::InvalidMetadata, properties({ { "a.b", 1, "int8", 0, 1, 8 } }));
		// public なクラスの外から見えるメンバーが、internal な型を使う場合
		check(yca::Status::InvalidMetadata, properties({ { "a", 1, "p.H", 1, 1, 8 } }));
		check(yca::Status::Ok, properties({ { "a", 3, "p.H", 1, 3, 8 } }));
		check(yca::Status::InvalidMetadata, methods(constructors, { { "m", 6, 0, { "p.H" }, "" } }));
		check(yca::Status::InvalidMetadata, methods(constructors, { { "m", 2, 0, {}, "p.H" } }));
		check(yca::Status::InvalidMetadata, methods({ { 1, { "p.H" } } }, {}));
		check(yca::Status::Ok, methods({ { 8, { "p.H" } } }, { { "m", 5, 0, { "p.H" }, "p.H" } }));
		// コンストラクタとメソッド
		check(yca::Status::InvalidMetadata, methods({}, {}));
		check(yca::Status::InvalidMetadata, methods({ { 1, { "p.C" } }, { 8, { "$p.C" } } }, {}));
		check(yca::Status::InvalidMetadata, methods(constructors, { { "x", 1, 0, {}, "" } }));
		check(yca::Status::InvalidMetadata, methods(constructors, { { "m", 1, 4, {}, "" } }));
		check(yca::Status::InvalidMetadata, methods(constructors, { { "m", 1, 0, { "$int32" }, "" } }));
		check(yca::Status::InvalidMetadata, methods(constructors, { { "m", 1, 0, {}, "$int32" } }));
		// 構造体のフィールドと、名前の重複
		check(yca::Status::InvalidMetadata, metadataOf({ package, classRecord(0, 1, "C", 8, {}, constructors, {}), structRecord(0, 1, "S", "", { { "c", "p.C" } }) }));
		check(yca::Status::InvalidMetadata, metadataOf({ package, structure, classRecord(0, 1, "S", 8, {}, constructors, {}) }));
		// 継承
		const auto derived = [&](std::string_view name, uint32_t size, const std::vector<PropertyItem>& items = {}, uint8_t visibility = 1) {
			return metadataOf({ package, structure, externalRecord("b.dll", "q", "X"), classRecord(0, visibility, "C", size, items, constructors, { { "m", 1, 0, {}, "" } }, name),
				classRecord(0, 1, "B", 24, { { "x", 1, "int8", 0, 1, 16 }, { "y", 8, "int8", 0, 1, 17 } }, constructors, { { "n", 9, 0, {}, "" } }), classRecord(0, 3, "H", 8, {}, constructors, {}) });
		};
		check(yca::Status::Ok, derived("p.B", 24));
		check(yca::Status::Ok, derived("p.B", 32, { { "z", 1, "int8", 0, 1, 24 }, { "s", 1, "int8", 2, 1, 0 } }));
		check(yca::Status::Ok, derived("p.B", 32, { { "y", 1, "int8", 0, 1, 24 }, { "n", 1, "int8", 0, 1, 25 } })); // 参照できないメンバーと同じ名前
		check(yca::Status::Ok, derived("q.X", 8));
		check(yca::Status::Ok, derived("p.H", 8, {}, 3));
		check(yca::Status::InvalidMetadata, derived("p.H", 8)); // public なクラスが internal なクラスを継承している
		check(yca::Status::InvalidMetadata, derived("p.B", 16));
		check(yca::Status::InvalidMetadata, derived("p.B", 32, { { "z", 1, "int8", 0, 1, 18 } }));
		check(yca::Status::InvalidMetadata, derived("p.B", 32, { { "x", 1, "int8", 0, 1, 24 } }));
		for (const char* name : { "p.S", "p.C", "p.Z", "int32" }) check(yca::Status::InvalidMetadata, derived(name, 32));
		check(yca::Status::InvalidMetadata, metadataOf({ package, classRecord(0, 1, "C", 8, {}, constructors, {}, "p.D"), classRecord(0, 1, "D", 8, {}, constructors, {}, "p.C") }));
	}

	/// <summary>インタフェースの宣言の構文。</summary>
	TEST_METHOD(InterfaceSyntax)
	{
		const auto check = [](std::string_view expected, std::string_view members) {
			assertCodes(expected, "package p; public class M { }\npublic interface I {\n" + std::string(members) + "\n}\npublic func after(i: I) { }");
		};
		check("", "");
		check("", "method f(); publicted method g($m: M, n: const int32): M; prop a: M; internal prop b: int8 { get; } protected prop c: int8 { get; set; } public method h();");
		check("2001a@3 2001a@4 2001a@5", "private method f();\nowner prop a: int8;\npublic prop b: int8 { get; intected set; }");
		// 本体、$、初期値、関数、コンストラクタは書けない
		check("20002@3 20003@4 20003@6 20002@7", "method f() { }\nmethod $g(): M;\nmethod ok();\nprop $a: M;\nprop b: int8 = 1i8;");
		check("20002@3 20002@4 20002@5", "func f();\nI();\nstatic prop s: int8;");
		check("20002@3 20002@4", "prop a: int8 { set; }\nprop b: int8 { get { } }");
		check("20001@3", "method f()\n");
		// 後ろのメンバーの解析を続ける
		assertCodes("20002@2 20002@4", "package p; public interface I {\nmethod f() { }\nmethod g();\nfunc h(); } public func t(i: I) { i.g(); }");
	}

	/// <summary>インタフェースの宣言の検査。</summary>
	TEST_METHOD(InterfaceDeclarations)
	{
		const std::string types = "package p; public struct S { x: int8; } public class A { } internal class H { } internal interface N { } public interface J { }\n";
		assertCodes("", types + "public interface I: J, L { method f(a: A, j: J): S; internal method h(h: H): N; } public interface L: J { } internal interface M: N { }");
		// 継承元
		assertCodes("30006@2 30006@3 30006@4 3005b@5", types + "public interface I1: A { }\npublic interface I2: J, S { }\npublic interface I3: Unknown { }\npublic interface I4: J, N { }");
		assertCodes("30056@1", "package p; public interface I: I { method f(); } public func f(i: I) { i.f(); }");
		assertCodes("30056@3 30056@5", "package p;\npublic interface I1: I2 { }\npublic interface I2: I1 { }\npublic interface I3: I1 { }\npublic interface I4: I3, I4 { }");
		assertCodes("30006@2 3004e@3 3005b@4", types + "public class C1: S, J { }\npublic class C2: J, A { }\npublic class C3: A, J, N { }");
		// メンバー
		assertCodes("30031@3 30032@4 3005b@5 3005b@6 30060@7", types + "public interface I { method f();\nprop f: int8;\nprop value: int8;\nmethod g(h: H);\npublicted prop h: N;\nmethod i($n: int32); }");
		assertCodes("30033@2", "package p; public interface I { internal prop a: int8 { get;\npublic set; } }");
		// インタフェースを使えない箇所
		assertCodes("3005a@2 30063@3 3000c@4 30064@5 30054@6 30034@7 30036@7", "package p; public interface I { } public class C: I { } public func f(i: I, c: C) {\ni == c;\nsizeof(I);\n"
			"const $n: I = new(); }\nimport \"a.dll\" { public func e(i: I); }\npublic struct S { i: I; }\npublic class D { public prop i: I; }");
	}

	/// <summary>インタフェースの実装の検査。</summary>
	TEST_METHOD(Implementations)
	{
		const std::string declarations = "package p; public class T { } public interface I {\n"
			"method m(a: int32, $t: T): T; internal method n(); prop x: int32; prop r: int32 { get; } prop s: int32 { get; internal set; } prop t: T { get; } }\n";
		// 1 つずつ置き換えて、誤りを確認する
		const std::vector<std::string> members = { "public method m(b: const int32, $u: T): T { t }", "internal method n() { }", "public prop x: int32 = 0;", "public readonly prop r: int32;",
			"public prop s: int32 { get { 1 } internal set { } }", "public prop $t: T = new();" };
		const auto check = [&](const std::string& expected, size_t index, const std::string& member) {
			std::string source = declarations + "public class C: I { public C() { }\n";
			for (size_t i = 0; i < members.size(); ++i) {
				if (i == 3 && index != 3) source += "public prop r: int32 = 0; ";
				else source += (i == index ? member : members[i]) + " ";
			}
			assertCodes(expected, source + "}");
		};
		check("", 0, members[0]);
		check("30044@3", 0, "");
		check("30044@4", 0, "public method m(b: int32, u: T): T { u }");
		check("30044@4", 0, "public method m(b: int64, $u: T): T { this.t }");
		check("30044@4", 0, "public method m(b: int32): T { t }");
		check("30044@4", 0, "public method m(b: int32, $u: T) { }");
		check("30044@4", 0, "public method $m(b: int32, $u: T): T { $u }");
		check("30044@4", 0, "public func m(b: int32, $u: T): T { loop { } }");
		check("30044@4", 0, "public prop m: int32 = 0;");
		check("30048@4", 0, "publicted method m(b: int32, $u: T): T { t }");
		check("30048@4", 1, "public method n() { }");
		check("3004f@3", 2, "");
		check("3004f@4", 2, "public prop x: int64 = 0i64;");
		check("3004f@4", 2, "internal prop x: int32 = 0;");
		check("3004f@4", 2, "public static prop x: int32 = 0;");
		check("3004f@4", 2, "public method x(): int32 { 0 }");
		check("3004f@4", 2, "public prop x: int32 { get { 0 } }");
		check("30050@4", 2, "public prop x: int32 { get { 0 } private set { } }");
		check("", 3, "public prop r: int32 { get { 0 } }");
		check("", 3, "public prop r: int32 { get { 0 } private set { } }");
		check("", 4, "public prop s: int32 { internal set { } get { 0 } }");
		check("30050@4", 4, "public prop s: int32 = 0;");
		check("", 5, "public prop t: T { get { x; loop { } } }");
		// 誤りのある型は、重ねて報告しない
		check("30006@4", 0, "public method m(b: int32, $u: Unknown): T { this.t }");
		assertCodes("30006@2", "package p; public interface I { method m(); }\npublic class C: Unknown, I { }");
		assertCodes("20016@2", "package p; public interface I { method m(); } public class C: I {\nmethod m() { } }");
		// 複数のインタフェースの同じ名前のメンバーは、1 つの実装で兼ねる
		const std::string interfaces = "package p; public interface A { method f(); prop x: int8 { get; } } public interface B: A { method f(); prop x: int8; } public interface D { method f(n: int8); }\n";
		assertCodes("", interfaces + "public class C: A, B { public method f() { } public prop x: int8 = 0i8; }");
		assertCodes("30044@2 30044@3", interfaces + "public class C1: B { public prop x: int8 = 0i8; }\npublic class C2: D { public method f() { } }");
		assertCodes("30044@3", interfaces + "public class C: A, D { public prop x: int8 = 0i8;\npublic method f() { } }");
		// 基底クラスから継承したメンバーによる実装
		const std::string inherited = "package p; public interface I { method f(); prop x: int8; }\n";
		assertCodes("", inherited + "public class A { public method f() { } public prop x: int8 = 0i8; } public class B: A, I { } public class C: B, I { }");
		assertCodes("3004f@3", inherited + "public class A { public method f() { } public readonly prop x: int8; public A() { x = 1i8; } }\npublic class B: A, I { }");
		assertCodes("30044@3", inherited + "public class A { private method f() { } public prop x: int8 = 0i8; }\npublic class B: A, I { }");
	}

	/// <summary>オーバーライドの検査。</summary>
	TEST_METHOD(Overrides)
	{
		const std::string declarations = "package p; public class T { } public interface I { method f(n: int32): int32; prop x: int32 { get; } prop y: T { get; } }\n"
			"public class A: I { public method f(n: int32): int32 { n } public prop x: int32 = 0; public prop $y: T = new(); public method plain() { } public prop own: int8 = 0i8; } public class B: A {\n";
		const auto check = [&](std::string_view expected, const std::string& members) { assertCodes(expected, declarations + members + " }"); };
		check("", "public override method f(m: int32): int32 { m } public override prop x: int32 { get { 1 } set { } } public override prop $y: T = new();");
		check("30066@3 30066@4", "public method f(n: int32): int32 { n }\npublic prop x: int32 = 0;");
		check("30066@3 30066@4", "public override method g() { }\npublic override prop z: int32 = 0;");
		check("3004d@3 3004d@4", "public override method plain() { }\npublic override prop own: int8 = 0i8;");
		check("30051@3", "public method plain() { }");
		check("30044@3", "public override method f(n: int64): int32 { 0 }");
		check("30048@3", "internal override method f(n: int32): int32 { 0 }");
		check("3004f@3 3004f@4", "public override prop x: int32 { get { 1 } }\npublic override prop y: T { get { loop { } } }");
		check("30050@3", "public override prop x: int32 { get { 1 } private set { } }");
		check("30066@3", "public prop z: int32 = 0; } public class C { public override method f() { }");
		// 何段離れていても、置き換えたものをさらに置き換えられる
		check("", "public prop z: int32 = 0; } public class C: B { public override method f(n: int32): int32 { 1 } } public class D: C, I { public override method f(n: int32): int32 { 2 }");
		// set を加えて置き換えたプロパティは、その派生クラスでも set が必要
		assertCodes("3004f@3", "package p; public interface I { prop x: int32 { get; } } public class A: I { public prop x: int32 { get { 1 } } }\n"
			"public class B: A { public override prop x: int32 { get { 1 } set { } } }\npublic class C: B { public override prop x: int32 { get { 1 } } }");
		// 継承したメンバーで実装したものは、インタフェースの実装として宣言されていないので、置き換えられない
		assertCodes("3004d@3", "package p; public interface I { method f(); } public class A { public method f() { } }\npublic class B: A, I { } public class C: B {\npublic override method f() { } }");
		// 継承元に誤りがある場合は、重ねて報告しない
		assertCodes("30006@2", "package p;\npublic class A: Unknown { public override method f() { } }");
	}

	/// <summary>インタフェースへの変換、メンバーの参照、所有権。</summary>
	TEST_METHOD(InterfaceUse)
	{
		const auto check = [](std::string_view expected, const std::string& body) {
			assertCodes(expected, "package p; public class T { public prop v: int8 = 0i8; } public struct S { a: int8; } public interface J { method j(); prop item: T; }\n"
				"public interface I: J { method i(): I; prop s: S; prop n: int32 { get; } internal method hidden(); protected method guarded(); prop closed: int8 { get; protected set; } }\n"
				"public class A: I { public method j() { } public prop $item: T = new(); public method i(): I { this } public prop s: S = { a = 0i8 }; public prop n: int32 = 0; internal method hidden() { }"
				" protected method guarded() { guarded(); } public prop closed: int8 { get { 1i8 } protected set { } } } public class B: A { } public interface Other { } public func pick(): bool { true }\n"
				"public func take($i: J) { } public func borrow(i: J) { } public func $make(): I { const $a: A = new(); $a }\n"
				"public func f(i: I, j: J, a: A, b: B, $x: A, $y: I, o: Other) {\n" + body + "\n}");
		};
		check("", "var v: J = a; v = i; v = b; borrow(a); borrow(i); take($x); take($y); const $m: J = $make(); cast<J>(i).j(); cast<I>(b).i().i().j(); i.item.v = 1i8; i.s = { a = 1i8 }; const c = i.s.a; i.hidden();");
		check("40001@6 40001@7", "const v: J = if (pick()) a else i;\nconst w = if (pick()) i else j;");
		check("3000c@6 3000d@7 30028@8 30028@9 30028@10", "var v: I = j;\nborrow(o);\ncast<A>(i);\ncast<I>(j);\ncast<Other>(a);");
		check("3005a@6 3005a@7 3001a@8", "i == i;\na == j;\ni == o;");
		// 所有権
		check("30041@6 30042@7 3003e@8 3003d@9 3003b@10 30040@11", "const $m: J = x;\ntake(y);\ntake(i);\nconst n: J = make();\nborrow($make());\ntake($x); x.j();");
		check("3003b@6", "$make();");
		check("3003e@6 3003e@7 3003e@8", "i.item = new();\nj.item = i.item;\nconst $z: J = $i;");
		check("", "a.item = new(); b.item = $a2(); } public func $a2(): T { new() } public func g() {");
		// メンバー
		check("30007@6 30007@7 30049@8 30009@9 30009@10 30015@11", "j.i();\ni.zzz;\ni.n = 1;\ni.guarded();\ni.closed = 1i8;\ni.s.a = 1i8;");
		// 値を保持するプロパティでも、インタフェースを実装している場合は、構造体のフィールドだけを変更できない
		check("30015@6 30015@7", "a.s.a = 1i8;\nb.s.a += 1i8;");
		assertCodes("30015@3 30015@3", "package p; public struct S { a: int8; } public interface I { prop s: S; }\n"
			"public class A: I { public prop s: S = { a = 0i8 }; public prop own: S = { a = 0i8 }; public A() { s.a = 1i8; this.s.a = 1i8; own.a = 1i8; } public ~A() { s.a = 2i8; }\n"
			"public method m() { s.a = 1i8; this.s.a = 1i8; own.a = 1i8; } }");
		// 値として書けない名前と、クラス名のような使い方
		check("30007@6 30007@7", "I;\nI.i();");
	}

	/// <summary>インタフェースのノードとトークン。</summary>
	TEST_METHOD(InterfaceNodes)
	{
		const Analysis analysis({ "package p; public interface J { } public interface I: J { method m(n: int8): J; prop x: int8; internal prop y: int8 { get; } } "
			"public class C: I { public method m(n: int8): J { this } public prop x: int8 = 0i8; internal prop y: int8 = 0i8; } public class D: C { public override prop x: int8 = 0i8; public override method m(n: int8): J { this } } "
			"public func f(c: C): I { c }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const base = root->getChild(1);
		const yca::INode* const node = root->getChild(2);
		const yca::INode* const owner = root->getChild(3);
		Assert::IsTrue(node->getKind() == yca::NodeKind::Interface && textOf(node) == "I" && node->getAccess() == yca::Access::Public && !base->getChild(0));
		Assert::IsTrue(node->getChild(0)->getKind() == yca::NodeKind::BaseList && node->getChild(0)->getChild(0)->getTypeDeclaration() == base);
		const yca::INode* const method = node->getChild(1);
		Assert::IsTrue(method->getKind() == yca::NodeKind::InterfaceMethod && method->getAccess() == yca::Access::Public && method->getChildCount() == 2
			&& method->getChild(1)->getType() == yca::ValueType::Interface && method->getChild(1)->getTypeDeclaration() == base);
		const yca::INode* const property = node->getChild(2);
		Assert::IsTrue(property->getKind() == yca::NodeKind::InterfaceProperty && property->getChildCount() == 4 && property->getChild(3)->getKind() == yca::NodeKind::Setter
			&& property->getChild(3)->getAccess() == yca::Access::Public && !property->getChild(3)->getChild(1));
		Assert::AreEqual(static_cast<uint32_t>(yca::NodeFlagAccessor), property->getFlags());
		Assert::IsTrue(node->getChild(3)->getAccess() == yca::Access::Internal && !node->getChild(3)->getChild(3));
		Assert::IsTrue(owner->getChild(0)->getChild(0)->getType() == yca::ValueType::Interface && owner->getChild(0)->getChild(0)->getTypeDeclaration() == node);
		Assert::AreEqual(static_cast<uint32_t>(yca::NodeFlagOverride), root->getChild(4)->getChild(1)->getFlags());
		Assert::AreEqual(static_cast<uint32_t>(yca::NodeFlagOverride), root->getChild(4)->getChild(2)->getFlags());
		const yca::INode* const value = root->getChild(5)->getChild(2)->getChild(0);
		Assert::IsTrue(value->getTypeDeclaration() == owner && value->getConvertedType() == yca::ValueType::Interface && value->getConvertedTypeDeclaration() == node);
		const auto kindAt = [&](std::string_view text, size_t occurrence) { return static_cast<uint32_t>(analysis.token(text, occurrence).kind); };
		for (size_t i = 0; i < 3; ++i) Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Interface), kindAt(i == 0 ? "J" : "I", i));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Method), kindAt("m", 0));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Property), kindAt("x", 0));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Keyword), kindAt("get", 0));
	}

	/// <summary>参照する DLL のインタフェースと実装、別々に作り直した DLL の組み合わせ。</summary>
	TEST_METHOD(InterfaceReferences)
	{
		const std::vector<ConstructorItem> constructors = { { 1, {} } };
		const PropertyItem required = { "x", 1, "int32", 24, 1, 0 };
		const PropertyItem stored = { "x", 1, "int32", 0, 1, 24 };
		const std::string standard = metadataOf({ packageRecord("a"), interfaceRecord(0, 1, "J", {}, {}, { { "j", 1, 0, { "int32" }, "" } }),
			interfaceRecord(0, 1, "I", { "a.J" }, { required }, { { "f", 1, 0, {}, "" }, { "secret", 3, 0, {}, "" } }) });
		const auto implementation = [&](const std::vector<PropertyItem>& properties, const std::vector<MethodItem>& methods, const std::vector<std::pair<std::string, uint32_t>>& interfaces = { { "a.I", 8 }, { "a.J", 16 } }) {
			return metadataOf({ packageRecord("b"), externalRecord("0.dll", "a", "I"), externalRecord("0.dll", "a", "J"),
				classRecord(0, 1, "B", 32, properties, constructors, methods, "", interfaces), functionRecord(0, 1, "own", {}, "") });
		};
		const std::vector<MethodItem> methods = { { "j", 1, 0, { "int32" }, "" }, { "f", 1, 0, {}, "" }, { "secret", 3, 0, {}, "" } };
		const std::string library = implementation({ stored }, methods);
		const std::string source = "package p; using a; using b; public class C: B { public override method f() { } public override prop x: int32 { get { 1 } set { } } }\n"
			"public class D: I { public method j(n: int32) { } public prop x: int32 = 0; public method f() { } internal method secret() { } }\n"
			"public func f(b: B, c: C): J { const i: I = b; i.x += 1; i.f(); i.j(1); b.f(); c }\npublic func g(i: I) {\ni.secret(); }";
		Assert::AreEqual(std::string("30009@5"), Analysis({ source }, {}, { standard, library }).codes());
		// 別の単位の internal なメンバーとは、同じ名前を使える
		Assert::AreEqual(std::string("30066@2"), Analysis({ "package p; using b; public class C: B {\npublic method f() { }\npublic prop secret: int8 = 0i8; }" }, {}, { standard, library }).codes());

		const std::string user = "package p; using b; public func g() { own(); }\npublic func f(\nb: B) { }";
		const auto isRejected = [&](const std::string& first, const std::string& second) {
			Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { first, second }).codes());
		};
		Assert::AreEqual(std::string(), Analysis({ user }, {}, { standard, library }).codes());
		isRejected(metadataOf({ packageRecord("c") }), library); // インタフェースのある DLL を参照していない
		// 実装が無いか、合わなくなった場合
		isRejected(standard, implementation({}, methods));
		isRejected(standard, implementation({ { "x", 1, "int64", 0, 1, 24 } }, methods));
		isRejected(standard, implementation({ { "x", 1, "int32", 8, 1, 0 } }, methods));
		isRejected(standard, implementation({ stored }, { methods[0], methods[2] }));
		isRejected(standard, implementation({ stored }, { methods[0], methods[1], { "secret", 1, 0, {}, "" } }));
		isRejected(standard, implementation({ stored }, { { "j", 1, 0, { "int32" }, "int32" }, methods[1], methods[2] }));
		isRejected(standard, implementation({ stored }, { { "j", 1, 1, { "int32" }, "" }, methods[1], methods[2] }));
		// 継承元のインタフェースの場所が無いか、重複している場合
		isRejected(standard, implementation({ stored }, methods, { { "a.I", 8 } }));
		isRejected(standard, implementation({ stored }, methods, { { "a.I", 8 }, { "a.I", 16 } }));
		// 置き換える実装が無い override
		isRejected(standard, implementation({ stored }, { methods[0], methods[1], methods[2], { "z", 1, 2, {}, "" } }));
		// インタフェースではなくなった場合と、循環している場合
		isRejected(metadataOf({ packageRecord("a"), classRecord(0, 1, "I", 8, {}, constructors, {}), interfaceRecord(0, 1, "J", {}, {}, { { "j", 1, 0, { "int32" }, "" } }) }), library);
		isRejected(metadataOf({ packageRecord("a"), externalRecord("1.dll", "b", "B"), interfaceRecord(0, 1, "J", { "b.B" }, {}, {}), interfaceRecord(0, 1, "I", { "a.J" }, { required }, {}) }), library);
		const auto cyclic = [](std::string_view package, std::string_view name, std::string_view otherLibrary, std::string_view otherPackage, std::string_view other) {
			return metadataOf({ packageRecord(package), externalRecord(otherLibrary, otherPackage, other), interfaceRecord(0, 1, name, { std::string(otherPackage) + "." + std::string(other) }, {}, {}) });
		};
		Assert::AreEqual(std::string("3005c@2"), Analysis({ "package p; using a; public func f(\ni: X) { }" }, {}, { cyclic("a", "X", "1.dll", "b", "Y"), cyclic("b", "Y", "0.dll", "a", "X") }).codes());
		// メンバーの型のある DLL を参照していないインタフェース
		Assert::AreEqual(std::string("3005c@2"), Analysis({ "package p; using a; public func f(\ni: X) { }" }, {},
			{ metadataOf({ packageRecord("a"), externalRecord("z.dll", "z", "Z"), interfaceRecord(0, 1, "X", {}, {}, { { "m", 1, 0, { "z.Z" }, "" } }) }) }).codes());
	}

	/// <summary>インタフェースの壊れたメタデータを拒否すること。</summary>
	TEST_METHOD(InvalidInterfaceMetadata)
	{
		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		const std::vector<ConstructorItem> constructors = { { 1, {} } };
		const auto library = [&](const std::string& declaration) {
			return metadataOf({ packageRecord("p"), externalRecord("b.dll", "q", "X"), interfaceRecord(0, 1, "J", {}, {}, {}), interfaceRecord(0, 3, "H", {}, {}, {}),
				classRecord(0, 1, "A", 8, {}, constructors, {}), structRecord(0, 1, "S", "", { { "x", "int8" } }), declaration });
		};
		const auto interfaceOf = [&](const std::vector<std::string>& bases, const std::vector<PropertyItem>& properties = {}, const std::vector<MethodItem>& methods = {}, uint8_t visibility = 1) {
			return library(interfaceRecord(0, visibility, "I", bases, properties, methods));
		};
		const auto classOf = [&](uint32_t size, const std::vector<std::pair<std::string, uint32_t>>& interfaces, const std::vector<PropertyItem>& properties = {}, std::string_view base = {}, uint8_t visibility = 1) {
			return library(classRecord(0, visibility, "C", size, properties, constructors, {}, base, interfaces));
		};

		const std::string valid = metadataOf({ packageRecord("p"), externalRecord("b.dll", "q", "X"),
			interfaceRecord(0, 1, "I", { "p.J", "q.X" }, { { "x", 1, "p.J", 24, 3, 0 }, { "y", 4, "int8", 8, 4, 0 } }, { { "m", 2, 0, { "$p.I", "int32" }, "p.I" } }),
			interfaceRecord(0, 1, "J", {}, {}, {}),
			classRecord(0, 1, "C", 40, { { "x", 1, "p.J", 1, 1, 24 }, { "y", 4, "int8", 40, 4, 0 }, { "z", 1, "int8", 32, 1, 32 } }, constructors, { { "m", 1, 2, {}, "" }, { "n", 1, 1, {}, "$p.I" } }, "", { { "p.J", 8 }, { "q.X", 16 } }) });
		check(yca::Status::Ok, valid);
		for (size_t length = 24; length < valid.size(); ++length) {
			std::string cut = valid.substr(0, length);
			cut.replace(12, 4, little(static_cast<uint32_t>(length)));
			check(yca::Status::InvalidMetadata, cut);
		}
		// どのバイトが変わっていても、異常終了しないこと
		for (size_t i = 0; i < valid.size(); ++i) {
			for (const char mask : { '\xFF', '\x01', '\x02' }) {
				std::string broken = valid;
				broken[i] ^= mask;
				addReference(*analyzer, "a.dll", broken);
			}
		}

		// 継承元
		check(yca::Status::Ok, interfaceOf({ "p.J", "q.X" }));
		check(yca::Status::Ok, interfaceOf({ "p.H" }, {}, {}, 3));
		for (const char* base : { "p.H", "p.A", "p.S", "p.I", "p.Z", "int32" }) check(yca::Status::InvalidMetadata, interfaceOf({ base }));
		// プロパティは、アクセサと set だけ
		check(yca::Status::Ok, interfaceOf({}, { { "x", 1, "int8", 8, 1, 0 } }));
		for (const uint8_t flags : { 0, 1, 2, 9, 10, 12, 16, 40, 64 }) check(yca::Status::InvalidMetadata, interfaceOf({}, { { "x", 1, "int8", flags, 1, 0 } }));
		check(yca::Status::InvalidMetadata, interfaceOf({}, { { "x", 1, "int8", 8, 1, 8 } }));
		for (const uint8_t visibility : { 0, 5, 6, 7, 8, 9, 10 }) {
			check(yca::Status::InvalidMetadata, interfaceOf({}, { { "x", visibility, "int8", 8, 1, 0 } }));
			check(yca::Status::InvalidMetadata, interfaceOf({}, { { "x", 1, "int8", 24, visibility, 0 } }));
			check(yca::Status::InvalidMetadata, interfaceOf({}, {}, { { "m", visibility, 0, {}, "" } }));
		}
		// メソッド
		for (const uint8_t flags : { 1, 2, 4 }) check(yca::Status::InvalidMetadata, interfaceOf({}, {}, { { "m", 1, flags, {}, "" } }));
		check(yca::Status::InvalidMetadata, interfaceOf({}, {}, { { "m", 1, 0, {}, "$p.A" } }));
		check(yca::Status::InvalidMetadata, interfaceOf({}, { { "m", 1, "int8", 8, 1, 0 } }, { { "m", 1, 0, {}, "" } }));
		check(yca::Status::InvalidMetadata, interfaceOf({}, {}, { { "m", 1, 0, { "p.H" }, "" } }));
		check(yca::Status::Ok, interfaceOf({}, {}, { { "m", 3, 0, { "p.H" }, "" } }));
		// クラスの表の位置
		check(yca::Status::Ok, classOf(24, { { "p.J", 8 }, { "q.X", 16 } }));
		check(yca::Status::Ok, classOf(24, { { "p.J", 8 } }, { { "x", 1, "int8", 0, 1, 16 } }, "p.A"));
		check(yca::Status::Ok, classOf(16, { { "p.H", 8 } }, {}, "", 3));
		check(yca::Status::InvalidMetadata, classOf(16, { { "p.H", 8 } }));
		for (const uint32_t offset : { 0u, 4u, 12u, 24u, UINT32_MAX - 7 }) check(yca::Status::InvalidMetadata, classOf(24, { { "p.J", offset } }));
		check(yca::Status::InvalidMetadata, classOf(24, { { "p.J", 8 }, { "q.X", 8 } }));
		check(yca::Status::InvalidMetadata, classOf(24, { { "p.J", 8 } }, { { "x", 1, "int8", 0, 1, 8 } }));
		check(yca::Status::InvalidMetadata, classOf(24, {}, {}, "p.J"));
		for (const char* type : { "p.A", "p.S", "p.C", "int32" }) check(yca::Status::InvalidMetadata, classOf(24, { { type, 8 } }));
		// override の付けられない組み合わせ
		check(yca::Status::Ok, classOf(16, {}, { { "x", 1, "int8", 32, 1, 8 } }));
		for (const uint8_t flags : { 34, 36, 64 }) check(yca::Status::InvalidMetadata, classOf(16, {}, { { "x", 1, "int8", flags, 1, static_cast<uint32_t>(flags == 34 ? 0 : 8) } }));
		check(yca::Status::InvalidMetadata, library(classRecord(0, 1, "C", 8, {}, constructors, { { "m", 1, 3, {}, "" } })));
	}
};

/// <summary>配列のテスト。</summary>
TEST_CLASS(ArrayTests)
{
public:
	/// <summary>仕様書の例が、エラーにならないこと。</summary>
	TEST_METHOD(Examples)
	{
		assertCodes("", "package p; public struct P { x: int32; y: int8; } public enum E { A, B }\n"
			"public class C { public prop $items: array<int32> = new(3); public static prop view: int32[] { get { shared() } } public method $make(): int32[] { new(items.length) } }\n"
			"public func shared(): int32[] { C.view }\n"
			"public func sum(values: array<const int32>): int32 { var total = 0; for (var i: int64 = 0; i < values.length; ++i) { total += values[i]; } total }\n"
			"public func $f(n: int8): int32[] {\n"
			"	const $a: int32[] = new(n); a[0] = 1; a[n] += 2; a[1]++; --a[(1)]; (a[1]) = 3; (a)[1] = 3; sum(a);\n"
			"	var $s: array<P> = [{ x = 1 }, { y = 2i8 }, a2()[0]]; s[0].x = 5; s[1] = s[0]; s[1].y += 1i8; s = new(4u32);\n"
			"	const $e: E[] = [E.A, E.B]; const $t: array<const string> = [\"a\", \"b\"]; const u = t[0]; const c = a.length; const $h: handle[] = new(0);\n"
			"	const $m: C = new(); m.items[0] = 1; m.items[0] += m.items[1]; m.items = new(1); m.items = [1, 2]; sum(m.make()); addressof(a); sum(C.view);\n"
			"	if (n > 1i8) { return [1, 2]; } if (n > 0i8) { $a } else { [3] } }\n"
			"public func a2(): P[] { a2() }");
	}

	/// <summary>要素の型として使えるもの。</summary>
	TEST_METHOD(ElementTypes)
	{
		const std::string types = "package p; public class C { } public interface I { } public struct S { a: int8; }\n";
		assertCodes("30069@2 30069@3 30069@4", types + "public func f(a: int8[][]) { }\npublic func g(a: array<array<int8>>) { }\npublic func h(a: array<$int8[]>) { }");
		assertCodes("30052@2 30052@3 30052@4", types + "public func f(a: C[]) { }\npublic func g(a: array<I>) { }\npublic func h(a: array<const C>) { }");
		assertCodes("30060@2 30060@3", types + "public func f(a: array<$int8>) { }\npublic func g(a: array<const $S>) { }");
		assertCodes("", types + "public func f(a: array<$C>) { }\npublic func g(a: array<const $I>) { }");
		assertCodes("30006@2 30006@3", types + "public func f(a: X[]) { }\npublic func g(a: array<None>) { }");
		assertCodes("30054@3", types + "public struct T {\na: S[]; }");
		assertCodes("30006@3", types + "public class D:\nint8[] { }");
	}

	/// <summary>要素の読み書きと、length の検査。</summary>
	TEST_METHOD(Elements)
	{
		const std::string declarations = "package p; public struct S { x: int32; } public enum E { A }\n"
			"public func f(a: int32[], c: array<const int32>, s: S[], t: array<const S>, n: int32, w: int64, u: uint64, e: E, b: S) {\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "a[0] = c[0]; a[n] = 1; a[w] = 1; a[cast<int64>(u)] = 1; s[0].x = t[0].x; a[1i8] = 1; a[a[0]] = 1;");
		check("30067@3 30067@4 30067@5 30067@6 30067@7", "c[0] = 1;\nc[0] += 1;\nc[0]++;\nt[0] = { x = 1 };\nt[0].x = 1;");
		check("3006a@3 3006a@4 3006a@5 3006a@6", "n[0];\nb[0] = 1;\n1.5[0];\na[0][0];");
		check("3006b@3 3006b@4 3006b@5 3006b@6 3006b@7", "a[u];\na[1.0];\na[true] = 1;\na[e];\na[\"a\"];");
		check("30049@3 30049@4 30049@5", "a.length = 1;\na.length += 1;\n++c.length;");
		check("30007@3 30007@4 30007@5", "a.size;\na.x();\na.length.x;");
		check("3000c@3 3000c@4", "a[0] = w;\na[0] = true;");
		check("3001a@3", "a.length == 3;");
		check("30007@3", "x[0];");
	}

	/// <summary>リテラルと new(要素数)。</summary>
	TEST_METHOD(Creation)
	{
		const std::string declarations = "package p; public struct S { x: int32; }\n"
			"public func own($a: int32[]) { } public func f(n: int32, u: uint64) {\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "own([1, n]); own(new(n)); own(new(3u8)); var $a: int32[] = [n]; a = [1]; a = new(1); const $s: S[] = [{ x = 1 }, { x = n }];");
		check("30068@3 30068@4 30068@5 30068@6", "var $a = [1];\nn = [1];\n[1];\n[1][0];");
		check("3000c@3 3000c@4 3000c@5", "own([true]);\nown([1, 1.5, 2]);\nconst $s: S[] = [1];");
		check("3004a@3 3004a@4 3004a@5", "own(new(1, 2));\nown(new(u));\nown(new(true));");
		assertCodes("30062@2 30062@3", "package p; public class C {\npublic static prop $a: int32[] = [1];\npublic static prop $b: int8[] = new(1); }");
	}

	/// <summary>空のリテラルと、引数の無い new()。</summary>
	TEST_METHOD(EmptyArrays)
	{
		const std::string declarations = "package p; public struct S { x: int32; } public interface I { } public class D { public D(n: int8) { } } public class P { private P() { } }\n"
			"public class H { public prop $a: array<$D> = []; public prop $b: int32[] = new(); public H() { } public H($v: int32[]) { } public H(n: int8, m: int8) { } }\n"
			"public func own($a: int32[]) { } public func read(a: int32[]) { } public func $empty(b: bool): int32[] { if (b) { return new(); } [] } public func f(b: bool) {\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "var $a: int32[] = []; a = new(); const $s: S[] = [ ]; const $c: array<const int32> = new(); own([]); own(new()); own(if (b) [] else new()); const $h: H = new([]);");
		// 引数の無いコンストラクタを使えないクラスと、インタフェース
		check("", "const $a: array<$D> = []; const $w: array<$D> = new(); const $c: array<$P> = []; const $d: array<const $P> = new(); const $e: array<$I> = []; const $g: array<$I> = new();");
		check("30068@4 30068@5 30068@6", "var $a = [];\n[];\nconst n: int32 = [];");
		check("3003b@4 3003b@5 3003b@6", "const a: int32[] = [];\nread([]);\nread(new());");
		check("30069@4", "const $a: int32[][] = [];");
		assertCodes("30062@2 30062@3", "package p; public class C {\npublic static prop $a: int32[] = [];\npublic static prop $b: int8[] = new(); }");
		assertCodes("30061@3", "package p; public class C { public C($a: int8[]) { } public C($a: int16[]) { } } public func f() {\n\nconst $c: C = new([]); }");
	}

	/// <summary>配列の先頭の要素のアドレス。</summary>
	TEST_METHOD(Handle)
	{
		const std::string declarations = "package p; import \"a.dll\" { public func read(b: handle, n: int64); } public struct S { x: int32; } public interface I { }\n"
			"public class C { public static prop shared: int8[] { get { shared } } public prop $items: int16[] = new(1); public method m() { read(items.handle, 1); read(this.items.handle, 1); } }\n"
			"public func $make(): int8[] { [] } public func f(a: int8[], c: array<const S>, s: string[], k: array<$C>, i: array<$I>, o: C, x: S) {\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "read(a.handle, a.length); read(c.handle, 1); read(s.handle, 1); read(o.items.handle, 1); read(C.shared.handle, 1); read(k[0].items.handle, 1); read(make().handle, 1); const h = (a).handle; const g: handle = h; cast<uint64>(a.handle);");
		check("30049@4 30049@5", "a.handle = cast<handle>(0);\n(c.handle) = a.handle;");
		check("30007@4 30007@5", "k.handle;\ni.handle;");
		check("30007@4 30007@5 30007@6 30007@7", "x.handle;\no.handle;\na.length.handle;\na.handle.length;");
		check("30060@4", "a.$handle;");
		check("3000c@4", "const n: int64 = a.handle;");
		// '.' の後ろ以外では、今までどおりキーワード
		assertCodes("20006@2", "package p; public struct S {\nhandle: int8; }");
		assertCodes("20006@2", "package p; public func f(a: int8[]) {\na.string; }");

		const Analysis analysis({ "package p; public func f(a: int8[]) { a.handle; const h: handle = a.handle; }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const member = root->getChild(1)->getChild(2)->getChild(0)->getChild(0);
		Assert::IsTrue(member->getKind() == yca::NodeKind::Member && member->getType() == yca::ValueType::Handle && !member->getDeclaration());
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Property), static_cast<uint32_t>(analysis.token("handle", 0).kind));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::PrimitiveType), static_cast<uint32_t>(analysis.token("handle", 1).kind));
	}

	/// <summary>型の一致と、const の要素への変換。</summary>
	TEST_METHOD(Conversions)
	{
		const std::string declarations = "package p; public enum E { A } public func read(a: array<const int32>) { } public func write(a: array<int32>) { } public func own($a: array<const int32>) { }\n"
			"public func f(a: int32[], c: array<const int32>, w: int64[], e: E[]) {\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "read(a); read(c); write(a); const x: array<const int32> = a; const y: int[] = a; const $n: int32[] = [1]; own($n); const z = if (true) { a } else { a };");
		check("3000d@3 3000d@4 3000d@5", "write(c);\nread(w);\nwrite(e);");
		check("3000c@3 3000c@4 3000c@5 3000c@6", "const x: int32[] = c;\nconst y: int32 = a;\nconst z: int32[] = 1;\nconst u: handle = a;");
		check("3005a@3 3005a@4", "a == a;\na != c;");
		check("30063@3", "sizeof(int32[]);");
		check("30061@4", "const $o: O = new(a);\nconst $q: O = new([1]); }\npublic class O { public O(a: int32[]) { } public O(a: array<const int8>) { }");
		assertCodes("3004b@3", "package p; public class C { public C(a: int8[]) { } public C(a: array<const int8>) { }\npublic C(a: int16[]) { }\npublic C(b: array<int8>) { } }");
		assertCodes("3000e@2", "package p; public func f(c: array<const int8>): int8[] {\nc }");
		assertCodes("30064@2 30064@3", "package p; import \"a.dll\" {\npublic func f(a: int8[]);\npublic func g(): int8[]; }");
		assertCodes("3005b@2 3005b@3", "package p; internal struct S { a: int8; }\npublic func f(a: S[]) { }\npublic class C { public prop $a: array<const S> = new(1); }");
	}

	/// <summary>配列自体の所有権。</summary>
	TEST_METHOD(Ownership)
	{
		const std::string declarations = "package p; public class C { public prop $items: int32[] = new(1); public prop view: int32[] { get { items } } }\n"
			"public func items2(): int32[] { items2() } public func own($a: int32[]) { } public func read(a: int32[]) { } public func $make(): int32[] { [1] }\n"
			"public func f(b: int32[], m: C, n: int32) { var $a: int32[] = new(1); var $z: int32[] = new(1); var v: int32[] = b;\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "a = $z; own($a); own($make()); read(make()); v = m.items; m.items = $make(); m.items = if (n > 0) [1] else $make(); make();");
		// 所有権を渡す
		check("3003b@4 3003b@5 3003b@6 3003b@7", "v = [1];\nread([1]);\nv = new(1);\nread($a);");
		// 所有者を指す
		check("30041@4 30042@5 30041@6", "a = z;\nown(a);\nm.items = a;");
		assertCodes("30047@2", "package p; public func $f(): int8[] { const $a: int8[] = [1i8];\na }");
		assertCodes("3005f@2", "package p; public func f(): int8[] { const $a: int8[] = [1i8];\na }");
		// 借りた参照と、受け取らない戻り値
		check("3003e@4 3003e@5 3003d@6", "a = b;\nown(b);\na = make();");
		check("3003e@4 3003c@5", "own($b);\nown(m.$items);");
		check("30040@5", "own($a);\na[0] = 1;");
		check("30040@4", "own($a); a.length;");
		check("3003f@4", "a = $a;");
		check("30043@4", "loop { own($a); }");
		check("30060@4 30060@5", "const x = $a[0];\n$n;");
		check("30060@4 30060@5", "const $x: int32 = 1;\nconst y = a.$length;");
		assertCodes("30036@2", "package p; public class C { public prop $a: int8[];\npublic C() { } }");
	}

	/// <summary>オブジェクトを要素とする配列の、要素の生成と使い方。</summary>
	TEST_METHOD(ObjectElements)
	{
		const std::string declarations = "package p; public interface I { method m(): int8; } public class C: I { public prop v: int8 = 0i8; public method m(): int8 { v } public method $dup(): C { new() } public prop $kids: array<$C> = new(0); }\n"
			"public class D: C { public D(n: int8) { } } public class P { private P() { } public P(n: int8) { } } public class Q { public Q() { } } public class R { public R(n: int8) { } public R() { } } public interface J: I { }\n"
			"public func f(a: array<$C>, i: array<$I>, k: array<const $C>, n: int32) {\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		check("", "a[0].v = 1i8; a[n].v += a[0].m(); i[0].m(); k[0].v = 2i8; a[0].kids[1].kids = new(3); const $d: C = a[0].$dup(); const w: I = a[0]; const s = a[0].kids.length;");
		check("", "const $x: array<$C> = new(n); const $y: array<$Q> = new(2); const $z: array<$R> = new(2); const $w: array<const $C> = new(1); const $e: array<$D> = [new(1i8)];");
		check("3004a@4 30009@5 3004a@6 3004a@7", "const $x: array<$D> = new(n);\nconst $y: array<$P> = new(1);\nconst $z: array<$I> = new(1);\nconst $w: array<$D> = new(0);");
		check("30067@4 30067@5", "k[0] = new();\nk[n] = a[0].$dup();");
		check("3005a@4", "a[0] == a[1];");
		// 要素の型が違う配列どうしは、派生クラスでも変換できない
		check("3000c@4 3000c@5 3000c@6 3000c@7", "const x: array<$I> = a;\nconst $d: array<$D> = [new(1i8)]; const y: array<const $C> = d;\nconst z: array<$C> = k;\nconst w: array<$J> = i;");
		check("3000c@4 3000c@5", "a[0] = i[0];\nconst $x: array<$D> = [a[0].$dup()];");
		check("", "const x: array<const $C> = a; const $y: array<$C> = new(1); const $z: array<const $C> = $y;");
		assertCodes("3005b@2", "package p; internal class H { }\npublic func f(a: array<$H>) { }");
		assertCodes("3004b@2", "package p; public class C { public C(a: array<$C>) { }\npublic C(b: array<$C>) { } public C(c: array<const $C>) { } }");
	}

	/// <summary>配列の要素と所有権の、すべての組み合わせ。</summary>
	TEST_METHOD(ElementOwnership)
	{
		const std::string declarations = "package p; public class C { public prop $item: array<$C> = new(0); public method $dup(): C { new() } } public func take($c: C) { } public func borrow(c: C) { } public func $make(): C { new() } public func peek(c: C): C { c }\n"
			"public func f($x: C, y: C, a: array<$C>, b: bool) { var $z: C = new(); var w: C = y;\n";
		const auto check = [&](std::string_view expected, std::string_view body) { assertCodes(expected, declarations + std::string(body) + "\n}"); };
		// 要素で受け取る：所有権を渡す、所有者を指す、借りた参照、受け取らない戻り値
		for (const std::string& format : { std::string("a[0] = "), std::string("const $l: array<$C> = [new(), ") }) {
			const std::string end = format.starts_with("a") ? ";" : "];";
			for (const char* value : { "new()", "$x", "$make()", "a[0].$dup()", "if (b) $x else new()", "($z)" }) check("", format + value + end);
			for (const char* value : { "x", "a[1]", "(a[1])", "if (b) x else a[1]" }) {
				const std::string codes = Analysis({ declarations + format + value + end + "\n}" }).codes();
				Assert::AreEqual(std::string("30041@3"), codes.substr(0, codes.find(' ')), std::wstring(value, value + strlen(value)).c_str());
			}
			for (const char* value : { "y", "w", "peek(x)" }) check("3003e@3", format + value + end);
			for (const char* value : { "make()", "x.dup()" }) check("3003d@3", format + value + end);
		}
		// 要素を渡す
		check("30041@3 30041@4 30042@5", "z = a[0];\nconst $c: C = a[0];\ntake(a[0]);");
		check("", "w = a[0]; const c: C = a[0]; borrow(a[0]); a[0]; const d: C = if (b) { a[0] } else { y };");
		assertCodes("30047@2 30047@3", "package p; public class C { } public func $f(a: array<$C>, b: bool): C { if (b) { return\na[0]; }\na[1] }");
		assertCodes("", "package p; public class C { } public func f(a: array<$C>): C { a[0] }");
		// 要素からは移せない
		check("3003c@3 3003c@4 3003c@5", "const $c: C = $a[0];\ntake($a[0]);\na[1] = $a[0];");
		assertCodes("3003c@2", "package p; public class C { } public class H { public prop $a: array<$C> = new(1); public ~H() { const $c: C =\n$a[0]; } }");
		// 移した後の使用と、自分自身への移動
		check("30040@3", "const $l: array<$C> = [$x, $x];");
		check("30040@4", "a[0] = $x;\nborrow(x);");
		check("3003f@3", "x.item[0] = $x;");
		check("30043@3", "loop { a[0] = $x; }");
		check("30068@3 3003b@4", "[new()];\nconst l: array<$C> = [new()];");
	}

	/// <summary>所有者どうしのオブジェクトの交換。</summary>
	TEST_METHOD(Swap)
	{
		const std::string declarations = "package p; public interface I { prop item: C; } public class C { } public class D: C { } public struct S { x: int32; }\n"
			"public class N: I { public prop $item: C = new(); public prop $c: C = new(); public prop $next: N; public prop $kids: array<$N> = []; public static prop view: N { get { view } }\n"
			"public prop acc: C { get { c } set { } } public N($n: N) { next = $n; } public method $m(): C { new() } public method exchange($o: C) { c $$ o; this.c $$ o; next.c $$ c; next $$ next.next;\nnext $$ this.next;\nitem $$ o; } }\n"
			"public func take($c: C) { } public func own($c: C): int32 { 0 } public func borrow(): C { borrow() }\n";
		const std::string known = "3003f@3 3003f@4 30015@5";
		const auto check = [&](std::string_view expected, std::string_view body) {
			const std::string codes = known + (expected.empty() ? "" : " ") + std::string(expected);
			assertCodes(codes, declarations + "public func f($p: C, a: array<$C>, b: array<$C>, k: array<const $C>, w: C, $n: N, $u: N, i: int32, j: int32, t: bool) { var $x: C = new(); var $y: C = new(); var $d: D = new(); var $s: S[] = []; var $q: I = $n; var $z: I = $u;\n"
				+ std::string(body) + "\n}");
		};
		const auto nodes = [&](std::string_view expected, std::string_view body) {
			const std::string codes = known + (expected.empty() ? "" : " ") + std::string(expected);
			assertCodes(codes, declarations + "public func f($n: N, $u: N, a: array<$N>, i: int32, j: int32) { var $x: C = new();\n" + std::string(body) + "\n}");
		};
		check("", "x $$ y; (x) $$ (y); x $$ p; a[0] $$ x; x $$ a[i]; a[i] $$ a[j]; a[0] $$ a[1]; a[0] $$ b[0]; a[i + 1] $$ a[i]; q $$ z; x = $y; if (t) x $$ p; if (t) { x $$ p } else { p $$ x }");
		check("", "var $l: array<$C> = []; var $m: array<$C> = [new()]; l $$ m; loop { x $$ y; if (t) { break; } } take($x);");
		nodes("", "n.c $$ x; n.next $$ u; n.next.c $$ n.c; n.kids $$ n.next.kids; n.kids[0] $$ u; n.kids[0].c $$ n.kids[1].c; a[i].next $$ a[j].next; n $$ u.next; N.view.c $$ x;");
		// 自分自身か、自分の中にあるもの
		nodes("3003f@8 3003f@9 3003f@10 3003f@11 3003f@12 3003f@13 3003f@14", "n $$ n;\nn.next $$ n;\nn $$ n.next.next;\nn.kids[0] $$ n;\na[0].next $$ a[0];\na[i] $$ (a[(i)]).kids[2];\nn.next $$ (n).next.kids[0].next;");
		// 所有者ではないもの、変更できないもの
		check("3003e@8 3003e@9 30015@10 30015@11 30015@12", "x $$ w;\nw $$ x;\nx $$ borrow();\nx $$ $y;\nN.view.acc $$ x;");
		check("30015@8 3003b@9 30060@10 30060@10 30060@11 30060@11 30060@12 30060@12", "N.view.item $$ x;\nx $$ new();\ni $$ j;\ns[0] $$ s[1];\ns[0].x $$ i;");
		check("30067@8 30049@9 30049@9 3003e@10", "k[0] $$ x;\nN.view $$ N.view;\nq.item $$ x;");
		check("30013@8", "const $o: C = new(); o $$ x;");
		// 型は同じでなければならない
		check("3000c@8 3000c@9 3000c@10", "x $$ d;\nd $$ x;\nx $$ q;");
		// 値は無い
		check("30012@8 30012@9 30012@10", "const v = x $$ y;\ntake(x $$ y);\nx $$ y $$ p;");
		// 所有権を失った変数
		check("30040@9 30040@10", "take($x);\nx $$ y;\ny $$ x;");
		check("3003f@8", "x $$ a[own($x)];");
		check("30040@8", "a[own($x)] $$ x;");
		// コンストラクタとデストラクタ
		assertCodes("3005d@2", "package p; public class C { } public class H { public prop $a: C; public H($c: C) {\na $$ c; a = $c; } }");
		assertCodes("", "package p; public class C { } public interface I { prop a: C; } public class H: I { public prop $a: C; public prop $b: C = new(); public H($c: C) { a = new(); a $$ c; b $$ a; } public ~H() { var $c: C = new(); a $$ c; } }");
	}

	/// <summary>配列を使うインタフェースの実装。</summary>
	TEST_METHOD(Interfaces)
	{
		const std::string declarations = "package p; public interface I { method m(a: int8[]): array<const int8>; prop x: int16[]; }\n";
		assertCodes("", declarations + "public class C: I { public method m(a: array<int8>): array<const int8> { a } public prop x: array<int16> { get { x } set { } } }");
		assertCodes("30044@2 3004f@2", declarations + "public class C: I { public method m(a: array<const int8>): array<const int8> { a } public prop x: array<const int16> { get { x } set { } } }");
	}

	/// <summary>構文木の型と、トークンの分類。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis analysis({ "package p; public struct S { x: int8; } public func f(s: array<const S>, n: int8) { s[n].x; s.length; const $a: S[] = [{ x = 1i8 }]; }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const structure = root->getChild(1);
		const yca::INode* const function = root->getChild(2);
		const yca::INode* const type = function->getChild(0)->getChild(0)->getChild(0);
		Assert::IsTrue(type->getKind() == yca::NodeKind::Type && textOf(type) == "array" && type->getType() == yca::ValueType::Array && type->getTypeDeclaration() == type);
		const yca::INode* const element = type->getChild(0);
		Assert::IsTrue(element->getKind() == yca::NodeKind::Type && element->getType() == yca::ValueType::Struct && element->getTypeDeclaration() == structure && element->isConstant());
		const yca::INode* const body = function->getChild(2);
		const yca::INode* const index = body->getChild(0)->getChild(0)->getChild(0);
		Assert::IsTrue(index->getKind() == yca::NodeKind::Index && index->getTypeDeclaration() == structure && index->getChild(1)->getConvertedType() == yca::ValueType::Int64);
		const yca::INode* const length = body->getChild(1)->getChild(0);
		Assert::IsTrue(length->getKind() == yca::NodeKind::Member && length->getType() == yca::ValueType::Int64 && !length->getDeclaration());
		const yca::INode* const literal = body->getChild(2)->getChild(1);
		Assert::IsTrue(literal->getKind() == yca::NodeKind::ArrayLiteral && literal->getType() == yca::ValueType::Array && literal->getChildCount() == 1);
		Assert::IsTrue(literal->getTypeDeclaration()->getChild(0)->getTypeDeclaration() == structure && !literal->getTypeDeclaration()->getChild(0)->isConstant());
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Property), static_cast<uint32_t>(analysis.token("length", 0).kind));
	}

	/// <summary>参照する DLL の配列。</summary>
	TEST_METHOD(References)
	{
		const std::string base = metadataOf({ packageRecord("a"), structRecord(0, 1, "S", "", { { "x", "int32" } }), classRecord(0, 1, "K", 8, {}, { { 1, {} } }, {}) });
		const auto libraryOf = [](std::string_view type) {
			return metadataOf({ packageRecord("b"), externalRecord("0.dll", "a", "S"),
				classRecord(0, 1, "B", 24, { { "items", 1, "array<int32>", 1, 1, 8 }, { "s", 1, "array<const a.S>", 1, 1, 16 } }, { { 1, { "$array<int32>" } } },
					{ { "make", 1, 0, {}, "$" + std::string(type) } }),
				interfaceRecord(0, 1, "I", {}, {}, { { "m", 1, 0, { "array<int8>" }, "" } }),
				functionRecord(0, 1, "use", { std::string(type) }, "array<const int8>") });
		};
		const std::string source = "package p; using a; using b; public func f(v: S[]) { const $b: B = new([1, 2]); b.items[0] = b.s[0].x; const $m: S[] = b.$make(); use(m); use(v);\n"
			"use(v)[0] = 1i8;\nb.s[0].x = 1;\nuse(b.s);\nconst $n: int8[] = b.$make(); }\npublic class C: I { public method m(a: int8[]) { } }\npublic class D: I { public method m(a: int16[]) { } }";
		Assert::AreEqual(std::string("30067@2 30067@3 3000d@4 3000c@5 30044@7"), Analysis({ source }, {}, { base, libraryOf("array<a.S>") }).codes());
		// クラスの配列
		const std::string objects = metadataOf({ packageRecord("b"), externalRecord("0.dll", "a", "K"), functionRecord(0, 1, "make", {}, "array<$a.K>"), functionRecord(0, 1, "read", { "array<const $a.K>" }) });
		const std::string objectUser = "package p; using a; using b; public func f(k: array<$K>) { read(k); read(make()); make()[0] = new();\nconst x: array<const K> = k; }";
		Assert::AreEqual(std::string("30052@2"), Analysis({ objectUser }, {}, { base, objects }).codes());
		Assert::AreEqual(std::string("3005c@2"), Analysis({ "package p; using b; public func f() {\nmake(); }" }, {}, { metadataOf({ packageRecord("a"), structRecord(0, 1, "K", "", { { "x", "int32" } }) }), objects }).codes());
		// 要素の型のある DLL を参照していない場合
		const std::string user = "package p; using b; public func g() { other(); }\npublic func f() {\nuse(cast<handle>(0)); }";
		const std::string functions = metadataOf({ packageRecord("b"), externalRecord("z.dll", "a", "S"), functionRecord(0, 1, "use", { "array<a.S>" }), functionRecord(0, 1, "other") });
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { functions }).codes());
		// 要素の型が、クラスに変わった場合
		Assert::AreEqual(std::string("3005c@3"), Analysis({ user }, {}, { metadataOf({ packageRecord("a"), classRecord(0, 1, "S", 8, {}, { { 1, {} } }, {}) }),
			metadataOf({ packageRecord("b"), externalRecord("0.dll", "a", "S"), functionRecord(0, 1, "use", { "array<a.S>" }), functionRecord(0, 1, "other") }) }).codes());
	}

	/// <summary>壊れた配列の型を拒否すること。</summary>
	TEST_METHOD(InvalidMetadata)
	{
		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		const auto library = [](std::string_view type, uint8_t visibility = 1) {
			return metadataOf({ packageRecord("p"), externalRecord("b.dll", "q", "X"), structRecord(0, 1, "S", "", { { "x", "int8" } }), structRecord(0, 3, "H", "", { { "x", "int8" } }),
				classRecord(0, 1, "C", 8, {}, { { 1, {} } }, {}), functionRecord(0, visibility, "f", { std::string(type) }) });
		};
		for (const char* type : { "array<int32>", "array<const int32>", "array<p.S>", "array<const p.S>", "array<q.X>" }) check(yca::Status::Ok, library(type));
		check(yca::Status::Ok, library("array<p.H>", 3));
		for (const char* type : { "array", "array<", "array<>", "array<int32", "array<int32>>", "array< int32>", "array<int32 >", "array<const  int32>", "array<const >", "array<const>", "array<constint32>",
			"array<array<int32>>", "array<int>", "array<p.Z>", "array<p.H>", "array<p.C>", "Array<int32>", "int32[]", "$array<int32>", "const array<int32>", "array<None>" }) {
			Assert::AreEqual(static_cast<int>(yca::Status::InvalidMetadata), static_cast<int>(addReference(*analyzer, "a.dll", library(type))), std::wstring(type, type + strlen(type)).c_str());
		}
		for (const char* type : { "array<$p.C>", "array<const $p.C>", "array<$q.X>" }) check(yca::Status::Ok, library(type));
		for (const char* type : { "array<$>", "array<$$p.C>", "array<$const p.C>", "array<const p.C>", "array<$ p.C>", "array<$p.S>", "array<$int8>", "array<$p.Z>", "array<$array<int8>>" }) check(yca::Status::InvalidMetadata, library(type));
		// 構造体のフィールドと、継承元
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("p"), structRecord(0, 1, "S", "", { { "x", "array<int8>" } }) }));
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("p"), classRecord(0, 1, "C", 8, {}, { { 1, {} } }, {}, "array<int8>") }));
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("p"), classRecord(0, 1, "C", 16, {}, { { 1, {} } }, {}, "", { { "array<int8>", 8 } }) }));
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("p"), interfaceRecord(0, 1, "I", { "array<int8>" }, {}, {}) }));

		const std::string valid = library("array<const $p.C>");
		for (size_t length = 24; length < valid.size(); ++length) {
			std::string cut = valid.substr(0, length);
			cut.replace(12, 4, little(static_cast<uint32_t>(length)));
			check(yca::Status::InvalidMetadata, cut);
		}
		// どのバイトが変わっていても、異常終了しないこと
		for (size_t i = 0; i < valid.size(); ++i) {
			for (const char mask : { '\xFF', '\x01', '\x02' }) {
				std::string broken = valid;
				broken[i] ^= mask;
				addReference(*analyzer, "a.dll", broken);
			}
		}
	}
};

/// <summary>null のテスト。</summary>
TEST_CLASS(NullTests)
{
public:
	/// <summary>仕様書の例が、エラーにならないこと。</summary>
	TEST_METHOD(Examples)
	{
		assertCodes("3006e@5", "package p; public class Node { public prop id: int32; public prop $next: Node? = null; public Node(v: int32) { id = v; } public method print() { }\n"
			"	public method printNext() {\n"
			"		if (next is not null) {\n"
			"\n"
			"			next.print();\n"
			"		}\n"
			"		const n: Node? = next; if (n is null || n.id == 0) { return; } n.print(); var m = n; var k: Node? = n; m = new2(); k = null; } }\n"
			"public func new2(): Node { new2() }\n"
			"public func sum(first: Node?): int32 { var total: int32 = 0; var n: Node? = first; while (n is not null) { total += n.id; n = n.next; } total }\n"
			"public func take($c: Node) { var $node: Node = $c; var $taken: Node? = null; node.next $$ taken;\n"
			"	var $ary7: array<$Node?> = new(4); ary7[0] = new(1); var $s: Node? = null; ary7[0] $$ s; if (s is not null) { s.print(); } }");
	}

	/// <summary>「?」を付けられる型。</summary>
	TEST_METHOD(NullableTypes)
	{
		const std::string types = "package p; import \"a.dll\" { public func ext(s: string); } public class C { } public interface I { } public struct S { a: int8; } public enum E { A }\n";
		assertCodes("", types + "public func f(a: C?, b: I?, c: int32[]?, d: array<$C?>, e: array<const $I?>?, g: S[]?): C? { a }");
		assertCodes("3006d@2 3006d@3 3006d@4 3006d@5 3006d@6 3006d@7", types + "public func f(a: int32?,\nb: string?,\nc: handle?,\nd: S?,\ne: E?,\ng: array<int8?>) { }");
		assertCodes("30052@2 30069@3 30006@4", types + "public func f(a: C?[],\nb: int32[]?[],\nc: X?) { }");
		assertCodes("3006d@2 3006d@3 3006d@4", types + "public class D: C? { }\npublic class F: I? { }\npublic interface J: I? { }");
		assertCodes("3006d@2 30054@3 30063@4 3006d@5", types + "public struct T: S? { }\npublic struct U { a: C?; }\npublic func f() { sizeof(C?);\nsizeof(int8?); }");
		assertCodes("30064@1", "package p; import \"a.dll\" { internal func g(a: C?); } internal class C { }");
		assertCodes("3005b@2", types + "public func f(a: H?) { } internal class H { }");
	}

	/// <summary>null の型。</summary>
	TEST_METHOD(NullLiteral)
	{
		check("", "var x: C? = null; x = null; var $y: C? = (null); y = null; var i: I? = null; var $z: int32[]? = null; const $k: array<$C?> = [null, new(), null]; const t: string8 = null; own(null); borrow(null); back(null);");
		check("", "const $u: string[] = [null, \"a\"]; const p: T = { s = null }; const t: string = if (b) \"a\" else null; text(null);");
		check("3006c@6 3006c@7 3006c@8 3006c@9 3006c@10 3006c@11", "var x = null;\nnull;\nnull.x;\nc == null;\nnull != \"a\";\ncast<C?>(null);");
		check("3000c@6 3000c@7 3000c@8 3000c@9 3000c@10", "var x: C = null;\nvar y: int32 = null;\nconst z: handle = null;\nstrict(null);\nconst $k: array<$C> = [null];");
		check("30012@6", "const v: C? = nothing();");
		assertCodes("", "package p; public class C { public static prop s: string = null; public static readonly prop t: string8 = (null); }");
		assertCodes("30062@2 3000c@3", "package p; public class C {\npublic static prop $c: C? = null;\npublic static prop n: int32 = null; }");
		assertCodes("30036@2", "package p; public class C { public prop $c: C?;\npublic C() { } }");
		assertCodes("3000e@2", "package p; public class C { } public func f(c: C?): C {\nc }");
	}

	/// <summary>「is null」と「is not null」。</summary>
	TEST_METHOD(NullTest)
	{
		check("", "const t: bool = n is null; s is not null; a is null; o.next is null; l[0] is not null; back(n) is null; (n) is null; $made() is null == b; !(n is null);", "3003b@6");
		check("3006f@6 3006f@7 3006f@8 3006f@9 3006f@10", "c is null;\nb is not null;\n1 is null;\n!b is null;\nn is null is null;");
		check("3001b@6", "!n is null;");
		check("30007@6", "zzz is null;");
		check("30040@7", "own($k2);\nk2 is null;");
		// 比較の規則は変わらない
		check("3005a@6 3005a@7", "n == n;\nn != c;");
		check("", "s == s; s != \"a\";");
	}

	/// <summary>null を許す型と許さない型の変換。</summary>
	TEST_METHOD(Conversions)
	{
		check("", "var x: C? = c; var i: I? = c; i = n; borrow(c); var $k: C? = $q; const w: array<const int32>? = a; back(c); cast<C?>(c); cast<I?>(n);");
		check("3000c@6 3000d@7 3000c@8 30028@9 3000c@10 3000c@11", "var x: C = n;\nstrict(n);\nvar i: I = n;\ncast<C>(n);\nconst w: int32[] = a;\nvar y: C? = o;");
		check("3000c@6", "const x: array<$C> = l;");
		check("", "var $x: C? = null; var $y: C? = new(); x $$ y; l[0] $$ x; o.next $$ y;");
		check("3000c@6", "var $x: C? = null; q $$ x;");
		// if の値
		check("", "var $x: C? = if (b) $q else null; x = if (b) null else new(); var i: I? = if (b) null else if (b) c else null; const t: string = if (b) null else null; own(if (b) null else null);");
		check("", "var x = if (b) c else n; x = null;");
		check("3000c@6", "var x = if (b) c else c; x = null;");
		check("40001@6", "var x: I? = if (b) n else j;");
		check("3006c@6", "var x = if (b) c else null;");
		check("3000c@6", "var x: C = if (b) c else null;");
		check("30023@6", "var x: C? = if (b) 1 else null;");
	}

	/// <summary>確認していない値の使用。</summary>
	TEST_METHOD(PossiblyNull)
	{
		check("3006e@6 3006e@7 3006e@8 3006e@9 3006e@10 3006e@11", "n.x;\nn.go();\na[0];\na.length;\na.handle;\nback(n).x = 1;");
		check("3006e@6 3006e@7 3006e@8 3006e@9", "o.next.x;\nl[0].x;\nif (o.next is not null) { o.next.x; }\nif (l[0] is not null) l[0].x;");
		check("", "if (n is not null) { n.x = 1; n.go(); strict(n); const z: C = n; var w = n; w.x; } if (a is not null) { a[0] = a.length3(); }", "30007@6");
	}

	/// <summary>条件による確認。</summary>
	TEST_METHOD(Conditions)
	{
		check("", "if (n is null) { } else { n.x; } if (n is null) { return; } n.x;");
		check("", "if (!(n is null)) n.x; if (!!(n is not null)) n.x; if (n is not null && n.x == 0) { n.x; } if (n is null || n.x == 0) { } else n.x;");
		check("", "const t = n is not null && n.x == 1 && b && n.x == 2; const u = b || n is null || n.x == 1; const v = if (n is not null) n.x else 0;");
		check("", "if (n is not null && m is not null) { n.x + m.x; } if (n is null || m is null) { return; } n.x + m.x;");
		check("", "if (!(n is null || m is null) && n.x == m.x) { n.x + m.x; }");
		check("", "if (b) { if (n is null) { return; } } else { if (n is null) { return; } } n.x;");
		check("", "if (b) { n = new2(); } else if (n is null) { return; } n.x;");
		check("3006e@6 3006e@7 3006e@8 3006e@9 3006e@10", "if (n is not null) { } n.x;\nif (n is null) n.x;\nif (n is not null || b) n.x;\nif (n is not null) { } else n.x;\nif (n is null && b) { return; } n.x;");
		check("3006e@6 3006e@7 3006e@8 3006e@9", "const t = n is not null; if (t) n.x;\nif ((n is null) == false) n.x;\nif (n is not null ^^ b) n.x;\nn is null && n.x == 1;");
		check("3006e@7", "if (b) { if (n is null) { return; } }\nn.x;");
		check("3006e@7", "n is not null && b;\nn.x;");
		// 確認済みの変数をもう一度調べても、確認は残る
		check("", "if (n is null) { return; } if (n is null) { } n.x; n is not null; n.x;");
		// 到達しない場所では報告しない
		check("", "return; n.x;");
		// 所有権の追跡は、これまでと同じ
		check("30040@7", "if (b && eat($q)) { }\nq.x;");
		check("30040@6", "if (eat($q) && q.x == 1) { }");
	}

	/// <summary>代入と交換による、確認の変化。</summary>
	TEST_METHOD(AssignmentsAndSwap)
	{
		check("", "n = c; n.x; n = new2(); n.x; var $k: C? = new(); k.x; k = $q; k.x; var $e: int32[]? = [1]; e[0]; e = new(3); e[1]; var z: C? = c; z.x;");
		check("3006e@6 3006e@7 3006e@8", "n = c; n = null; n.x;\nn = c; n = m; n.x;\nvar z: C? = m; z.x;");
		check("3006e@6 3006e@6", "var $k: C? = new(); var $e: C? = new(); k $$ e; k.x; e.x;");
		check("", "if (n is not null) { n = n.next2(); }", "30007@6");
		check("", "if (n is not null) { n = null; } if (n is not null && (n = c).x == 1) { n.x; }", "3006e@6");
		check("3006e@6", "if (n is not null && (n = m) is null) { n.x; }");
		check("", "if (k2 is null) { return; } $k2;", "3003b@6");
		check("30040@6", "if (k2 is null) { return; } own($k2); k2.x;");
		check("30040@6", "own($k2); k2 is null;");
	}

	/// <summary>繰り返しと確認。</summary>
	TEST_METHOD(Loops)
	{
		check("", "while (n is not null) { n.x; n = n.next; }");
		check("", "for (var i: C? = n; i is not null; i = i.next) { i.x; if (b) { continue; } if (i.x == 1) { break; } }");
		check("", "while (n is null) { n = o.next; } n.x;");
		check("", "loop { n = o.next; } while (n is null); n.x;");
		check("3006e@6", "if (n is null) { return; } loop { n.x; } while ((n = m) is null);");
		check("", "if (n is null) { return; } loop { n.x; m = n; if (b) { break; } } n.x;");
		check("", "if (n is null) { return; } for (;;) { while (b) { n.x; } if (b) { break; } } n.x;");
		check("", "for (n = c; b; ) { n.x; }");
		check("3006e@6", "if (n is null) { return; } loop { n.x; n = o.next; }");
		check("3006e@6 3006e@7 3006e@8", "if (n is null) { return; } while (b) { n.x; while (b) { n = null; } }\nn = c; for (; b; n = null) { n.x; }\nn = c; while (n.x == 1) { n = m; }");
		check("3006e@6", "var $k: C? = new(); var $e: C? = null; while (b) { k.x; k $$ e; }");
		check("3006e@7", "while (n is not null) { if (b) { break; } n = n.next; }\nn.x;");
		check("3006e@7", "while (b) { if (n is null) { break; } n.x; return; }\nn.x;");
		check("", "loop { if (n is not null) { break; } n = o.next; } n.x;");
		check("", "loop { if (n is null) { n = c; continue; } n.x; break; } n.x;");
		// 本体で宣言した変数は、繰り返しのたびに初期化される
		check("", "while (b) { var i: C? = n; if (i is null) { continue; } i.x; i = null; }");
		check("", "if (n is null) { return; } while (b) { var i: C? = n; i = null; n.x; }");
		assertCodes("3006e@2", "package p; public class C { public prop x: int8 = 0i8; public prop n: C? { get { null } set {\nloop { value.x; value = null; } } } }");
	}

	/// <summary>深い入れ子と長い式でも、時間が増えすぎないこと。</summary>
	TEST_METHOD(LargeSources)
	{
		std::string loops = "if (n is null) { return; } ";
		for (int i = 0; i < 100; ++i) loops += "while (b) { n.x; ";
		loops += "m = null; " + std::string(100, '}');
		check("", loops + " n.x;");
		std::string chain = "if (n is not null";
		for (int i = 0; i < 2000; ++i) chain += " && n.x == 1";
		check("", chain + ") { n.x; }");
		std::string conditions = "if (n is not null && ";
		for (int i = 0; i < 30; ++i) conditions += "!(n.x == 1 || ";
		check("", conditions + "b" + std::string(30, ')') + ") { n.x; }");
		std::string statements;
		for (int i = 0; i < 1000; ++i) statements += "var v" + std::to_string(i) + ": C? = n; if (v" + std::to_string(i) + " is null) { return; } while (b) { v" + std::to_string(i) + ".x; } ";
		check("", statements);
	}

	/// <summary>配列の要素。</summary>
	TEST_METHOD(Arrays)
	{
		const std::string types = "package p; public class D { public prop x: int8 = 0i8; public D(n: int8) { } } public interface I { }\n";
		assertCodes("", types + "public func f() { const $a: array<$D?> = new(3); const $b: array<$I?> = new(2); a[0] = new(1i8); a[0] = null; const d = a[0]; const $c: array<const $D?>? = [null]; const $e: array<$D?> = []; for (var i: int64 = 0; i < a.length; ++i) { const v: D? = a[i]; if (v is not null) v.x; } }");
		assertCodes("3004a@3 3004a@4 3003c@5 3000c@6", types + "public func f(a: array<$D?>) {\nconst $b: array<$D> = new(3);\nconst $c: array<$I>? = new(3);\nconst $d: D? = $a[0];\nconst e: array<$D> = a; }");
		assertCodes("30041@3 3003b@4", types + "public func f(a: array<$D?>) {\nconst $d: D? = a[0];\nconst e: D? = new(1i8); }");
	}

	/// <summary>null を許す引数を持つコンストラクタ。</summary>
	TEST_METHOD(Constructors)
	{
		const auto classOf = [](std::string_view members, std::string_view body) {
			return "package p; public class A { } public class B: A { } public class C {\n" + std::string(members) + " }\npublic func f(n: A?, a: A, b: B, t: bool) {\n" + std::string(body) + " }";
		};
		assertCodes("3004b@2", classOf("public C(a: A) { } public C(a: A?) { }", ""));
		assertCodes("3004b@2", classOf("public C(a: int8[]?) { } public C($a: int8[]) { }", ""));
		assertCodes("", classOf("public C($a: array<$A>) { } public C($a: array<$A?>) { }", ""));
		assertCodes("", classOf("public C(a: A?) { } public C(n: int32) { }", "var $c: C = new(n); c = new(a); c = new(b); c = new(null); c = new(1); c = new(if (t) a else null);"));
		assertCodes("3004a@4", classOf("public C(a: A) { } public C(n: int32) { }", "var $c: C = new(n);"));
		assertCodes("30061@4", classOf("public C(a: A?) { } public C(s: string) { }", "var $c: C = new(null);"));
		assertCodes("", classOf("public C(a: A) { } public C(s: string) { }", "var $c: C = new(null);"));
	}

	/// <summary>インタフェースの実装とオーバーライドでは、「?」の有無も一致させること。</summary>
	TEST_METHOD(Interfaces)
	{
		const std::string declarations = "package p; public class A { } public interface I { method m(a: A?): A?; prop x: A?; }\n";
		assertCodes("", declarations + "public class C: I { public method m(a: A?): A? { a } public prop $x: A? = null; }");
		assertCodes("30044@2 3004f@2", declarations + "public class C: I { public method m(a: A): A? { a } public prop $x: A = new(); }");
		assertCodes("30044@2", declarations + "public class C: I { public method m(a: A?): A { new2() } public prop $x: A? = null; } public func new2(): A { new2() }");
	}

	/// <summary>構文。</summary>
	TEST_METHOD(Syntax)
	{
		const auto errors = [](std::string_view body) { return Analysis({ "package p; internal func f() {\n" + std::string(body) + "\n}" }).syntaxErrors(); };
		for (const char* body : { "a is null;", "a is not null && b;", "var a: b.c?;", "var a: b.c? = null;", "var a: int32[]?= d;", "var a: array<$c?>= d;", "a\nis\nnot\nnull;", "f(null, null);", "return null;" }) {
			Assert::AreEqual(std::string(std::string_view(body).starts_with("var a: b.c?;") || std::string_view(body).find("b.c") != std::string_view::npos ? "error" : ""),
				errors(body).empty() ? std::string() : std::string("error"), std::wstring(body, body + strlen(body)).c_str());
		}
		for (const char* body : { "a is;", "a is not;", "a is C;", "a is not C;", "a not null;", "is null;", "var a: C?? = b;", "var a: ?C = b;", "var a: C[?] = b;", "a is null null;" }) {
			Assert::IsFalse(errors(body).empty(), std::wstring(body, body + strlen(body)).c_str());
		}
	}

	/// <summary>構文木の型と修飾。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis analysis({ "package p; public class C { } public func f(a: C?, b: array<$C?>) { const $n: C? = null; if (a is not null) a; a; b[0]; const s: string = null; }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const auto isNullable = [](const yca::INode* node) { return (node->getFlags() & yca::NodeFlagNullable) != 0; };
		const yca::INode* const structure = root->getChild(1);
		const yca::INode* const function = root->getChild(2);
		const yca::INode* const parameter = function->getChild(0)->getChild(0);
		Assert::IsTrue(isNullable(parameter) && isNullable(parameter->getChild(0)) && parameter->getTypeDeclaration() == structure);
		const yca::INode* const array = function->getChild(0)->getChild(1)->getChild(0);
		Assert::IsTrue(!isNullable(array) && isNullable(array->getChild(0)));
		const yca::INode* const body = function->getChild(2);
		const yca::INode* const literal = body->getChild(0)->getChild(1);
		Assert::IsTrue(literal->getKind() == yca::NodeKind::NullLiteral && literal->getType() == yca::ValueType::Class && isNullable(literal) && literal->getTypeDeclaration() == structure);
		const yca::INode* const test = body->getChild(1)->getChild(0);
		Assert::IsTrue(test->getKind() == yca::NodeKind::NullTest && textOf(test) == "is not null" && test->getType() == yca::ValueType::Bool && isNullable(test->getChild(0)));
		Assert::IsFalse(isNullable(body->getChild(1)->getChild(1)->getChild(0)));
		Assert::IsTrue(isNullable(body->getChild(2)->getChild(0)) && isNullable(body->getChild(3)->getChild(0)));
		const yca::INode* const text = body->getChild(4)->getChild(1);
		Assert::IsTrue(text->getKind() == yca::NodeKind::NullLiteral && text->getType() == yca::ValueType::String16 && !isNullable(text));
	}

	/// <summary>参照する DLL の、null を許す型。</summary>
	TEST_METHOD(References)
	{
		const std::string base = metadataOf({ packageRecord("a"), classRecord(0, 1, "K", 16, { { "x", 1, "int32", 0, 1, 8 } }, { { 1, {} } }, {}) });
		const std::string library = metadataOf({ packageRecord("b"), externalRecord("0.dll", "a", "K"),
			interfaceRecord(0, 1, "I", {}, {}, { { "m", 1, 0, { "a.K?" }, "" } }),
			classRecord(0, 1, "B", 24, { { "next", 1, "b.B?", 1, 1, 8 }, { "k", 1, "a.K?", 1, 1, 16 } }, { { 1, { "a.K?" } } }, {}),
			functionRecord(0, 1, "find", { "array<$a.K?>", "array<int32>?" }, "a.K?") });
		const auto codes = [&](std::string_view source, const std::string& first) { return Analysis({ "package p; using a; using b;\n" + std::string(source) }, {}, { first, library }).codes(); };
		Assert::AreEqual(std::string(), codes("public func f() { const $b: B = new(null); const $l: array<$K?> = [null]; const k = find(l, null); if (k is not null) k.x; const n: B? = b.next; if (n is null) { return; } n.next; b.k = new(); b.next = null; }\n"
			"public class C: I { public method m(k: K?) { } }", base));
		Assert::AreEqual(std::string("3006e@2 3006e@3 3000d@4 30044@5"), codes("public func f(b: B, l: array<$K?>, m: array<$K>) { find(l, null).x;\nb.k.x;\nfind(m, null); }\npublic class C: I { public method m(k: K) { } }", base));
		// クラスではない型に変わった場合
		Assert::AreEqual(std::string("3005c@2"), codes("public func f(b: B) { b.k; }", metadataOf({ packageRecord("a"), structRecord(0, 1, "K", "", { { "x", "int32" } }) })));
	}

	/// <summary>壊れたメタデータを拒否すること。</summary>
	TEST_METHOD(InvalidMetadata)
	{
		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata, std::string_view name = "") {
			Assert::AreEqual(static_cast<int>(expected), static_cast<int>(addReference(*analyzer, "a.dll", metadata)), std::wstring(name.begin(), name.end()).c_str());
		};
		const auto library = [](std::string_view type) {
			return metadataOf({ packageRecord("p"), externalRecord("b.dll", "q", "X"), structRecord(0, 1, "S", "", { { "x", "int8" } }),
				classRecord(0, 1, "C", 8, {}, { { 1, {} } }, {}), functionRecord(0, 1, "f", { std::string(type) }) });
		};
		for (const char* type : { "p.C?", "q.X?", "array<int32>?", "array<$p.C?>", "array<const $q.X?>?", "p.C", "int32" }) check(yca::Status::Ok, library(type), type);
		for (const char* type : { "?", "int32?", "string16?", "p.S?", "p.C??", "p.C ?", "p.?C", "array<int32?>", "array<p.C?>", "array<$p.C>??", "array<int32>?>", "array?<int32>", "array<$p.C?", "$p.C?", "p.Z?", "array<array<int8>?>", "array<$array<int8>?>" }) {
			check(yca::Status::InvalidMetadata, library(type), type);
		}
		// 構造体のフィールドと、継承元
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("p"), externalRecord("b.dll", "q", "X"), classRecord(0, 1, "C", 8, {}, { { 1, {} } }, {}, "q.X?") }));
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("p"), externalRecord("b.dll", "q", "X"), interfaceRecord(0, 1, "I", { "q.X?" }, {}, {}) }));
		// 「?」の有無だけが違うコンストラクタ
		const auto constructors = [](std::string_view first, std::string_view second) {
			return metadataOf({ packageRecord("p"), classRecord(0, 1, "C", 8, {}, { { 1, { std::string(first) } }, { 1, { std::string(second) } } }, {}) });
		};
		check(yca::Status::InvalidMetadata, constructors("p.C", "p.C?"));
		check(yca::Status::Ok, constructors("array<$p.C>", "array<$p.C?>"));

		const std::string valid = library("array<const $p.C?>?");
		for (size_t length = 24; length < valid.size(); ++length) {
			std::string cut = valid.substr(0, length);
			cut.replace(12, 4, little(static_cast<uint32_t>(length)));
			check(yca::Status::InvalidMetadata, cut);
		}
		for (size_t i = 0; i < valid.size(); ++i) {
			for (const char mask : { '\xFF', '\x01', '\x02' }) {
				std::string broken = valid;
				broken[i] ^= mask;
				addReference(*analyzer, "a.dll", broken);
			}
		}
	}

private:
	/// <summary>クラスや引数の宣言を付けて、関数の本体のエラーを調べる。本体は 6 行目から始まる。</summary>
	/// <param name="expected">エラーのコードと行。</param>
	/// <param name="body">本体。</param>
	/// <param name="known">本体に、確認の仕組みとは関係のないエラーが含まれる場合の、コードと行。</param>
	static void check(std::string_view expected, std::string_view body, std::string_view known = "")
	{
		std::string codes(known);
		if (!codes.empty() && !expected.empty()) codes += ' ';
		assertCodes(codes + std::string(expected), "package p; public interface I { } public class C: I { public prop x: int32 = 0; public prop $next: C? = null; public method go() { } } public struct T { s: string; }\n"
			"public class O { public prop $next: C? = null; } public func new2(): C { new2() } public func $made(): C? { null } public func nothing() { } public func text(s: string) { }\n"
			"public func own($c: C?) { } public func borrow(c: C?) { } public func strict(c: C) { } public func back(c: C?): C? { c } public func eat($c: C): bool { true }\n"
			"public func f(b: bool, c: C, n: C?, m: C?, $q: C, $k2: C?, j: I, a: int32[]?, l: array<$C?>, o: O, s: string) {\n\n"
			+ std::string(body) + "\n}");
	}
};

/// <summary>例外処理のテスト。</summary>
TEST_CLASS(ExceptionTests)
{
public:
	/// <summary>仕様書（exception.md）の例のうち、エラーのないもの。</summary>
	TEST_METHOD(Examples)
	{
		assertCodes("", "package example.app;\nusing system;\npublic class ParseException: Exception {\n	public readonly prop position: int32;\n"
			"	public ParseException(message: string16, pos: int32): base(message) {\n		position = pos;\n	}\n}\n"
			"public func parse(text: string16): int32 {\n	if (text is null) {\n		throw<ParseException> new(\"文字列がありません\"u16, 0);\n	}\n	100\n}\n"
			"public func parseOrDefault(text: string16): int32 {\n	try {\n		parse(text)\n	} catch (e: ParseException) {\n		return -1;\n	}\n}\n"
			"public func check(a: int32): int32 {\n	if (a < 0) {\n		throw<ArgumentException> new(\"負の値です\"u16);\n	} else {\n		a\n	}\n}\n"
			"public func valueSample(text: string16): int32 {\n	const n: int32 = try {\n		parse(text)\n	} catch (e: ParseException) {\n		return -1;\n	} finally {\n		parse(text);\n	};\n	n * 2\n}\n"
			"public func replaceSample() {\n	try { try { throw<ParseException> new(\"A\"u16, 0); } finally { throw<ArgumentException> new(\"B\"u16); } } catch (e: ArgumentException) { }\n}");
	}

	/// <summary>組み込みの例外クラス。</summary>
	TEST_METHOD(Builtins)
	{
		for (const char* name : { "Exception", "ArgumentException", "IndexOutOfRangeException", "DivideByZeroException", "OverflowException", "OutOfMemoryException" }) {
			const std::string text = name;
			assertCodes("", "package p; using system; public func f() { const $a: " + text + " = new(); const $b: " + text + " = new(\"x\"u16); const m: string16 = b.message; const c: Exception = a; throw $b; }");
			// using が無くても、完全修飾名で使える
			assertCodes("", "package p; public func f() { try { throw<system." + text + "> new(); } catch (e: system." + text + ") { throw; } }");
			assertCodes("30006@2 30006@3", "package p; public func f() {\nthrow<" + text + "> new();\nthrow<systems." + text + "> new(); }");
			assertCodes("30005@2", "package system;\npublic class " + text + " { }");
			assertCodes("", "package p; public class " + text + " { }");
		}
		// message は string16 で、書き換えられない
		assertCodes("30035@2 3000c@3 3004a@4", "package p; using system; public func f(e: Exception) {\ne.message = null;\nconst s: string8 = e.message;\nthrow<Exception> new(\"a\"u8); }");
		yca::Options options;
		options.stringType = yca::StringType::String8;
		Assert::AreEqual(std::string("3000c@2"), Analysis({ "package p; using system; public func f(e: Exception) { const s: string16 = e.message;\nconst t: string = e.message; }" }, options).codes());
		// 別のパッケージの同じ名前とは、using したときに区別できない
		assertCodes("30008@2", "package p; using system; public class Exception { } public func f(\ne: Exception) { }");
		assertCodes("", "package system; public class Other: Exception { } public func f() { throw<Other> new(); }");
	}

	/// <summary>組み込みクラスの構文木は、ソースに含めずに返すこと。</summary>
	TEST_METHOD(BuiltinRoot)
	{
		const Analysis analysis({ "package p; using system; public func f() { throw<ArgumentException> new(); }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::InvalidArgument, analysis.result().getBuiltinRoot(nullptr));
		assertStatus(yca::Status::Ok, analysis.result().getBuiltinRoot(&root));
		Assert::IsTrue(root->getKind() == yca::NodeKind::CompilationUnit);
		Assert::AreEqual(7u, root->getChildCount());
		Assert::AreEqual(std::string("Exception"), textOf(root->getChild(1)));
		assertStatus(yca::Status::InvalidArgument, analysis.result().getRoot(1, &root));
		assertStatus(yca::Status::InvalidState, Analysis({ "package p" }).result().getBuiltinRoot(&root));
		Assert::IsNull(root);
		// ソースが無い場合も、使える
		assertStatus(yca::Status::Ok, Analysis({}).result().getBuiltinRoot(&root));
		yca::Options options;
		options.requireEntrypoint = 1;
		Assert::AreEqual(std::string(), Analysis({}, options).errors());
	}

	/// <summary>再解析しても、組み込みクラスが前のソースの宣言を指さないこと。</summary>
	TEST_METHOD(Reanalysis)
	{
		yca::Options options;
		yca::IEditableAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateEditableAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> owner(created);
		const std::string source = "package p; using system; public class E: Exception { } public func f() { try { throw<E> new(); } catch (e: Exception) { } }";
		assertStatus(yca::Status::Ok, created->addSource("a.y", 3, source.data(), static_cast<uint32_t>(source.size())));
		for (int i = 0; i < 3; ++i) {
			const yca::IResult* result = nullptr;
			assertStatus(yca::Status::Ok, created->reanalyze(&result));
			Assert::IsTrue(result->getCompletedStage() == yca::AnalysisStage::Semantic);
			const yca::Diagnostic* items = nullptr;
			uint32_t count = 0;
			assertStatus(yca::Status::Ok, result->getDiagnostics(&items, &count));
			Assert::AreEqual(0u, count);
		}
	}

	/// <summary>構文の誤りと、その後ろの解析の継続。</summary>
	TEST_METHOD(SyntaxErrors)
	{
		assertBody("", "throw; throw a; throw $a; throw $f(); throw<E> new(1, 2); throw<a.b.E> new(); throw new();");
		assertBody("", "try { } catch { } try { } finally { } try { } catch (e: E) { } catch ($e: a.b.E) { } catch { } finally { } a = try { b } catch { return; } + 1;");
		assertBody("0:2001c(2,1) 0:20005(3,5)", "try { a; }\na = ;");
		assertBody("0:2001d(2,10)", "throw<E> $e;");
		assertBody("0:2001d(2,10) 0:20005(3,5)", "throw<E> ;\na = ;");
		assertBody("0:20001(2,8)", "throw<E?> new();");
		assertBody("0:20001(2,8)", "throw<E<int32>> new();");
		assertBody("0:20004(2,7)", "throw<> new();");
		assertBody("0:20001(2,16) 0:20005(3,5)", "throw<E> new(1)\na = ;");
		assertBody("0:20001(2,4) 0:20005(2,8)", "try a; catch { }");
		assertBody("0:20001(2,14)", "try { } catch a;");
		assertBody("0:20001(2,17) 0:20005(2,25)", "try { } catch (e) { a = ; }");
		assertBody("0:20003(2,16)", "try { } catch () { }");
		assertBody("0:20001(2,20)", "try { } catch (e: E?) { }");
		assertBody("0:20001(2,20)", "try { } catch (e: E, F) { }");
		assertBody("0:20001(2,20)", "try { } catch (e: E[]) { }");
		assertBody("0:20001(2,16)", "try { } finally a;");
		// finally は 1 つだけで、最後に書く
		assertBody("0:20005(2,21)", "try { } finally { } finally { }");
		assertBody("0:20005(2,21)", "try { } finally { } catch { }");
		assertBody("0:20005(2,1) 0:20005(3,5)", "catch { }\na = ;");
	}

	/// <summary>構文木の形。</summary>
	TEST_METHOD(Nodes)
	{
		assertExpression("Throw[(none), (none)], Throw[Move[Name a], (none)], Throw[New[Integer 1], Type a.E[(none)]]", "throw; throw $a; throw<a.E> new(1);");
		assertExpression("Try[Block[Name a], Catch const e[Type E[(none)], Block], Catch const $ e[Type s.E[(none)], Block], Catch[(none), Block], Finally[Block]]",
			"try { a } catch (e: E) { } catch ($e: s.E) { } catch { } finally { }");

		const Analysis analysis({ "package p; using system; public func f(): int32 { const a: int64 = try { 1 } catch ($e: OverflowException) { throw; } catch { throw; }; 0 }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const value = root->getChild(2)->getChild(2)->getChild(0)->getChild(1);
		Assert::IsTrue(value->getKind() == yca::NodeKind::Try && value->getType() == yca::ValueType::Int32 && value->getConvertedType() == yca::ValueType::Int64);
		const yca::INode* const clause = value->getChild(1);
		Assert::IsTrue(clause->getKind() == yca::NodeKind::Catch && clause->getType() == yca::ValueType::Class && textOf(clause->getTypeDeclaration()) == "OverflowException");
		Assert::IsTrue(clause->getChild(1)->getChild(0)->getDeclaration() == clause);
		const yca::INode* const rest = value->getChild(2);
		Assert::IsTrue(textOf(rest->getTypeDeclaration()) == "Exception" && textOf(rest).empty() && rest->getChild(1)->getChild(0)->getDeclaration() == rest);
	}

	/// <summary>名前のトークンの種類。</summary>
	TEST_METHOD(Tokens)
	{
		const Analysis analysis({ "package p; public func f() { try { } catch (e: system.Exception) { e.message; } }" });
		Assert::AreEqual(std::string(), analysis.errors());
		Assert::IsTrue(analysis.token("e").kind == yca::TokenKind::Variable && analysis.token("e", 1).kind == yca::TokenKind::Variable);
		Assert::IsTrue(analysis.token("system").kind == yca::TokenKind::Package);
		Assert::IsTrue(analysis.token("Exception").kind == yca::TokenKind::Class);
	}

	/// <summary>throw の式の型と所有権。</summary>
	TEST_METHOD(Throw)
	{
		check("", "if (b) { throw $x; } if (b) { throw $make(); } if (b) { throw<E> new(1); } if (b) { throw<Exception> new(\"a\"u16); } var $y: E = new(1); throw $y;");
		check("30041@6 3003e@7 3003d@8 3004c@9 30079@10", "throw x;\nthrow e;\nthrow make();\nthrow new(1);\nthrow 1;");
		check("30079@6 30079@7 30079@8 30079@9 30079@10 30079@11", "throw $o;\nthrow<O> new();\nthrow<int32> new();\nthrow \"a\";\nthrow<I> new();\nthrow i;");
		check("3006e@6 3006c@7 30012@8", "throw $q;\nthrow null;\nthrow nothing();");
		check("", "if (q is null) { return; } throw $q;");
		check("3004a@6 30009@7", "throw<E> new();\nthrow<P> new();");
		check("30006@6 30007@7", "throw<Z> new();\nthrow $z;");
		check("30040@6", "eat($x); throw $x;");
		// 式の if
		check("", "throw if (b) $x else $make();");
		// 後ろは到達しない
		check("", "eat($x); throw<E> new(1); x.v;");
	}

	/// <summary>throw で終わる分岐と関数。</summary>
	TEST_METHOD(ThrowFlow)
	{
		const auto value = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; using system; public func f(a: int32, b: bool): int32 {\n" + std::string(body) + "\n}");
		};
		value("", "throw<Exception> new();");
		value("", "if (b) { throw<Exception> new(); } else { a }");
		value("", "if (b) a else throw<Exception> new();");
		value("", "if (b) throw<Exception> new(); else a");
		value("", "const c: int32 = if (b) { throw<Exception> new(); } else { a }; c");
		// すべての分岐が throw でも、エラーではない
		value("", "if (b) { throw<Exception> new(); } else { throw<ArgumentException> new(); } a");
		value("", "if (b) { throw<Exception> new(); } else if (a == 0) { throw<ArgumentException> new(); } else { return 1; } 1");
		value("30011@2", "if (b) { throw<Exception> new(); }");
		value("3002c@2", "if (b) { return 1; } else { return 2; }");
		check("30040@7", "if (b) { eat($x); throw<E> new(1); } x.v; eat($x);\nx.v;");
		check("", "if (q is null) { throw<E> new(1); } q.v;");
		check("", "loop { if (b) { eat($x); throw<E> new(1); } }");
		// 静的でないプロパティの初期値
		assertCodes("", "package p; using system; public func g(): bool { true } public class C { private prop a: int32 = if (g()) 1 else { throw<Exception> new(); }; }");
	}

	/// <summary>catch の型と順番。</summary>
	TEST_METHOD(Catch)
	{
		check("", "try { } catch (y: E) { y.v; } catch (y: ArgumentException) { } catch (y: Exception) { }");
		check("3007a@7 3007a@8", "try { } catch (y: Exception) { }\ncatch (y: E) { }\ncatch { }");
		check("3007a@7", "try { } catch { }\ncatch (y: E) { }");
		check("3007a@7", "try { } catch (y: E) { }\ncatch (z: E) { }");
		check("30079@6 30079@7 30079@8 30079@9", "try { } catch (y: O) { }\ncatch (y: I) { }\ncatch (y: int32) { }\ncatch (y: string) { }");
		check("30006@6", "try { } catch (y: Z) { y.v; }\ncatch (y: E) { }");
		check("30027@6 30027@7", "try { } catch (x: E) { }\ncatch (y: Exception) { var y: int32 = 0; }");
		check("30007@7", "try { } catch (y: E) { y.v; }\ny.v;");
		check("30007@6", "try { var t: int32 = 0; } catch { t; }");
		check("30007@6", "try { var t: int32 = 0; } finally { t; }");
		// 変数は const
		check("30013@6 30013@7", "try { } catch ($y: E) { y = new(1); }\ntry { } catch (y: E) { y = e; }");
		check("30013@6", "try { } catch ($y: E) { x $$ y; }");
		check("", "try { } catch (y: E) { y.v = 1; const z: Exception = y; borrow(y); }");
		check("3003e@6 3003e@7 3005f@8", "try { } catch (y: E) { eat($y); }\ntry { } catch (y: E) { x = y; }\nfor (;;) { try { } catch ($y: E) { const z: E = if (b) { const $w: E = $y; w } else e; } }");
	}

	/// <summary>例外オブジェクトの所有権と再送出。</summary>
	TEST_METHOD(Rethrow)
	{
		check("", "try { } catch (y: E) { if (y.v > 0) { throw; } y.v; } catch ($y: ArgumentException) { throw $y; } catch { throw; }");
		check("30078@6 30078@7 30078@8", "if (b) { throw; }\nif (b) { try { throw; } catch { } }\ntry { } catch { } finally { throw; }");
		check("30040@6", "try { } catch ($y: E) { eat($y); throw; }");
		check("30040@7 30040@8", "try { } catch ($y: E) { if (b) { eat($y); }\nthrow; } catch ($z: Exception) { if (b) { eat2($z); }\nthrow $z; }");
		check("30040@6", "try { } catch (y: E) { try { throw; } catch (z: Exception) { y.v; } }");
		check("30040@6", "try { } catch { try { throw; } catch (z: Exception) { } throw; }");
		check("", "try { } catch (y: E) { try { throw; } catch (z: Exception) { throw; } }");
		check("30078@6", "try { } catch (y: E) { try { } finally { throw; } }");
		check("", "try { } catch (y: E) { try { } finally { try { } catch { throw; } } }");
		check("30043@7", "try { } catch (y: E) { while (b) { try {\nthrow; } catch { } } }");
		check("30043@7", "try { } catch { while (b) { try {\nthrow; } catch { } } }");
		check("", "try { } catch ($y: E) { x = $y; }");
	}

	/// <summary>finally から外に出る文。</summary>
	TEST_METHOD(Finally)
	{
		check("3007b@6 3007b@7", "try { } finally { if (b) { return; } }\ntry { } finally { try { } catch { return; } }");
		check("3007b@6 3007b@7", "while (b) { try { } finally { if (b) { break; } } }\nwhile (b) { try { } finally { if (b) { continue; } } }");
		check("", "while (b) { try { } finally { while (b) { if (b) { break; } if (q is null) { continue; } } } }");
		check("30017@6", "try { } finally { break; }");
		check("", "while (b) { try { if (b) { break; } if (q is null) { continue; } return; } catch { break; } finally { } }");
		check("", "try { } finally { throw<E> new(1); }");
		assertCodes("3007b@2", "package p; public func f(): int32 { try { 1 } finally {\nreturn 2; } }");
	}

	/// <summary>try の値。</summary>
	TEST_METHOD(Value)
	{
		const auto value = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; using system; public func g(a: int32): int32 { a } public func nothing() { } public func $make(): Exception { new() } public func f(a: int32, b: bool, $x: Exception): int32 {\n" + std::string(body) + "\n}");
		};
		value("", "try { g(a) } catch { return 0; }");
		value("", "try { g(a) } catch (e: ArgumentException) { return 0; } catch { throw; } finally { nothing() }");
		value("", "try { g(a) } finally { }");
		value("", "const c: int32 = try { g(a) } catch { return 0; } + 1; g(try { c } catch { throw; })");
		value("", "var s: int32 = 0; while (b) { s += try { g(a) } catch { if (b) { break; } continue; }; } s");
		value("", "try { g(a) } catch { loop { } }");
		value("", "try { g(a) } catch { try { return 1; } catch { throw; } }");
		value("", "try { try { g(a) } catch { throw; } } catch { return 0; }");
		value("", "const c: int64 = try { 1 } finally { }; const d: Exception? = try { null } finally { }; const $e: Exception = try { new() } finally { }; const $h: Exception = try { $make() } catch { throw; }; 0");
		value("", "const c: Exception? = if (b) { try { null } finally { } } else { x }; 0");
		value("30062@2", "0 } public class C { public static prop a: int32 = try { 1 } finally { };");
		// catch と finally の値
		value("3007c@3 3007c@4", "try { g(a) } catch {\n0 } finally {\n0 }");
		value("3007c@3 3007c@4", "try { g(a); } catch {\n0 } finally {\n0 } a");
		value("", "try { nothing() } catch { nothing() } finally { nothing() } a");
		// 正常に終わる catch
		value("3007d@3", "try { g(a) }\ncatch { g(a); }");
		value("3007d@3 3007d@4", "const c: int32 = try { g(a) }\ncatch (e: ArgumentException) { }\ncatch { if (b) { return 0; } }; c");
		value("3007d@2", "try { g(a) } catch { loop { break; } }");
		// 値のない try
		value("3007e@2 3007e@3 3007e@4", "const c: int32 = try { g(a); } catch { };\ng(try { return 1; } catch { return 2; });\n(try { } finally { }); a");
		value("3000c@2 3000e@3", "const c: string = try { a } finally { };\ntry { \"a\" } finally { }");
		// 所有権
		value("3003b@2 3003d@3 3005f@4", "const c: Exception = try { $x } finally { };\nconst d: Exception = try { make() } finally { };\nconst e: Exception = try { const $t: Exception = new(); t } finally { }; 0");
	}

	/// <summary>関数の末尾の値を省略できる try。</summary>
	TEST_METHOD(EndOfFunction)
	{
		const auto value = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; using system; public func f(a: int32, b: bool): int32 {\n" + std::string(body) + "\n}");
		};
		value("", "try { return a; } catch { return 0; }");
		value("", "try { return a; } catch { throw; } finally { }");
		value("", "try { return a; } finally { }");
		value("", "try { loop { } } catch { try { throw; } catch { return 1; } }");
		value("30011@2", "try { return a; } catch { }");
		value("30011@2", "try { } catch { return a; }");
		value("30011@2", "try { } finally { throw<Exception> new(); }");
		value("30011@2", "try { return a; } catch { loop { break; } }");
		value("", "loop { try { break; } catch { continue; } } 1");
		value("30011@2", "loop { try { break; } catch { return 1; } }");
	}

	/// <summary>所有権の移動と try。</summary>
	TEST_METHOD(Moves)
	{
		// 仕様書の例
		check("30040@6 30040@7", "try { nothing(); eat($x); } catch (y: Exception) { x.v; return; }\nx.v;");
		check("30040@6", "try { eat($x); return; } catch { x.v; }");
		check("30040@6", "try { eat($x); throw<E> new(1); } finally { x.v; }");
		check("", "try { eat($x); return; } catch { return; } x.v;");
		check("30040@7", "try { eat($x); return; } catch { }\nx.v;");
		check("30040@7", "try { } catch { eat($x); }\nx.v;");
		check("", "try { } catch { eat($x); return; } x.v;");
		check("30040@6", "try { } catch { eat($x); return; } finally { x.v; }");
		check("30040@7", "try { } finally { eat($x); }\nx.v;");
		check("30040@6", "try { try { eat($x); } catch { return; } finally { } } catch { x.v; }");
		check("30040@6", "try { try { } finally { eat($x); } } catch { x.v; }");
		check("", "try { const $t: E = new(1); eat($t); } catch { }");
		// 繰り返し
		check("30043@7", "while (b) { try {\neat($x); } catch { } }");
		check("30043@7", "while (b) { try {\neat($x); return; } catch { } }");
		check("", "while (b) { try { eat($x); return; } catch { return; } }");
		check("30040@7", "while (b) { try { break; } finally { eat($x); } }\nx.v;");
		check("30040@7", "while (b) { try { if (b) { eat($x); break; } } finally { } x.v; }\nx.v;");
		check("30043@7", "while (b) { try { continue; } finally {\neat($x); } }");
		check("", "while (b) { const $t: E = new(1); try { continue; } finally { eat($t); } }");
		// 外側の finally も通る
		check("30040@7", "while (b) { try { try { break; } finally { } } finally { eat($x); } }\nx.v;");
		check("", "while (b) { try { try { break; } finally { return; } } finally { } }", "3007b@6");
	}

	/// <summary>null の確認と try。</summary>
	TEST_METHOD(Nulls)
	{
		check("", "if (q is null) { return; } try { q.v; } catch { q.v; } finally { q.v; } q.v;");
		check("3006e@6 3006e@7", "if (r is null) { return; } try { r = s; r = e; } catch { r.v; }\nr.v;");
		check("3006e@6", "if (r is null) { return; } try { } catch { r = null; r = e; } finally { r.v; } r.v;");
		check("3006e@6", "if (r is null) { return; } try { r = null; return; } finally { r.v; }");
		check("3006e@6", "try { if (r is null) { return; } } catch { r.v; }");
		check("3006e@7", "try { if (r is null) { return; } r.v; } catch { }\nr.v;");
		check("", "try { if (r is null) { return; } r.v; } catch { return; } r.v;");
		check("", "try { } finally { if (r is null) { r = e; } } r.v;");
		check("3006e@7", "if (r is null) { return; } try { } finally { r = s; }\nr.v;");
		check("3006e@6", "if (k is null) { return; } try { k $$ q; k = new(1); } catch { k.v; }", "", "var $k: E? = new(1); ");
	}

	/// <summary>コンストラクタの中の try。</summary>
	TEST_METHOD(Constructors)
	{
		const auto constructor = [](std::string_view expected, std::string_view body) {
			assertCodes(expected, "package p; using system; public func g(): int32 { 1 } public class C { public prop a: int32; public prop $o: Exception; public readonly prop r: int32;\npublic C(b: bool) {\n" + std::string(body) + "\n} }");
		};
		constructor("", "try { a = g(); o = new(); } catch { a = 0; o = new(); } r = 1;");
		constructor("", "try { } finally { a = g(); o = new(); } r = 1;");
		constructor("30036@2", "o = new(); r = 1; try { a = g(); } catch { }");
		constructor("", "o = new(); r = 1; try { a = g(); } catch { throw; }");
		constructor("3005d@3", "o = new(); r = 1; try { a = g(); } catch { a; throw; }");
		constructor("3005d@3", "o = new(); r = 1; try { a = g(); } finally { a; }");
		constructor("3007f@3 3007f@4 3007f@5", "a = 1; o = new(); try { r = 1; }\ncatch { r = 1; }\nfinally { r = 1; }");
		constructor("", "a = 1; o = new(); const t: int32 = try { g() } catch { 0; throw; }; r = t;");
		// return の経路も、finally を通る
		constructor("", "r = 1; o = new(); try { if (b) { return; } } finally { a = 1; }");
		constructor("30036@2", "r = 1; o = new(); try { if (b) { return; } a = 1; } finally { }");
		constructor("", "r = 1; try { try { if (b) { return; } } finally { a = 1; } } finally { o = new(); }");
	}

	/// <summary>参照する DLL のメタデータで使う、組み込みクラス。</summary>
	TEST_METHOD(References)
	{
		// Exception の大きさは 16 なので、派生クラスのプロパティは 16 から始まる
		const auto libraryOf = [](uint32_t offset, uint32_t size) {
			return metadataOf({ packageRecord("q"), classRecord(0, 1, "E", size, { { "code", 1, "int32", 4, 1, offset }, { "inner", 1, "system.Exception?", 1, 1, offset + 8 } },
				{ { 1, { "$system.ArgumentException" } } }, { { "make", 1, 1, { "system.Exception" }, "$system.Exception" } }, "system.Exception"),
				functionRecord(0, 1, "f", { "system.OverflowException", "array<system.Exception>?" }, "system.Exception") });
		};
		const std::string library = libraryOf(16, 32);
		const std::string head = "package p; using system; using q; public class D: E { public D(): base(new()) { } } public func g(x: OverflowException, $a: ArgumentException) {\n";
		const auto codes = [&](const std::string& body) { return Analysis({ head + body + "\n}" }, {}, { library }).codes(); };
		Assert::AreEqual(std::string(), codes("try { f(x, null); throw<D> new(); } catch (e: D) { e.code; } catch (e: E) { e.message; e.inner = E.$make(e); } catch (e: Exception) { }"));
		Assert::AreEqual(std::string(), codes("const $e: E = new($a); const b: Exception = e; throw $e;"));
		Assert::AreEqual(std::string("3007a@3"), codes("try { f(x, null); } catch (e: E) { }\ncatch (e: D) { }"));

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		check(yca::Status::Ok, library);
		// 基底クラスと重なる位置。別の DLL の基底クラスと同じく、使った場所で報告する
		check(yca::Status::Ok, libraryOf(8, 32));
		Assert::AreEqual(std::string("3005c@2"), Analysis({ "package p; using q; public func g(\ne: E) { }" }, {}, { libraryOf(8, 32) }).codes());
		// 無いクラス。組み込みクラスと同じ名前の宣言
		const std::vector<ConstructorItem> constructors = { { 1, {} } };
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("q"), functionRecord(0, 1, "f", { "system.Unknown" }) }));
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("system"), classRecord(0, 1, "Exception", 16, {}, constructors, {}) }));
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("q"), externalRecord("b.dll", "system", "Exception"), functionRecord(0, 1, "f", { "system.Exception" }) }));
		check(yca::Status::Ok, metadataOf({ packageRecord("system"), classRecord(0, 1, "Other", 8, {}, constructors, {}) }));
	}

	/// <summary>深い入れ子でも、短い時間で終わること。</summary>
	TEST_METHOD(LargeSources)
	{
		std::string nested = "eat($x);";
		for (int i = 0; i < 40; ++i) nested = "try { " + nested + " } catch (e" + std::to_string(i) + ": E) { x.v; throw; } finally { while (b) { b; } }";
		const std::string codes = Analysis({ prelude + nested + "\n}" }).codes();
		Assert::AreEqual(std::string("30040@6"), codes.substr(0, 7));
		std::string many;
		for (int i = 0; i < 500; ++i) many += "try { const $t: E = new(1); eat($t); } catch (y: E) { y.v; } finally { nothing(); } ";
		check("", many);
	}

private:
	/// <summary>本体の前に置く宣言。本体は 6 行目から始まる。</summary>
	inline static const std::string prelude = "package p; using system; public interface I { } public class O: I { } public class E: Exception { public prop v: int32 = 0; public E(a: int32) { } }\n"
		"public class P: Exception { private P() { } } public func nothing() { } public func eat($a: E) { } public func eat2($a: Exception) { } public func borrow(a: Exception) { }\n"
		"public func $make(): E { new(1) }\n"
		"public func f(b: bool, $x: E, e: E, $o: O, i: I, $q: E?, r: E?, s: E?) {\n\n";

	/// <summary>クラスや引数の宣言を付けて、関数の本体のエラーを調べる。</summary>
	/// <param name="expected">エラーのコードと行。</param>
	/// <param name="body">本体。</param>
	/// <param name="known">本体に、例外とは関係のないエラーが含まれる場合の、コードと行。</param>
	/// <param name="before">本体の前に置く文。</param>
	static void check(std::string_view expected, std::string_view body, std::string_view known = "", std::string_view before = "")
	{
		std::string codes(known);
		if (!codes.empty() && !expected.empty()) codes += ' ';
		assertCodes(codes + std::string(expected), prelude + std::string(before) + std::string(body) + "\n}");
	}
};

/// <summary>COM インタフェースのテスト。</summary>
TEST_CLASS(ComTests)
{
public:
	/// <summary>宣言の構文。com と iid は、宣言の中だけでキーワードになる。</summary>
	TEST_METHOD(Syntax)
	{
		const auto check = [](std::string_view expected, std::string_view declaration) {
			assertCodes(expected, "package p;\n" + std::string(declaration) + "\npublic func after(): int32 { 0 }");
		};
		const std::string head = "public com interface I iid \"12345678-1234-1234-1234-123456789abc\" {\n";
		check("", head + "}");
		check("", head + "public method f(); internal method g(a: int8, b: const handle): double; }");
		check("2000c@2", "com interface I iid \"12345678-1234-1234-1234-123456789abc\" { }");
		check("20001@2", "public com interface I { }");
		check("20001@2", "public com interface I iid { }");
		check("20001@2 20001@2", "public com interface I iid \"12345678-1234-1234-1234-123456789abc\" public method f(); }");
		// 継承元は、報告して読み飛ばす
		check("30072@2", "public com interface I: J iid \"12345678-1234-1234-1234-123456789abc\" { }");
		check("30072@2", "public com interface I iid \"12345678-1234-1234-1234-123456789abc\": J, K { }");
		// 宣言できないメンバー。後ろのメンバーの解析を続ける
		check("30073@3 30073@4 30073@5 30073@6", head + "public prop a: int32;\npublic static method s();\npublic func h();\npublic method $m(): int32;\npublic method ok(a: bool);\n}");
		check("20002@3", head + "public method f() { }\n}");
		// ほかの宣言の閉じかっこが無い場合も、宣言の始まりとして扱う
		check("20001@2", "public class A {\npublic com interface I iid \"12345678-1234-1234-1234-123456789abc\" { }");
		// 名前としても使える
		check("", "public struct com { iid: int32; } public class adopt { public prop com: int32 = 0; } public func f(com: int32, iid: int32): bool { const interface1 = com + iid; com < iid }");
	}

	/// <summary>宣言の検査。</summary>
	TEST_METHOD(Declarations)
	{
		const auto withIid = [](std::string_view iid) { return "package p;\npublic com interface I iid\n" + std::string(iid) + " { }"; };
		assertCodes("", withIid("\"12345678-ABCD-abcd-1234-123456789AbC\""));
		for (const char* iid : { "\"\"", "\"{12345678-1234-1234-1234-123456789abc}\"", "\"123456781234123412341234567890ab\"", "\"12345678-1234-1234-1234-123456789abg\"",
			"\"12345678-1234-1234-1234-123456789abcd\"", "\"1234567-81234-1234-1234-123456789abc\"", "\"12345678-1234-1234-1234-123456789abc\"u8" }) {
			assertCodes("30070@3", withIid(iid));
		}
		const std::string iid = " iid \"12345678-1234-1234-1234-12345678900";
		// 大文字と小文字の違いは、同じ IID とする
		assertCodes("30071@3", "package p;\ninternal com interface I iid \"abcdef00-1234-1234-1234-123456789abc\" { }\ninternal com interface J iid \"ABCDEF00-1234-1234-1234-123456789ABC\" { }");
		assertCodes("30005@3", "package p;\npublic com interface I" + iid + "1\" { }\npublic com interface I" + iid + "2\" { }");
		assertCodes("30073@2 30073@3 30073@4 30073@6", "package p; public com interface I" + iid + "1\" {\npublic method QueryInterface();\npublic method AddRef(): uint32;\npublic method Release();\n"
			"public method f();\npublic method f(a: int32); }");
		const std::string types = "package p; public struct Good { a: int8; b: Inner; } public struct Inner { c: handle; d: double; } public struct Derived: Good { e: uint64; }\n"
			"public struct Bad { a: Good; b: bool; } public struct FromBad: Bad { } public enum E { a } public class C { } public interface N { } internal struct Hidden { a: int8; }\n"
			"public com interface I" + iid + "1\" {\n";
		assertCodes("", types + "public method f(a: int8, b: uint64, c: float, d: double, e: handle, f: Good, g: Derived): Derived; internal method g(a: Hidden); }");
		for (const char* type : { "bool", "char16", "string", "array<int8>", "C", "C?", "N", "I", "E", "Bad", "FromBad" }) {
			assertCodes("30074@5", types + "public method f(a:\n" + type + "); }");
			assertCodes("30074@5", types + "public method f():\n" + type + "; }");
		}
		assertCodes("3005b@5", types + "public method f(a:\nHidden); }");
		assertCodes("30073@5 30073@6", types + "public method f(\n$a: handle);\npublic method g($b: int32); }");
		// COM インタフェースを使えない箇所
		assertCodes("30072@3 30072@4 30064@5 30054@6 30080@7 30080@8", "package p; public com interface I" + iid + "1\" { public method f(); }\n"
			"public class Base { }\npublic class A: Base, I { }\npublic interface J: I { }\nimport \"a.dll\" { public func e(i: I); }\npublic struct S { i: I; }\npublic func f(a: array<I>) { }\npublic func g(a: array<$I?>) { }");
		assertCodes("3005b@3", "package p; internal com interface I" + iid + "1\" { }\npublic func f(\ni: I) { }");
	}

	/// <summary>組み込み操作の検査。</summary>
	TEST_METHOD(Operations)
	{
		const auto check = [](std::string_view expected, const std::string& body) {
			assertCodes(expected, "package p; public com interface I iid \"12345678-1234-1234-1234-123456789001\" { public method f(a: int32): int32; internal method h(); }\n"
				"public com interface J iid \"12345678-1234-1234-1234-123456789002\" { } public class C { } public func $make(): I? { com.adopt<I>(cast<handle>(1)) } public func take($i: I) { }\n"
				"public func f(i: I, n: I?, c: C, p: handle, $o: I) {\n" + body + "\n}");
		};
		check("", "var q: handle = p; const h: int32 = com.query<J>(i, addressof(q)); const $a: J? = com.adopt<J>(q); const b: I? = com.borrow<I>(p); const e: handle = com.pointer(i);"
			" const g: handle = com.iid<I>(); const $r: I = com.addRef<I>(i); take(com.addRef<I>(o)); if (b is not null) { b.f(1); b.h(); com.pointer(b); }");
		check("30006@4", "com.iid<Unknown>();");
		check("30075@4 30075@5 30075@6 30075@7", "com.iid<int32>();\ncom.borrow<C>(p);\ncom.borrow<I?>(p);\ncom.iid();");
		check("30075@4 30075@5 30075@6 30075@7 30075@8", "com.borrow<I>(1);\ncom.pointer(n);\ncom.pointer(p);\ncom.pointer<I>(i);\nconst $x: J = com.addRef<J>(i);");
		check("30076@4 30076@5 30076@7", "com.query<J>(i, p);\ncom.query<J>(i, addressof(f));\nconst q: handle = p; var z: int64 = 0i64;\ncom.query<J>(i, addressof(q));");
		check("30076@4", "var z: int64 = 0i64; com.query<J>(i, addressof(z));");
		check("30077@4 30077@5 30077@6 3003b@7", "com.adopt<I>(p);\nconst x: I? = com.adopt<I>(p);\nif (com.adopt<I>(p) is null) { }\ncom.addRef<I>(i);");
		// 所有権
		check("3003d@4 3003e@5 3003e@6", "const x: I? = make();\nconst $y: I? = com.borrow<I>(p);\ntake(i);");
		check("3003e@4", "const h = com.$pointer(i);");
		check("30040@4", "take($o); o.f(1);");
		// null と変換
		check("3006e@4", "n.f(1);");
		check("3000d@4 3000c@5", "take($make());\nconst j: J = i;");
		check("3005a@4", "i == i;");
		check("30063@4", "sizeof(I);");
	}

	/// <summary>com という名前の宣言がある場合に、既存のソースの意味が変わらないこと。</summary>
	TEST_METHOD(ExistingNames)
	{
		assertCodes("", "package p; public class T { public method pointer(n: int32): int32 { n } public prop adopt: int32 = 1; } public func f(com: T, a: int32, b: int32): int32 { if (com.adopt < a) { com.pointer(1) } else 0 }");
		assertCodes("", "package p; public class com { public func pointer(n: int32): int32 { n } } public func f(): int32 { com.pointer(1) }");
		const Analysis analysis({ "package p; public func f(): int32 { com.pointer(1) }", "package com; public func pointer(n: int32): int32 { n }" });
		Assert::AreEqual(std::string(), analysis.errors());
	}

	/// <summary>ノードとトークン。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis analysis({ "package p; public com interface I iid \"ABCDEF78-1234-1234-1234-123456789abc\" { public method f(a: int32): handle; } "
			"public func g(p: handle): handle { const x: I? = com.borrow<I>(p); if (x is null) { return p; } com.pointer(x); x.f(1) }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const node = root->getChild(1);
		uint32_t length = 0;
		const char* const detail = node->getDetail(&length);
		Assert::AreEqual(std::string("abcdef78-1234-1234-1234-123456789abc"), std::string(detail, length));
		Assert::IsTrue(node->getKind() == yca::NodeKind::ComInterface && textOf(node) == "I" && !node->getChild(0) && node->getChildCount() == 2);
		Assert::IsTrue(node->getChild(1)->getKind() == yca::NodeKind::InterfaceMethod && node->getChild(1)->getAccess() == yca::Access::Public);
		const yca::INode* const body = root->getChild(2)->getChild(2);
		const yca::INode* const borrow = body->getChild(0)->getChild(1);
		Assert::IsTrue(borrow->getKind() == yca::NodeKind::ComOperation && textOf(borrow) == "borrow" && borrow->getType() == yca::ValueType::ComInterface
			&& borrow->getTypeDeclaration() == node && borrow->getChild(0)->getTypeDeclaration() == node && borrow->getChildCount() == 2);
		const yca::INode* const pointer = body->getChild(2)->getChild(0);
		Assert::IsTrue(pointer->getKind() == yca::NodeKind::ComOperation && textOf(pointer) == "pointer" && !pointer->getChild(0) && pointer->getChildCount() == 2
			&& pointer->getType() == yca::ValueType::Handle);
		const auto kindAt = [&](std::string_view text, size_t occurrence) { return static_cast<uint32_t>(analysis.token(text, occurrence).kind); };
		for (const size_t i : { 0, 1, 2 }) Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Keyword), kindAt("com", i));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Keyword), kindAt("iid", 0));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Interface), kindAt("I", 0));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Function), kindAt("borrow", 0));
		Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Function), kindAt("pointer", 0));
	}

	/// <summary>参照する DLL の COM インタフェースと、壊れたメタデータ。</summary>
	TEST_METHOD(References)
	{
		const std::string iid("\x78\x56\x34\x12\x34\x12\x34\x12\x12\x34\x12\x34\x56\x78\x9a\xbc", 16);
		const auto library = [&](const std::vector<MethodItem>& methods, uint8_t visibility = 1, uint16_t minor = 1) {
			return metadataOf({ packageRecord("a"), structRecord(0, 1, "S", "", { { "x", "int8" } }), structRecord(0, 1, "Flag", "", { { "x", "bool" } }),
				comInterfaceRecord(0, visibility, "I", iid, methods), functionRecord(0, 1, "own", {}, "") }, 6, minor);
		};
		const std::vector<MethodItem> methods = { { "f", 1, 0, { "int32", "a.S" }, "a.S" }, { "hidden", 3, 0, {}, "" } };
		Assert::AreEqual(std::string("30009@3 30071@4"), Analysis({ "package p; using a; public func f(i: I): int8 { com.iid<I>(); const s: S = i.f(1, { x = 1i8 }); s.x }\npublic func g(i: I) {\ni.hidden(); }\n"
			"public com interface Same iid \"12345678-1234-3412-1234-56789abc0000\" { } public com interface Other iid \"12345678-1234-1234-1234-123456789abc\" { }" }, {}, { library(methods) }).codes());

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		check(yca::Status::Ok, library(methods));
		check(yca::Status::Ok, library(methods, 3));
		check(yca::Status::InvalidMetadata, library(methods, 1, 0)); // 以前のバージョンには無い種類
		check(yca::Status::InvalidMetadata, library(methods, 2));
		check(yca::Status::InvalidMetadata, library({ methods[0], methods[0] }));
		for (const MethodItem& method : std::vector<MethodItem>{ { "Release", 1, 0, {}, "" }, { "f", 4, 0, {}, "" }, { "f", 1, 1, {}, "" }, { "f", 1, 0, { "bool" }, "" }, { "f", 1, 0, {}, "string16" },
			{ "f", 1, 0, { "a.Flag" }, "" }, { "f", 1, 0, { "a.I" }, "" }, { "f", 1, 0, { "$a.I" }, "" }, { "f", 1, 0, {}, "$a.I" } }) {
			check(yca::Status::InvalidMetadata, library({ method }));
		}
		// 途中で終わっているもの
		check(yca::Status::InvalidMetadata, metadataOf({ packageRecord("a"), metadataRecord(8, little(uint32_t{ 0 }) + metadataText("I") + little(uint8_t{ 1 }) + iid.substr(1)) }, 6, 1));
		// 配列の要素
		const auto withFunction = [&](const std::string& type) { return metadataOf({ packageRecord("a"), comInterfaceRecord(0, 1, "I", iid, {}), functionRecord(0, 1, "f", { type }, "") }, 6, 1); };
		check(yca::Status::Ok, withFunction("a.I?"));
		check(yca::Status::InvalidMetadata, withFunction("array<$a.I>"));
		check(yca::Status::InvalidMetadata, withFunction("array<a.I>"));
	}
};

/// <summary>関数ポインタ型のテスト。</summary>
TEST_CLASS(FunctionPointerTests)
{
public:
	/// <summary>宣言の構文。</summary>
	TEST_METHOD(Syntax)
	{
		const auto check = [](std::string_view expected, std::string_view declaration) {
			assertCodes(expected, "package p;\n" + std::string(declaration) + "\npublic func after(): int32 { 0 }");
		};
		check("", "internal P: func();");
		check("", "public P: func(a: const int32, b: string, c: P?): P?;");
		check("2000c@2", "P: func();");
		check("20001@2", "internal P: func()");
		check("2001b@2", "internal P: func($a: handle);");
		check("20001@2", "internal P: func(a);");
		check("20001@2", "internal P: func;");
		check("20006@2", "internal int32: func();");
		// 型として直接書くことはできない
		for (const char* source : { "internal func f(a: func()) { }", "internal struct S { a: func(); }", "internal func f() { const a: func() = null; }" }) {
			Assert::IsFalse(Analysis({ "package p; " + std::string(source) }).syntaxErrors().empty());
		}
	}

	/// <summary>宣言と、型を使う場所の検査。</summary>
	TEST_METHOD(Declarations)
	{
		const std::string head = "package p; public struct S { a: int8; } public class C { } public interface N { } public com interface I iid \"12345678-1234-1234-1234-123456789001\" { }\n"
			"public P: func(a: int32): int32; internal H: func();\n";
		assertCodes("", head + "public Q: func(a: S, b: string8, c: P, d: P?, e: const bool, f: char16): S; public struct T { p: P?; } public class D { public static prop p: P? = null; public prop q: P? = null; public prop a: int32 = 0; }\n"
			"public func f(a: array<P?>, b: P): P { b } import \"a.dll\" { public func g(p: P, q: P?): P?; }");
		// クラス、インタフェース、配列と、文字列の戻り値
		for (const char* type : { "C", "C?", "N", "I", "array<int32>" }) {
			assertCodes("30064@4", head + "internal Q: func(a:\n" + type + ");");
			assertCodes("30064@4", head + "internal Q: func():\n" + type + ";");
		}
		for (const char* type : { "string8", "string16", "string32" }) assertCodes("3002d@4", head + "internal Q: func():\n" + type + ";");
		// 値が 0 になることのある場所
		assertCodes("30082@3 30082@4 30082@5 30082@6", head + "internal Q: func(): P; internal struct T {\na: P; }\ninternal func f(a: array<P>) { }\nimport \"a.dll\" { internal func g(): P; }");
		// 名前と参照範囲
		assertCodes("30005@4", head + "internal Q: func();\ninternal func Q() { }");
		assertCodes("30005@4", head + "internal Q: func();\ninternal Q: func(a: int32);");
		assertCodes("3005b@3 3005b@4", head + "public Q: func(a: H);\npublic func f(h: H) { }");
		assertCodes("30006@3", head + "internal Q: func(a: Unknown);");
		// COM のメソッドには使えない
		assertCodes("30074@3", head + "internal com interface J iid \"12345678-1234-1234-1234-123456789002\" { public method f(p: P?); }");
		// 所有権は無い
		assertCodes("30060@3", head + "internal func f($p: P) { }");
		// プロパティの初期値
		assertCodes("30062@3 3000c@4 30036@5", head + "internal class D { public static prop p: P? = addressof(one); }\ninternal class E { public static prop p: P = null; }\n"
			"internal class F { public prop p: P; public F() { } }\ninternal func one(a: int32): int32 { a }");
	}

	/// <summary>関数の代入と、ほかの型との変換の検査。</summary>
	TEST_METHOD(Assignment)
	{
		const auto check = [](std::string_view expected, const std::string& body) {
			assertCodes(expected, "package p; internal P: func(a: int32, s: S): int32; internal Same: func(a: int32, s: S): int32; internal N: func(p: P?); internal struct S { a: int8; }\n"
				"internal func one(a: int32, s: S): int32 { a } internal func constant(x: const int, y: S): int { x } internal func wide(a: int64, s: S): int32 { 0 } internal func few(a: int32): int32 { a }\n"
				"internal func none(a: int32, s: S) { } internal func nullable(p: P?) { } internal func required(p: P) { } import \"a.dll\" { internal func imported(a: int32, s: S): int32; }\n"
				"internal class C { public func inClass(a: int32, s: S): int32 { a } public method m(a: int32, s: S): int32 { a }\n"
				"public func test(h: handle, p: P, q: P?, c: C) {\n" + body + "\n} }");
		};
		check("", "var a: P = addressof(one); a = addressof(constant); a = addressof(imported); a = addressof(inClass); a = p; var b: P? = addressof(one); b = p; b = null; b = q; required(p); nullable(p); nullable(addressof(one)); nullable(null);"
			" const n: N = addressof(nullable); const $x: array<P?> = [addressof(one), null, q]; const e: P? = if (true) null else addressof(one); const f: P = if (true) p else addressof(one);");
		check("30081@6 30081@7 30081@8 30081@9", "var a: P = addressof(wide);\na = addressof(few);\na = addressof(none);\nconst n: N = addressof(required);");
		check("30007@6 30007@7 3000c@8", "const a: P = one;\nrequired(one);\nconst local = h; const b: P = addressof(local);");
		check("3000c@6 3000c@7 3000c@8", "const a: P = q;\nrequired(null);\nconst b: Same = p;");
		check("30007@6", "const a: P = addressof(unknown);");
		// 型を省略した変数
		check("", "const a = addressof(one); const b: handle = a; const d = cast<handle>(a);");
		check("3000c@7 30010@8", "const a = addressof(one);\nconst b: P = a;\na(1, { a = 1i8 });");
		// handle との変換
		check("", "const a: handle = p; const b: handle = q; const d: P? = cast<P?>(h); const e: Same? = cast<Same?>(cast<handle>(p));");
		check("40001@6", "const f: handle = if (true) q else h;");
		check("30028@6 3000c@7 30028@8 30028@9 30028@10", "cast<P>(h);\nconst a: P? = h;\ncast<int64>(p);\ncast<P?>(1);\ncast<Same>(p);");
		// 受け取る型が関数ポインタ型の場合は、同じ名前の変数があっても関数を指す
		check("", "const one = 1; const a: P = addressof(one); a(one, { a = 1i8 });");
		check("3000c@6", "const local = 1; const a: P = addressof(local);");
	}

	/// <summary>コンストラクタの引数の addressof は、引数の型が同じものを選ぶこと。</summary>
	TEST_METHOD(Overloads)
	{
		const auto check = [](std::string_view expected, const std::string& body) {
			assertCodes(expected, "package p; internal P: func(a: int32); internal Q: func(a: int64); internal R: func(a: int32); internal func i32(a: int32) { } internal func i64(a: int64) { } internal func i8(a: int8) { }\n"
				"internal class A { public A(p: P) { } public A(q: Q) { } public A(n: int32) { } } internal class B { public B(p: P) { } public B(r: R) { } }\ninternal func f() {\n" + body + "\n}");
		};
		check("", "const $a: A = new(addressof(i32)); const $b: A = new(addressof(i64)); const $c: A = new(1);");
		check("3004a@4", "const $a: A = new(addressof(i8));");
		check("3004a@4", "const $b: A = new(addressof(i32), 1);");
		check("30061@4", "const $b: B = new(addressof(i32));");
	}

	/// <summary>呼び出し、null の確認、比較の検査。</summary>
	TEST_METHOD(Uses)
	{
		const auto check = [](std::string_view expected, const std::string& body) {
			assertCodes(expected, "package p; internal P: func(a: int32): int32; internal V: func(); internal Same: func(a: int32): int32; internal struct S { f: P?; } internal class C { public prop f: P?; public prop g: P; public C(p: P) { f = p; g = p; } }\n"
				"internal func one(a: int32): int32 { a } internal func get(): P { addressof(one) }\ninternal func f(p: P, q: P?, v: V, s: S, c: C, x: array<P?>, same: Same) {\n" + body + "\n}");
		};
		check("", "const a: int32 = p(1) + get()(2) + (p)(3) + c.g(4); v(); p(1i8); if (q is not null) { q(1); const r: P = q; } if (q is null) { return; } q(2);");
		check("3000f@4 3000f@5 3000d@6 3000f@7", "p();\np(1, 2);\np(1i64);\nv(1);");
		check("3006e@4 3006e@5 3006e@6 3006e@7", "q(1);\ns.f(1);\nc.f(1);\nx[0](1);");
		check("3006e@5", "if (c.f is not null) {\nc.f(1); }");
		check("", "const g = s.f; if (g is not null) { g(1); }");
		check("3006f@4", "p is null;");
		// 同じ名前の変数は、関数を隠す
		check("30010@4", "const one = 1; one(1);");
		check("", "const one: P = p; one(1);");
		// 型の名前は呼び出せない
		check("30010@4", "P(1);");
		check("", "const a = p == p && p != q && q == q;");
		check("3001a@4 3001a@5 3002b@6 30029@7 3006c@8", "p == same;\np == cast<handle>(0);\np < p;\np + 1;\np == null;");
		check("", "const n: int64 = sizeof(P);");
	}

	/// <summary>ノードとトークン。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis analysis({ "package p; public P: func(a: int32): P?; internal func g(a: int32): P? { null } internal func f(p: P) { p(1); const q: P = addressof(g); }" });
		Assert::AreEqual(std::string(), analysis.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, analysis.result().getRoot(0, &root));
		const yca::INode* const node = root->getChild(1);
		Assert::IsTrue(node->getKind() == yca::NodeKind::FunctionPointer && textOf(node) == "P" && node->getAccess() == yca::Access::Public && node->getChildCount() == 2);
		Assert::IsTrue(node->getChild(0)->getKind() == yca::NodeKind::ParameterList && node->getChild(1)->getTypeDeclaration() == node);
		const yca::INode* const body = root->getChild(3)->getChild(2);
		const yca::INode* const call = body->getChild(0)->getChild(0);
		Assert::IsTrue(call->getKind() == yca::NodeKind::Call && call->getType() == yca::ValueType::NamedFunctionPointer && call->getTypeDeclaration() == node);
		Assert::IsTrue(call->getChild(0)->getType() == yca::ValueType::NamedFunctionPointer && call->getChild(0)->getTypeDeclaration() == node);
		const yca::INode* const address = body->getChild(1)->getChild(1);
		Assert::IsTrue(address->getKind() == yca::NodeKind::AddressOf && address->getType() == yca::ValueType::NamedFunctionPointer && address->getTypeDeclaration() == node
			&& address->getDeclaration() == root->getChild(2));
		for (const size_t i : { 0, 1, 2, 3, 4 }) Assert::AreEqual(static_cast<uint32_t>(yca::TokenKind::Class), static_cast<uint32_t>(analysis.token("P", i).kind));
	}

	/// <summary>参照する DLL の関数ポインタ型と、壊れたメタデータ。</summary>
	TEST_METHOD(References)
	{
		const auto library = [](const std::vector<std::string>& records, uint16_t minor = 2) {
			std::vector<std::string> all{ packageRecord("a") };
			all.insert(all.end(), records.begin(), records.end());
			return metadataOf(all, 6, minor);
		};
		const std::string pointer = functionPointerRecord(0, 1, "P", { "int32", "a.P?" }, "a.P?");
		const std::string valid = library({ structRecord(0, 1, "S", "", { { "p", "a.P?" } }), pointer, functionPointerRecord(0, 3, "Hidden"),
			functionRecord(0, 1, "match", { "int32", "a.P?" }, "a.P?"), functionRecord(0, 1, "take", { "a.P" }), functionRecord(0, 1, "list", { "array<a.P?>" }) });
		Assert::AreEqual(std::string("30009@2 30081@3 3006e@4"), Analysis({ "package p; using a; public func f(s: S, p: P) { const q: P = addressof(match); take(q); take(addressof(match)); const r = q(1, p); const t = s.p; if (t is not null) { t(1, null); }\n"
			"const h: Hidden? = null;\nconst x: P = addressof(take);\ns.p(1, null); }" }, {}, { valid }).codes());

		// 別の DLL の型の種類が、使えないものだった場合
		const std::string classType = library({ functionPointerRecord(0, 1, "P", { "system.Exception" }), functionRecord(0, 1, "f", { "system.Exception" }) });
		Assert::AreEqual(std::string("3005c@2"), Analysis({ "package p; using a; public func g() {\nconst p: P = addressof(f); }" }, {}, { classType }).codes());

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		check(yca::Status::Ok, valid);
		check(yca::Status::Ok, library({ pointer }, 3));
		// 以前のバージョンには無い種類
		check(yca::Status::InvalidMetadata, library({ pointer }, 0));
		check(yca::Status::InvalidMetadata, library({ pointer }, 1));
		check(yca::Status::InvalidMetadata, library({ pointer, pointer }));
		check(yca::Status::InvalidMetadata, library({ metadataRecord(9, little(uint32_t{ 0 }) + metadataText("P") + little(uint8_t{ 1 })) }));
		// 使えない型
		const std::string types = structRecord(0, 3, "Hidden", "", { { "x", "int8" } });
		for (const auto& [parameter, result] : std::initializer_list<std::pair<std::string, std::string>>{ { "array<int8>", "" }, { "$array<int8>", "" }, { "int8", "array<int8>" }, { "int8", "string16" },
			{ "int8", "a.P" }, { "a.Hidden", "" }, { "int8?", "" } }) {
			check(yca::Status::InvalidMetadata, library({ types, pointer, functionPointerRecord(0, 1, "Q", { parameter }, result) }));
		}
		// 値が 0 になることのある場所
		check(yca::Status::InvalidMetadata, library({ structRecord(0, 1, "S", "", { { "p", "a.P" } }), pointer }));
		check(yca::Status::InvalidMetadata, library({ pointer, functionRecord(0, 1, "f", { "array<a.P>" }) }));
	}
};

/// <summary>文字列の操作と所有権、文字リテラルのテスト。</summary>
TEST_CLASS(StringTests)
{
	/// <summary>文字列を使う関数の本体を解析し、診断を「コード@行」の形で比べる。本体は 2 行目から始まる。</summary>
	static void check(std::string_view expected, std::string_view body)
	{
		const std::string source = "package p; public struct F { s: string; } public class C { public prop $o: string; public prop b: string = null; public prop a: string { get { b } set { } } public C($s: string) { o = $s; } } "
			"public interface I { prop v: string; } public func own($s: string) { } public func use(s: string) { } public func $make(): string { null } public func get(): string { null } public func text($s: string, k: const string, t: string, n: int32, h: handle, c: C, i: I) {\n"
			+ std::string(body) + "\n}";
		Assert::AreEqual(std::string(expected), Analysis({ source }).codes(), std::wstring(body.begin(), body.end()).c_str());
	}

public:
	/// <summary>連結できる型と、結果を受け取る側。</summary>
	TEST_METHOD(Concatenation)
	{
		check("", "var $a: string = t + \"b\"; var $b = a + s + k; own(a + b); use(a + b); use((a + b)); a + b; a += \"x\"; a += a; c.o = t + t; c.o += t; c.a = t + t; (a + b).length; (a + b) == t; a + b is null;");
		check("", "if (n == 1 && t + \"a\" == \"b\") { } const $x: string = if (n == 1) t + \"a\" else new(t); const $y = if (n == 1) { t + \"b\" } else { $make() };");
		// 型の組み合わせ
		check("30018@2 30018@3 30029@4 30029@5 30029@6 30029@7 30029@8 30029@9", "t + \"a\"u8;\n\"a\"u32 + \"a\"u8;\nt + 1;\n1 + t;\nt + 'a';\nt - t;\nt * t;\nt + c;");
		check("30029@2 30018@3 30029@4", "s += 1;\ns += \"a\"u8;\ns -= t;");
		check("3002b@2 3001a@3", "t < t;\nt == \"a\"u8;");
		// 所有者で受け取っていない
		check("3003b@2 3003b@3 3003b@4 3003b@5 3003b@6 3003b@7 3003b@8", "var a = t + t;\nvar b: string = t + t;\nc.b = t + t;\ni.v = t + t;\nvar f: F = { s = t + t };\nuse(if (n == 1) t + t else t);\nconst $x: string[] = [t + t];");
		check("3003b@3 3003b@4", "var f: F = { s = t };\nf.s = t + t;\nvar $x: string[] = new(1); x[0] = t + t;");
		check("3003b@3 3003b@4 3003b@5 3003b@6 3003b@7", "var l = t; var f: F = { s = t }; var $x: string[] = new(1);\nl += t;\nf.s += t;\nx[0] += t;\nc.b += t;\nc.a += t;");
		assertCodes("3003b@2 3003b@3", "package p; public class C { public static prop s: string { get {\nreturn \"a\" + \"b\"; } } public func f(): string {\n\"a\" + \"b\" } }");
		// 変更できないもの
		check("30014@2 3003b@2 30013@4", "k += t;\nconst $a: string = t + t;\na += t;");
		// 連結は所有権を受け取らない
		check("3003b@2 3003b@3 3003b@4", "const $a: string = $s + t;\nconst $b: string = t + $make();\n$make() == t;");
	}

	/// <summary>文字列の所有者と、それを受け取る側。</summary>
	TEST_METHOD(Ownership)
	{
		check("", "var $a: string = null; a = $make(); var r: string = a; r = s; c.b = a; c.a = a; const f: F = { s = a }; use(a); use(make()); own($a); const $x: array<$string> = [$s, null, $make(), new(t)]; x[0] = t + t; r = x[0]; x[1] $$ x[2]; x[0] $$ c.o; const $y: string[] = [r, x[0]]; use(y[0]);");
		check("3003e@2 3003e@3 3003e@4 3003e@5 3003e@6 3003e@7 3003e@8", "var $a: string = \"a\";\na = t;\nown(\"a\");\na = get();\nc.o = c.b;\nconst $x: array<$string> = [t];\nx[0] = \"a\";");
		check("30041@2 30042@3 30041@4 30042@6 30041@7", "var $a: string = s;\nown(s);\na = c.o;\nconst $x: array<$string> = new(1);\nown(x[0]);\na = x[0];");
		check("30040@3 3003c@4 3003c@6 3003e@8 30060@9", "own($s);\nuse(s);\nown(c.$o);\nconst $x: array<$string> = new(1);\nown($x[0]);\nconst $y: string[] = new(1);\nown($y[0]);\n$y[0][0];");
		check("3003d@2 3003d@3 3003e@4", "const $a: string = make();\nconst b: string = make();\nconst $d: string = $get();");
		check("3003e@3 3003e@4 3003e@5 30060@6 30060@6", "var $a: string = null; var l = t; var f: F = { s = t }; const $y: string[] = new(1); var m = 1;\na $$ l;\na $$ f.s;\na $$ y[0];\nm $$ m;");
		assertCodes("3005f@2", "package p; public func f(): string { const $s: string = \"a\" + \"b\";\ns }");
		// 配列の要素の「$」は、型に含める
		check("3000c@3 3000c@4", "const $x: array<$string> = new(1); const $y: string[] = new(1);\nconst a: string[] = x;\nconst b: array<$string> = y;");
		check("", "const $x: array<$string> = new(1); const r: array<const $string> = x; const p: handle = x.handle;");
		assertCodes("2001b@2 2001b@3", "package p; public com interface I iid \"00112233-4455-6677-8899-aabbccddeeff\" { }\nimport \"a.dll\" { internal func f($s: string); }\npublic P: func($s: string);");
		assertCodes("30073@2 30074@2", "package p; public com interface J iid \"00112233-4455-6677-8899-aabbccddeef0\" {\npublic method m($s: string); }");
		// 所有権を渡す関数は、関数ポインタ型の宣言と合わない
		assertCodes("30081@2 30081@3", "package p; public P: func(s: string); public Q: func(h: handle); internal func f($s: string) { } internal func g(s: string) { } public func h() {\nconst a: P = addressof(f);\nconst b: Q = addressof(g); const c: P = addressof(g); }");
	}

	/// <summary>クラスのプロパティと、インタフェースの実装。</summary>
	TEST_METHOD(Properties)
	{
		assertCodes("", "package p; public class C { public prop $a: string = null; public prop $b: string = new(\"b\"); public prop $c: string = \"a\" + \"b\"; public static prop $d: string = null; public prop e: string = \"e\"; public ~C() { const $x: string = $a; } }");
		assertCodes("3003e@2 30062@3 3003e@4", "package p; public class C {\npublic prop $a: string = \"a\";\npublic static prop $b: string = new(\"b\");\npublic static prop $d: string = \"d\"; }");
		assertCodes("20002@2", "package p; public class C {\npublic readonly prop $a: string; public C() { a = null; } }");
		const std::string interfaces = "package p; public interface G { prop v: string { get; } } public interface S { prop v: string; } public class B: G { public prop v: string = null; }\n";
		assertCodes("", interfaces + "public class C: G { public prop $v: string = null; } public class D: S { public prop v: string = null; }");
		assertCodes("3004f@2", interfaces + "public class C: S { public prop $v: string = null; }");
	}

	/// <summary>new() に渡せる引数。</summary>
	TEST_METHOD(Creation)
	{
		check("", "var $a: string = new(\"a\"); a = new(s); a = new(h); a = new(h, n); a = new(h, 3i64); a = new(t + t); a = new(make()); own(new(t)); var $b: string8 = new(\"a\"u8); b = new(h); const m = 1; a = new(addressof(m));");
		check("3004a@3 3004a@4 3004a@5 3004a@6 3004a@7 3004a@8 3004a@9 3004a@10", "var $a: string = null;\na = new();\na = new(null);\na = new(\"a\"u8);\na = new(1);\na = new(h, 1.5);\na = new(s, 1);\na = new(h, 1, 2);\na = new(h, null);");
		check("3003b@2 3003b@3 3003b@4 3003b@5", "var a: string = new(t);\nuse(new(t));\nvar $b: string = new($make());\nvar $d: string = new(new(t));");
		assertCodes("3004c@2", "package p; public func f(t: string) {\nvar $a = new(t); }");
		// 所有権を要求しない文字列型の引数は、コンストラクタの選択で new() の候補にならない
		assertCodes("", "package p; public class T { } public class C { public C($t: T) { } public C(s: string) { } } public class D { public D($s: string) { } public D(n: int32) { } } public func f() { const $c: C = new(new()); const $d: D = new(new(\"a\")); }");
	}

	/// <summary>長さ・添え字・handle・部分文字列。</summary>
	TEST_METHOD(Members)
	{
		check("", "var l: int64 = t.length + \"abc\".length; var p: handle = t.handle; var e: char16 = t[0]; var e8: char8 = \"a\"u8[n]; var e32: char32 = \"a\"u32[1i64]; var $a: string = t.$substring(0, n); use(t.substring(1i8, 2i64)); t.substring(0, 1).length; \"abc\".substring(0, 1)[0]; a = c.o.$substring(0, 1); own((t + t).$substring(0, 1)); (t.substring)(0, 1);");
		check("30049@2 30049@3 30015@4 30015@5 30029@5 30015@6", "t.length = 1;\ns.handle = h;\ns[0] = 'a';\ns[0] += 'a';\ns[0]++;");
		check("3006b@2 3006b@3 30007@4 30007@5 30007@6 30007@7", "t[1.5];\nt[t];\nt.size;\nvar x = t.substring;\nt.substring = 1;\nt.substring.length;");
		check("3000f@2 3000f@3 3000d@4 3000d@5", "t.substring();\nt.substring(1, 2, 3);\nt.substring(1.5, 1);\nt.substring(0, \"a\");");
		check("3003d@2 3003d@3 3003d@4 3003d@5 3003d@6", "var $a: string = t.substring(0, 1);\nvar b: string = t.substring(0, 1);\nown(t.substring(0, 1));\n$s.substring(0, 1);\nuse(if (n == 1) t.substring(0, 1) else t);");
		check("3003b@2 3003b@3", "t.$substring(0, 1);\nuse(t.$substring(0, 1));");
	}

	/// <summary>文字リテラルの型と値、文字の比較。</summary>
	TEST_METHOD(Characters)
	{
		check("", "var a: char16 = 'a'; var b: char8 = 'a'u8; var d: char32 = '😀'u32; a < 'b'; a >= t[0]; b <= b; d > d; a == 'a'; cast<int32>('a');");
		check("30083@2 30083@3 30083@4", "'あ'u8;\n'\\u{80}'u8;\n'😀';");
		check("3000c@2 30019@3 30019@4 3002b@5 30029@6 30029@7", "var a: char16 = 'a'u8;\n'a'u8 < 'a'u16;\n'a' < 1;\n'a' < t;\n'a' + 'b';\n'a' - 1;");
		assertCodes("", "package p; public class C { public static prop c: char = 'a'; public static prop d: char8 = '\\n'u8; }");

		yca::Options options;
		options.charType = yca::CharType::Char8;
		Assert::AreEqual(std::string("30083@3"), Analysis({ "package p; public func f() {\nvar a: char8 = 'a';\n'あ'; }" }, options).codes());
	}

	/// <summary>構文木のノード。</summary>
	TEST_METHOD(Nodes)
	{
		const Analysis valid({ "package p; public func use(s: string) { } public func f(t: string) { const $a: string = t + \"b\"; use(t + \"c\"); const c = 'あ'u16; const $b: string = t.$substring(1, 2); }" });
		Assert::AreEqual(std::string(), valid.errors());
		const yca::INode* root = nullptr;
		assertStatus(yca::Status::Ok, valid.result().getRoot(0, &root));
		const yca::INode* const body = root->getChild(2)->getChild(2);
		// 所有者が受け取る連結だけに、印が付く
		const yca::INode* const owned = body->getChild(0)->getChild(1);
		const yca::INode* const borrowed = body->getChild(1)->getChild(0)->getChild(1);
		Assert::IsTrue(owned->getKind() == yca::NodeKind::Binary && owned->getType() == yca::ValueType::String16 && owned->getFlags() == yca::NodeFlagOwner);
		Assert::IsTrue(borrowed->getKind() == yca::NodeKind::Binary && borrowed->getFlags() == yca::NodeFlagNone);
		const yca::INode* const character = body->getChild(2)->getChild(1);
		Assert::IsTrue(character->getKind() == yca::NodeKind::CharacterLiteral && character->getType() == yca::ValueType::Char16 && character->getIntegerValue() == 0x3042 && textOf(character) == "あ");
		const yca::INode* const substring = body->getChild(3)->getChild(1)->getChild(0);
		Assert::IsTrue(substring->getKind() == yca::NodeKind::Substring && substring->getType() == yca::ValueType::String16 && substring->getChildCount() == 3);
		Assert::IsTrue(substring->getChild(0)->getKind() == yca::NodeKind::Name && substring->getChild(1)->getConvertedType() == yca::ValueType::Int64);
		Assert::IsTrue(valid.token("substring").kind == yca::TokenKind::Method);
	}

	/// <summary>参照する DLL の、文字列型の所有者。以前の形式の番号では読めないこと。</summary>
	TEST_METHOD(References)
	{
		const auto library = [](const std::vector<std::string>& records, uint16_t minor = 3) {
			std::vector<std::string> all{ packageRecord("a") };
			all.insert(all.end(), records.begin(), records.end());
			return metadataOf(all, 6, minor);
		};
		const std::string owners = classRecord(0, 1, "C", 16, { { "s", 1, "string16", 1, 1, 8 }, { "t", 1, "string16", 3, 1, 0 } }, { { 1, { "$string16" } } }, { { "make", 1, 1, { "$string8" }, "$string16" } });
		const std::string valid = library({ owners, functionRecord(0, 1, "list", { "array<$string16>" }) });
		Assert::AreEqual(std::string("3003e@2 3003d@3 3000d@4"), Analysis({ "package p; using a; public func f(t: string, $x: string[]) { const $c: C = new(new(t)); const $m: string = C.$make(new(\"a\"u8)); c.s += m; C.t = $m; C.t = null;\n"
			"c.s = t;\nconst $n: string = C.make(null);\nlist(x); }" }, {}, { valid }).codes());

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		const auto check = [&](yca::Status expected, const std::string& metadata) { assertStatus(expected, addReference(*analyzer, "a.dll", metadata)); };
		check(yca::Status::Ok, valid);
		for (const uint16_t minor : { uint16_t{ 0 }, uint16_t{ 2 } }) {
			check(yca::Status::InvalidMetadata, library({ owners }, minor));
			check(yca::Status::InvalidMetadata, library({ functionRecord(0, 1, "list", { "array<$string16>" }) }, minor));
		}
		// readonly とアクセサ、文字列型ではない静的プロパティ
		check(yca::Status::InvalidMetadata, library({ classRecord(0, 1, "C", 16, { { "s", 1, "string16", 5, 1, 8 } }, {}, {}) }));
		check(yca::Status::InvalidMetadata, library({ classRecord(0, 1, "C", 16, { { "s", 1, "string16", 9, 1, 0 } }, {}, {}) }));
		check(yca::Status::InvalidMetadata, library({ classRecord(0, 1, "C", 16, { { "s", 1, "array<int8>", 3, 1, 0 } }, {}, {}) }));
		check(yca::Status::InvalidMetadata, library({ classRecord(0, 1, "C", 16, {}, {}, { { "f", 1, 1, { "$int8" }, "" } }) }));
		// 継承元
		check(yca::Status::InvalidMetadata, library({ classRecord(0, 1, "C", 16, {}, {}, {}, "string16") }));
		check(yca::Status::InvalidMetadata, library({ interfaceRecord(0, 1, "I", { "string16" }, {}, {}) }));
	}
};

/// <summary>標準ライブラリ（docs/specs/library.md）のテスト。</summary>
TEST_CLASS(LibraryTests)
{
	static constexpr const char* usings = "package p; using system; using system.io; using system.text; ";

public:
	/// <summary>関数の型と所有権。完全修飾名でも使えること。</summary>
	TEST_METHOD(Functions)
	{
		const std::string body = "public func f(h: handle) { Console.write(\"a\"u16); Console.writeLine(null); Console.writeError(\"a\"u16 + \"b\"u16); system.io.Console.writeErrorLine(\"\"u16); const $a: string16 = Console.$readLine();\n"
			"const $b: string8 = Utf16.$toUtf8(a); const $c: string16 = system.text.Utf8.$toUtf16(b); var i: int32 = Utf16.toInt32(a) + Utf8.toInt32(b) + Utf16.toInt32Or(a, 1i32) + Utf8.toInt32Or(b, 1i32);\n"
			"var j: int64 = Utf16.toInt64(a) + Utf8.toInt64(b) + Utf16.toInt64Or(a, 1i32) + Utf8.toInt64Or(b, 1i64); var k: uint64 = Utf16.toUInt64(a) + Utf8.toUInt64(b) + Utf16.toUInt64Or(a, 1u64) + Utf8.toUInt64Or(b, 1u8);\n"
			"const $d: string16 = Utf16.$fromInt64(i); const $e: string16 = Utf16.$fromUInt64(k); const $g: string16 = Utf16.$fromHex(k, i); const $l: string8 = Utf8.$fromInt64(j); const $m: string8 = Utf8.$fromUInt64(1u8); const $n: string8 = Utf8.$fromHex(1u64, 1i32); }\n"
			"public class E: IoException { public E(): base(\"\"u16) { } } public func g(e: IoException): string16 { try { throw<FormatException> new(); } catch (x: FormatException) { } e.message }";
		assertCodes("", usings + body);
		// エイリアスの指定によって、標準ライブラリの型は変わらない
		for (const yca::IntType intType : { yca::IntType::Int32, yca::IntType::Int64 }) {
			for (const yca::StringType stringType : { yca::StringType::String8, yca::StringType::String32 }) {
				yca::Options options;
				options.intType = intType;
				options.stringType = stringType;
				options.charType = stringType == yca::StringType::String8 ? yca::CharType::Char32 : yca::CharType::Char8;
				options.stringNewline = yca::StringNewline::CrLf;
				Assert::AreEqual(std::string(), Analysis({ usings + body }, options).errors());
			}
		}
		assertCodes("3003d@2 3000d@3 3003e@4 30007@5", std::string(usings) + "public func f() {\nconst $a: string16 = Console.readLine();\nConsole.write(\"a\"u8);\nConsole.$write(null);\nUtf8.toUtf8(null); }");
		// using が無い場合
		assertCodes("30007@2", "package p; public func f() {\nConsole.write(null); }");
	}

	/// <summary>インスタンスを作れないことと、内部の関数を使えないこと。</summary>
	TEST_METHOD(Internals)
	{
		assertCodes("30009@2 30009@3 30009@4 30007@5 30006@6 30007@7 30007@8", std::string(usings) + "using library; public func f() {\nconst $a: Console = new();\nConsole.writeTo(1u32, null);\nUtf16.parse(null, 1u64, 1u64);\nadvance(cast<handle>(0), 1i64);\nconst n: ParsedNumber = { status = 1 };\nGetStdHandle(1u32);\nlibrary.advance(cast<handle>(0), 1i64); }");
		assertCodes("30009@2", std::string(usings) + "public class\nD: Utf8 { }");
		// 内部で使う名前を、利用者が使える
		assertCodes("", std::string(usings) + "using library; import \"kernel32.dll\" { internal func WriteFile(a: int32); } public func f() { WriteFile(1); }");
	}

	/// <summary>標準ライブラリと同じパッケージへの定義の追加と、名前の重複。</summary>
	TEST_METHOD(SamePackage)
	{
		assertCodes("30005@2 30005@3", "package system.io;\npublic class Console { }\npublic func IoException() { }");
		assertCodes("30005@2 30005@3 30005@4", "package system.text;\npublic struct Utf8 { a: int32; }\npublic class Utf16 { }\npublic class FormatException { }");
		// 標準ライブラリの中の名前の意味は、利用者の定義では変わらない
		assertCodes("", "package system.io; public func advance(a: int32) { } public class Utf16 { } public struct Exception { a: int32; } public func GetStdHandle() { } public func f() { Console.write(null); advance(1); }");
		assertCodes("", "package library; public func advance(a: int32): int32 { a } public func f() { advance(1); }");
		assertCodes("30008@2", "package p; using system.io; public class Console { } public func f(\nc: Console) { system.io.Console.write(null); }");
	}

	/// <summary>参照する DLL が、標準ライブラリの例外クラスを使う場合と、同じ名前のクラスを宣言している場合。</summary>
	TEST_METHOD(References)
	{
		const std::string users = metadataOf({ packageRecord("a"), functionRecord(0, 1, "f", { "system.io.IoException" }), functionRecord(0, 1, "g", { "system.text.FormatException" }) });
		Assert::AreEqual(std::string("3000d@2"), Analysis({ "package p; using a; using system.io; using system.text; public func h(e: IoException, x: FormatException) { f(e); g(x);\nf(x); }" }, {}, { users }).codes());

		const std::string owners = metadataOf({ packageRecord("system.text"), classRecord(0, 1, "FormatException", 8, {}, { { 1, {} } }, {}), classRecord(0, 1, "Utf8", 8, {}, { { 1, {} } }, {}), functionRecord(0, 1, "f", { "system.text.FormatException" }) });
		Assert::AreEqual(std::string(), Analysis({ "package p; using system.text; public func h() { Utf16.toInt32(\"1\"u16); }" }, {}, { owners }).codes());
		Assert::AreEqual(std::string("30008@2 30008@3"), Analysis({ "package p; using system.text; public func h() {\nUtf8.toInt32(null); }\npublic func g(e: FormatException) { }" }, {}, { owners }).codes());

		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		for (const char* name : { "system.io.Exception", "system.text.IoException", "system.io.Console", "IoException" }) {
			assertStatus(yca::Status::InvalidMetadata, addReference(*analyzer, "a.dll", metadataOf({ packageRecord("a"), functionRecord(0, 1, "f", { name }) })));
		}
	}

	/// <summary>標準ライブラリの構文木と、使用箇所のトークン。</summary>
	TEST_METHOD(Roots)
	{
		const Analysis analysis({ "package p; using system.io; public func f() { Console.write(null); }" });
		const yca::IResult& result = analysis.result();
		const yca::INode* root = nullptr;
		Assert::AreEqual(3u, result.getLibraryCount());
		assertStatus(yca::Status::InvalidArgument, result.getLibraryRoot(0, nullptr));
		assertStatus(yca::Status::InvalidArgument, result.getLibraryRoot(3, &root));
		for (uint32_t i = 0; i < 3; ++i) {
			assertStatus(yca::Status::Ok, result.getLibraryRoot(i, &root));
			Assert::IsTrue(root->getKind() == yca::NodeKind::CompilationUnit);
			Assert::AreEqual(std::string(i == 0 ? "$library" : i == 1 ? "system.io" : "system.text"), textOf(root->getChild(0)));
		}
		assertStatus(yca::Status::InvalidState, Analysis({ "package p" }).result().getLibraryRoot(0, &root));
		Assert::IsNull(root);
		assertStatus(yca::Status::InvalidArgument, result.getRoot(1, &root));
		Assert::IsTrue(analysis.token("Console").kind == yca::TokenKind::Class);
		Assert::IsTrue(analysis.token("write").kind == yca::TokenKind::Function);
	}

	/// <summary>ソースを変えて解析し直しても、標準ライブラリを使えること。</summary>
	TEST_METHOD(Reanalysis)
	{
		const yca::Options options;
		yca::IAnalyzer* created = nullptr;
		assertStatus(yca::Status::Ok, ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		const std::unique_ptr<yca::IAnalyzer, Releaser> analyzer(created);
		auto& editable = static_cast<yca::IEditableAnalyzer&>(*analyzer);
		const std::string valid = "package p; using system.io; public func f() { Console.write(null); }";
		const std::string invalid = "package system.io; public class Console { } public func f() { }";
		assertStatus(yca::Status::Ok, editable.addSource("a", 1, valid.data(), static_cast<uint32_t>(valid.size())));
		for (int i = 0; i < 3; ++i) {
			const std::string& text = i == 1 ? invalid : valid;
			assertStatus(yca::Status::Ok, editable.updateSource(0, text.data(), static_cast<uint32_t>(text.size())));
			const yca::IResult* result = nullptr;
			assertStatus(yca::Status::Ok, editable.reanalyze(&result));
			const yca::Diagnostic* diagnostics = nullptr;
			uint32_t count = 0;
			assertStatus(yca::Status::Ok, result->getDiagnostics(&diagnostics, &count));
			Assert::AreEqual(i == 1 ? 1u : 0u, count);
		}
	}
};

} // namespace yca_tests
