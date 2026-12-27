// main.cpp : yls の LSP 標準入出力サーバー
#include "pch.h"
#include "yca.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// <summary>LSP の JSON 値。</summary>
struct Value {
	enum class Type { Null, Boolean, Number, String, Array, Object } type = Type::Null;
	bool boolean = false;
	int64_t number = 0;
	std::string string;
	std::vector<Value> array;
	std::map<std::string, Value> object;
	/// <summary>文字列値を作る。</summary>
	static Value text(std::string v) { Value r; r.type = Type::String; r.string = std::move(v); return r; }
	/// <summary>整数値を作る。</summary>
	static Value integer(int64_t v) { Value r; r.type = Type::Number; r.number = v; return r; }
	/// <summary>真偽値を作る。</summary>
	static Value flag(bool v) { Value r; r.type = Type::Boolean; r.boolean = v; return r; }
	/// <summary>配列値を作る。</summary>
	static Value list() { Value r; r.type = Type::Array; return r; }
	/// <summary>オブジェクト値を作る。</summary>
	static Value record() { Value r; r.type = Type::Object; return r; }
	/// <summary>名前で値を取得する。存在しない場合は null。</summary>
	const Value& at(std::string_view key) const { static const Value null; const auto it = object.find(std::string(key)); return it == object.end() ? null : it->second; }
	/// <summary>文字列を取得する。</summary>
	std::string_view asText() const { return type == Type::String ? std::string_view(string) : std::string_view{}; }
};

/// <summary>コードポイントを UTF-8 にする。</summary>
void utf8(std::string& out, uint32_t c)
{
	if (c < 0x80) out.push_back(static_cast<char>(c));
	else if (c < 0x800) { out.push_back(static_cast<char>(0xc0 | (c >> 6))); out.push_back(static_cast<char>(0x80 | (c & 63))); }
	else if (c < 0x10000) { out.push_back(static_cast<char>(0xe0 | (c >> 12))); out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63))); out.push_back(static_cast<char>(0x80 | (c & 63))); }
	else { out.push_back(static_cast<char>(0xf0 | (c >> 18))); out.push_back(static_cast<char>(0x80 | ((c >> 12) & 63))); out.push_back(static_cast<char>(0x80 | ((c >> 6) & 63))); out.push_back(static_cast<char>(0x80 | (c & 63))); }
}

/// <summary>入力 JSON を解析する。</summary>
class Parser {
public:
	/// <summary>解析する文字列を指定する。</summary>
	explicit Parser(std::string_view input) : input_(input) {}
	/// <summary>JSON 値を 1 つ読む。</summary>
	Value parse() { Value v = read(0); space(); if (offset_ != input_.size()) throw std::runtime_error("JSON trailing data"); return v; }
private:
	/// <summary>空白を飛ばす。</summary>
	void space() { while (offset_ < input_.size() && (input_[offset_] == ' ' || input_[offset_] == '\r' || input_[offset_] == '\n' || input_[offset_] == '\t')) ++offset_; }
	/// <summary>次の文字を読む。</summary>
	char take() { if (offset_ >= input_.size()) throw std::runtime_error("JSON truncated"); return input_[offset_++]; }
	/// <summary>文字を確認する。</summary>
	void expect(char c) { if (take() != c) throw std::runtime_error("JSON syntax"); }
	/// <summary>Unicode エスケープの 4 桁を読む。</summary>
	uint32_t hex()
	{
		uint32_t v = 0;
		for (int i = 0; i < 4; ++i) { char c = take(); v <<= 4; if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10; else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else throw std::runtime_error("JSON escape"); }
		return v;
	}
	/// <summary>JSON 文字列を読む。</summary>
	std::string str()
	{
		expect('"'); std::string out;
		while (true) {
			unsigned char c = static_cast<unsigned char>(take()); if (c == '"') return out; if (c < 0x20) throw std::runtime_error("JSON control");
			if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
			switch (c = static_cast<unsigned char>(take())) {
			case '"': case '\\': case '/': out.push_back(static_cast<char>(c)); break;
			case 'n': out.push_back('\n'); break; case 'r': out.push_back('\r'); break; case 't': out.push_back('\t'); break;
			case 'b': out.push_back('\b'); break; case 'f': out.push_back('\f'); break;
			case 'u': { uint32_t code = hex(); if (code >= 0xd800 && code <= 0xdbff) { expect('\\'); expect('u'); uint32_t low = hex(); if (low < 0xdc00 || low > 0xdfff) throw std::runtime_error("JSON surrogate"); code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00; } else if (code >= 0xdc00 && code <= 0xdfff) throw std::runtime_error("JSON surrogate"); utf8(out, code); break; }
			default: throw std::runtime_error("JSON escape");
			}
		}
	}
	/// <summary>値を再帰的に読む。</summary>
	Value read(uint32_t depth)
	{
		if (depth > 64) throw std::runtime_error("JSON depth"); space(); char c = take();
		if (c == '{') { Value v = Value::record(); space(); if (input_.substr(offset_, 1) == "}") { ++offset_; return v; } while (true) { space(); std::string key = str(); space(); expect(':'); v.object[std::move(key)] = read(depth + 1); space(); char end = take(); if (end == '}') return v; if (end != ',') throw std::runtime_error("JSON object"); } }
		if (c == '[') { Value v = Value::list(); space(); if (input_.substr(offset_, 1) == "]") { ++offset_; return v; } while (true) { v.array.push_back(read(depth + 1)); space(); char end = take(); if (end == ']') return v; if (end != ',') throw std::runtime_error("JSON array"); } }
		if (c == '"') { --offset_; return Value::text(str()); }
		if (c == 't' && input_.substr(offset_ - 1, 4) == "true") { offset_ += 3; return Value::flag(true); }
		if (c == 'f' && input_.substr(offset_ - 1, 5) == "false") { offset_ += 4; return Value::flag(false); }
		if (c == 'n' && input_.substr(offset_ - 1, 4) == "null") { offset_ += 3; return {}; }
		if (c == '-' || (c >= '0' && c <= '9')) { size_t start = offset_ - 1; while (offset_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[offset_]))) ++offset_; std::string digits(input_.substr(start, offset_ - start)); char* end = nullptr; int64_t number = std::strtoll(digits.c_str(), &end, 10); if (*end) throw std::runtime_error("JSON number"); return Value::integer(number); }
		throw std::runtime_error("JSON value");
	}
	std::string_view input_;
	size_t offset_ = 0;
};

/// <summary>JSON 文字列を書き込む。</summary>
void writeString(std::string& out, std::string_view text)
{
	out.push_back('"');
	for (unsigned char c : text) { if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(c)); } else if (c == '\n') out += "\\n"; else if (c == '\r') out += "\\r"; else if (c == '\t') out += "\\t"; else if (c < 0x20) { constexpr char hex[] = "0123456789abcdef"; out += "\\u00"; out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); } else out.push_back(static_cast<char>(c)); }
	out.push_back('"');
}

/// <summary>JSON 値を書き込む。</summary>
void write(std::string& out, const Value& value)
{
	switch (value.type) {
	case Value::Type::Null: out += "null"; break; case Value::Type::Boolean: out += value.boolean ? "true" : "false"; break;
	case Value::Type::Number: out += std::to_string(value.number); break; case Value::Type::String: writeString(out, value.string); break;
	case Value::Type::Array: out.push_back('['); for (size_t i = 0; i < value.array.size(); ++i) { if (i) out.push_back(','); write(out, value.array[i]); } out.push_back(']'); break;
	case Value::Type::Object: out.push_back('{'); for (auto it = value.object.begin(); it != value.object.end(); ++it) { if (it != value.object.begin()) out.push_back(','); writeString(out, it->first); out.push_back(':'); write(out, it->second); } out.push_back('}'); break;
	}
}

/// <summary>Content-Length フレームを読む。EOF は false。</summary>
bool receive(std::string& body)
{
	uint32_t length = 0; bool found = false;
	for (;;) { std::string line; for (;;) { int c = std::getchar(); if (c == EOF) return false; if (c == '\n') break; if (line.size() >= 8192) throw std::runtime_error("LSP header"); line.push_back(static_cast<char>(c)); } if (!line.empty() && line.back() == '\r') line.pop_back(); if (line.empty()) break; size_t colon = line.find(':'); if (colon == std::string::npos) continue; std::string name = line.substr(0, colon); std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); }); if (name == "content-length") { std::string digits = line.substr(colon + 1); char* end = nullptr; unsigned long long size = std::strtoull(digits.c_str(), &end, 10); if (end == digits.c_str() || *end || size > 32 * 1024 * 1024) throw std::runtime_error("LSP length"); length = static_cast<uint32_t>(size); found = true; } }
	if (!found) throw std::runtime_error("LSP missing length"); body.resize(length); if (length && std::fread(body.data(), 1, length, stdin) != length) throw std::runtime_error("LSP body"); return true;
}

/// <summary>LSP フレームを送る。</summary>
void send(const Value& message)
{
	std::string body; write(body, message); std::printf("Content-Length: %zu\r\n\r\n", body.size()); std::fwrite(body.data(), 1, body.size(), stdout); std::fflush(stdout);
}

/// <summary>JSON-RPC 応答を送る。</summary>
void respond(const Value& id, Value result)
{
	Value message = Value::record(); message.object["jsonrpc"] = Value::text("2.0"); message.object["id"] = id; message.object["result"] = std::move(result); send(message);
}

/// <summary>JSON-RPC エラーを送る。</summary>
void respondError(const Value& id, int code, std::string text)
{
	Value error = Value::record(); error.object["code"] = Value::integer(code); error.object["message"] = Value::text(std::move(text)); Value message = Value::record(); message.object["jsonrpc"] = Value::text("2.0"); message.object["id"] = id; message.object["error"] = std::move(error); send(message);
}

/// <summary>JSON-RPC 通知を送る。</summary>
void notify(std::string method, Value params)
{
	Value message = Value::record(); message.object["jsonrpc"] = Value::text("2.0"); message.object["method"] = Value::text(std::move(method)); message.object["params"] = std::move(params); send(message);
}

/// <summary>UTF-8 の次の文字を読む。無効なバイトは 1 バイトとして扱う。</summary>
std::pair<uint32_t, size_t> decode(std::string_view text, size_t offset)
{
	unsigned char first = static_cast<unsigned char>(text[offset]); if (first < 0x80) return { first, 1 };
	size_t count = first >= 0xf0 && first <= 0xf4 ? 4 : first >= 0xe0 && first <= 0xef ? 3 : first >= 0xc2 && first <= 0xdf ? 2 : 1; if (offset + count > text.size()) return { first, 1 };
	uint32_t code = first & (count == 4 ? 7 : count == 3 ? 15 : 31); for (size_t i = 1; i < count; ++i) { unsigned char next = static_cast<unsigned char>(text[offset + i]); if ((next & 0xc0) != 0x80) return { first, 1 }; code = (code << 6) | (next & 63); } return { code, count };
}

/// <summary>バイト位置を行と UTF-16 列に変換する。</summary>
std::pair<uint32_t, uint32_t> position(std::string_view text, size_t end)
{
	uint32_t line = 0, column = 0; for (size_t i = 0; i < std::min(end, text.size());) { if (text[i] == '\r' || text[i] == '\n') { if (text[i] == '\r' && i + 1 < end && text[i + 1] == '\n') ++i; ++line; column = 0; ++i; } else { auto [code, count] = decode(text, i); column += code > 0xffff ? 2 : 1; i += count; } } return { line, column };
}

/// <summary>yca の 1 起点コードポイント列を UTF-16 列に変換する。</summary>
uint32_t diagnosticColumn(std::string_view text, uint32_t line, uint32_t column)
{
	size_t offset = 0; for (uint32_t i = 1; i < line && offset < text.size(); ++i) { size_t end = text.find('\n', offset); offset = end == std::string_view::npos ? text.size() : end + 1; }
	uint32_t result = 0; if (offset == 0 && text.substr(0, 3) == "\xef\xbb\xbf") { offset = 3; result = 1; }
	for (uint32_t i = 1; i < column && offset < text.size() && text[offset] != '\r' && text[offset] != '\n'; ++i) { auto [code, count] = decode(text, offset); result += code > 0xffff ? 2 : 1; offset += count; } return result;
}

/// <summary>LSP 位置を作る。</summary>
Value point(uint32_t line, uint32_t column) { Value v = Value::record(); v.object["line"] = Value::integer(line); v.object["character"] = Value::integer(column); return v; }
/// <summary>LSP 範囲を作る。</summary>
Value range(uint32_t line, uint32_t column, uint32_t length) { Value v = Value::record(); v.object["start"] = point(line, column); v.object["end"] = point(line, column + length); return v; }

/// <summary>yca のトークン種類を LSP 凡例番号にする。</summary>
int tokenType(yca::TokenKind kind)
{
	switch (kind) { case yca::TokenKind::Comment: return 0; case yca::TokenKind::Keyword: return 1; case yca::TokenKind::PrimitiveType: return 2; case yca::TokenKind::Number: return 3; case yca::TokenKind::String: return 4; case yca::TokenKind::Operator: return 5; case yca::TokenKind::Package: return 6; case yca::TokenKind::Class: return 7; case yca::TokenKind::Struct: return 8; case yca::TokenKind::Interface: return 9; case yca::TokenKind::Enum: return 10; case yca::TokenKind::Function: return 11; case yca::TokenKind::Method: return 12; case yca::TokenKind::Property: return 13; case yca::TokenKind::EnumMember: return 14; case yca::TokenKind::Variable: return 15; case yca::TokenKind::Parameter: return 16; default: return -1; }
}

/// <summary>LSP のトークン凡例を作る。</summary>
Value legend()
{
	Value v = Value::record(), types = Value::list(), modifiers = Value::list(); for (const char* name : { "comment", "keyword", "type", "number", "string", "operator", "namespace", "class", "struct", "interface", "enum", "function", "method", "property", "enumMember", "variable", "parameter" }) types.array.push_back(Value::text(name)); for (const char* name : { "declaration", "readonly", "static" }) modifiers.array.push_back(Value::text(name)); v.object["tokenTypes"] = std::move(types); v.object["tokenModifiers"] = std::move(modifiers); return v;
}

/// <summary>開いている文書。</summary>
struct Document { std::string uri, text; int64_t version = 0; };
/// <summary>yca の解析器を解放する。</summary>
struct Releaser { /// <summary>解放する。</summary>
	void operator()(yca::IAnalyzer* a) const noexcept { if (a) a->release(); } };

/// <summary>開いている文書を同じコンパイル単位で解析する LSP セッション。</summary>
class Server {
public:
	/// <summary>JSON-RPC メッセージを処理する。exit は false を返す。</summary>
	bool handle(const Value& message)
	{
		std::string method(message.at("method").asText()); const Value& id = message.at("id"); const Value& params = message.at("params");
		if (method == "initialize") { Value capabilities = Value::record(); capabilities.object["positionEncoding"] = Value::text("utf-16"); capabilities.object["textDocumentSync"] = Value::integer(1); Value semantic = Value::record(); semantic.object["legend"] = legend(); semantic.object["full"] = Value::flag(true); capabilities.object["semanticTokensProvider"] = std::move(semantic); Value result = Value::record(); result.object["capabilities"] = std::move(capabilities); respond(id, std::move(result)); initialized_ = true; return true; }
		if (method == "shutdown") { respond(id, {}); shutdown_ = true; return true; }
		if (method == "exit") return false;
		if (!initialized_ || shutdown_) { if (id.type != Value::Type::Null) respondError(id, -32002, "Server is not initialized"); return true; }
		if (method == "textDocument/didOpen") { const Value& doc = params.at("textDocument"); std::string uri(doc.at("uri").asText()); if (uri.empty()) return true; size_t index = find(uri); Document value{ uri, std::string(doc.at("text").asText()), doc.at("version").number }; if (index == documents_.size()) documents_.push_back(std::move(value)); else documents_[index] = std::move(value); analyze(); return true; }
		if (method == "textDocument/didChange") { const Value& doc = params.at("textDocument"); size_t index = find(doc.at("uri").asText()); if (index == documents_.size()) return true; const Value& changes = params.at("contentChanges"); if (changes.type != Value::Type::Array || changes.array.empty()) return true; for (const Value& change : changes.array) if (change.at("range").type != Value::Type::Null) return true; documents_[index].text = std::string(changes.array.back().at("text").asText()); documents_[index].version = doc.at("version").number; analyze(); return true; }
		if (method == "textDocument/didClose") { std::string uri(params.at("textDocument").at("uri").asText()); size_t index = find(uri); if (index == documents_.size()) return true; documents_.erase(documents_.begin() + index); publish(uri, Value::list()); analyze(); return true; }
		if (method == "textDocument/semanticTokens/full") { size_t index = find(params.at("textDocument").at("uri").asText()); if (index == documents_.size()) { respond(id, {}); return true; } Value result = Value::record(); result.object["data"] = tokens(index); respond(id, std::move(result)); return true; }
		if (id.type != Value::Type::Null) respondError(id, -32601, "Method not found"); return true;
	}
	/// <summary>shutdown を受けたか返す。</summary>
	bool shutdown() const { return shutdown_; }
private:
	/// <summary>URI の文書番号を返す。無い場合は文書数。</summary>
	size_t find(std::string_view uri) const { for (size_t i = 0; i < documents_.size(); ++i) if (documents_[i].uri == uri) return i; return documents_.size(); }
	/// <summary>全ソースを yca で解析し、診断を送る。</summary>
	void analyze()
	{
		analyzer_.reset(); result_ = nullptr; yca::Options options; options.continueOnSyntaxError = 1; yca::IAnalyzer* created = nullptr; if (ycaCreateAnalyzer(YCA_API_VERSION, &options, &created) != yca::Status::Ok) return; analyzer_.reset(created);
		for (const Document& doc : documents_) { if (doc.uri.size() > UINT32_MAX || doc.text.size() > UINT32_MAX || analyzer_->addSource(doc.uri.data(), static_cast<uint32_t>(doc.uri.size()), doc.text.data(), static_cast<uint32_t>(doc.text.size())) != yca::Status::Ok) return; }
		if (analyzer_->analyze(&result_) != yca::Status::Ok) return; const yca::Diagnostic* diagnostics = nullptr; uint32_t count = 0; if (result_->getDiagnostics(&diagnostics, &count) != yca::Status::Ok) return;
		std::vector<Value> all(documents_.size(), Value::list());
		for (uint32_t i = 0; i < count; ++i) { const auto& d = diagnostics[i]; if (d.sourceIndex >= documents_.size()) continue; Value v = Value::record(); uint32_t line = d.line ? d.line - 1 : 0, column = diagnosticColumn(documents_[d.sourceIndex].text, d.line, d.column); v.object["range"] = range(line, column, 1); v.object["severity"] = Value::integer(d.severity == yca::Severity::Warning ? 2 : 1); v.object["code"] = Value::integer(d.code); v.object["source"] = Value::text("yca"); v.object["message"] = Value::text(std::string(d.message, d.messageLength)); all[d.sourceIndex].array.push_back(std::move(v)); }
		for (size_t i = 0; i < documents_.size(); ++i) publish(documents_[i].uri, std::move(all[i]));
	}
	/// <summary>診断を通知する。</summary>
	void publish(const std::string& uri, Value diagnostics)
	{
		Value params = Value::record(); params.object["uri"] = Value::text(uri); params.object["diagnostics"] = std::move(diagnostics); size_t index = find(uri); if (index < documents_.size()) params.object["version"] = Value::integer(documents_[index].version); notify("textDocument/publishDiagnostics", std::move(params));
	}
	/// <summary>トークンを行単位に分割し、UTF-16 の差分形式にする。</summary>
	Value tokens(size_t index) const
	{
		Value data = Value::list(); if (!result_) return data; const yca::Token* items = nullptr; uint32_t count = 0; if (result_->getTokens(static_cast<uint32_t>(index), &items, &count) != yca::Status::Ok) return data; std::string_view source = documents_[index].text; uint32_t previousLine = 0, previousColumn = 0;
		for (uint32_t i = 0; i < count; ++i) { int type = tokenType(items[i].kind); if (type < 0 || items[i].offset > source.size() || items[i].length > source.size() - items[i].offset) continue; size_t offset = items[i].offset, end = offset + items[i].length; while (offset < end) { while (offset < end && (source[offset] == '\r' || source[offset] == '\n')) { if (source[offset] == '\r' && offset + 1 < end && source[offset + 1] == '\n') ++offset; ++offset; } if (offset == end) break; size_t start = offset; while (offset < end && source[offset] != '\r' && source[offset] != '\n') offset += decode(source, offset).second; auto [line, column] = position(source, start); uint32_t length = position(source, offset).second - column; if (!length) continue; uint32_t deltaLine = line - previousLine, deltaColumn = deltaLine ? column : column - previousColumn; for (uint32_t n : { deltaLine, deltaColumn, length, static_cast<uint32_t>(type), items[i].modifiers & 7u }) data.array.push_back(Value::integer(n)); previousLine = line; previousColumn = column; } }
		return data;
	}
	std::vector<Document> documents_;
	std::unique_ptr<yca::IAnalyzer, Releaser> analyzer_;
	const yca::IResult* result_ = nullptr;
	bool initialized_ = false, shutdown_ = false;
};

} // namespace

/// <summary>プログラムの開始位置。</summary>
int wmain(int argc, wchar_t* argv[])
{
	if (argc == 2 && std::wcscmp(argv[1], L"--version") == 0) { std::puts("yls 0.0.1"); return 0; }
	_setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
	Server server;
	try { std::string body; while (receive(body)) { try { if (!server.handle(Parser(body).parse())) return server.shutdown() ? 0 : 1; } catch (const std::exception& e) { std::fprintf(stderr, "yls: %s\n", e.what()); } } }
	catch (const std::exception& e) { std::fprintf(stderr, "yls: %s\n", e.what()); return 1; }
	return server.shutdown() ? 0 : 1;
}
