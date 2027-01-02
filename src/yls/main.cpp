// main.cpp : yls の LSP 標準入出力サーバー
#include "pch.h"
#include "reference_files.h"
#include "workspace.h"
#include "yca.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <io.h>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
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

/// <summary>entrypoint がないエラーの診断コード（docs/specs/errors.md）。</summary>
constexpr uint32_t missingEntrypointCode = 0x00030002;

/// <summary>待ち時間の計算に使う時計。</summary>
using Clock = std::chrono::steady_clock;

/// <summary>変更を受け取ってから解析を始めるまでの時間。その間の変更は、まとめて解析する。</summary>
constexpr std::chrono::milliseconds analysisDelay(200);

/// <summary>受信用のスレッドから解析用のスレッドへ、メッセージを渡すキュー。</summary>
class MessageQueue {
public:
	/// <summary>メッセージを追加する。</summary>
	void push(Value message)
	{
		{
			const std::lock_guard lock(mutex_);
			messages_.push_back(std::move(message));
		}
		changed_.notify_one();
	}

	/// <summary>受信の終わりを伝える。</summary>
	void close()
	{
		{
			const std::lock_guard lock(mutex_);
			isClosed_ = true;
		}
		changed_.notify_one();
	}

	/// <summary>届いているメッセージをすべて取り出す。無い場合は、届くか deadline を過ぎるまで待つ。</summary>
	/// <param name="deadline">待つ期限。無い場合は、届くまで待つ。</param>
	/// <param name="messages">取り出したメッセージ。期限を過ぎた場合は空。</param>
	/// <returns>受信が終わり、残りのメッセージも無い場合は false。</returns>
	bool take(const std::optional<Clock::time_point>& deadline, std::deque<Value>& messages)
	{
		messages.clear();
		std::unique_lock lock(mutex_);
		const auto isReady = [&] { return isClosed_ || !messages_.empty(); };
		if (deadline) changed_.wait_until(lock, *deadline, isReady);
		else changed_.wait(lock, isReady);
		if (messages_.empty()) return !isClosed_;
		messages.swap(messages_);
		return true;
	}

private:
	std::mutex mutex_;
	std::condition_variable changed_;
	std::deque<Value> messages_;
	bool isClosed_ = false;
};

/// <summary>開いている文書。</summary>
struct Document {
	/// <summary>エディターから受け取った URI。</summary>
	std::string uri;
	/// <summary>最新の全文。</summary>
	std::string text;
	/// <summary>版の番号。</summary>
	int64_t version = 0;
	/// <summary>ファイルの pathKey。ファイルではない場合は URI。</summary>
	std::wstring key;
	/// <summary>ディスク上のファイルを指す文書かどうか。</summary>
	bool isFile = false;
};

/// <summary>yca の解析器を解放する。</summary>
struct Releaser { /// <summary>解放する。</summary>
	void operator()(yca::IAnalyzer* a) const noexcept { if (a) a->release(); } };

/// <summary>コンパイル単位に渡すソース。</summary>
struct Input {
	/// <summary>文書の key と同じ形の値。</summary>
	std::wstring key;
	/// <summary>診断の通知に使う URI。</summary>
	std::string uri;
	/// <summary>内容。</summary>
	std::string_view text;
};

/// <summary>コンパイル単位と、最後の解析の結果。</summary>
struct Unit {
	/// <summary>ソースの URI。yca のソース番号の順に並ぶ。</summary>
	std::vector<std::string> uris;
	/// <summary>ソースの key に対応する、yca のソース番号。</summary>
	std::map<std::wstring, uint32_t> indexes;
	/// <summary>ソースごとの LSP の診断。</summary>
	std::vector<Value> diagnostics;
	/// <summary>entrypoint がないエラーの LSP の診断。無い場合は null。</summary>
	Value missingEntrypoint;
	/// <summary>解析結果を所有する解析器。</summary>
	std::unique_ptr<yca::IAnalyzer, Releaser> analyzer;
	/// <summary>解析結果。解析に失敗した場合は nullptr。</summary>
	const yca::IResult* result = nullptr;
	/// <summary>自動参照する y-std.dll が無いことが原因かもしれないエラーがあるかどうか。</summary>
	bool needsStandardLibrary = false;
	/// <summary>解析した後、まだ診断を通知していないかどうか。</summary>
	bool isFresh = false;
};

/// <summary>ワークスペースフォルダと、そのコンパイル単位。</summary>
struct FolderState {
	/// <summary>エディターから受け取った URI。</summary>
	std::string uri;
	/// <summary>設定と入力。</summary>
	yls::Folder folder;
	/// <summary>コンパイル単位。</summary>
	Unit unit;
	/// <summary>最後に通知した設定エラー。エラーが無い場合は空。</summary>
	std::string notifiedError;
	/// <summary>ディスクから読み直す必要があるかどうか。変わっていた場合だけ解析する。</summary>
	bool needsReload = false;
	/// <summary>ディスクの変更が無くても、解析する必要があるかどうか。</summary>
	bool needsAnalysis = false;
};

/// <summary>解析が終わるまで応答を待たせている、セマンティックトークンの要求。</summary>
struct TokenRequest {
	/// <summary>JSON-RPC の id。</summary>
	Value id;
	/// <summary>文書の URI。</summary>
	std::string uri;
};

/// <summary>最後に通知した診断。</summary>
struct Published {
	/// <summary>通知した URI。</summary>
	std::string uri;
	/// <summary>診断の JSON。</summary>
	std::string diagnostics;
};

/// <summary>ワークスペースフォルダと開いている文書を解析する LSP セッション。</summary>
/// <remarks>解析用のスレッドだけで使う。標準出力への送信も、このクラスだけが行う。</remarks>
class Server {
public:
	/// <summary>exit を受けるか受信が終わるまで、メッセージの処理と解析を続ける。</summary>
	/// <returns>shutdown を受けていた場合は true。</returns>
	bool run(MessageQueue& queue)
	{
		std::deque<Value> messages;
		while (queue.take(deadline_, messages)) {
			for (const Value& message : messages) {
				try {
					if (!handle(message)) return shutdown_;
				} catch (const std::exception& e) {
					std::fprintf(stderr, "yls: %s\n", e.what());
				}
			}
			if (deadline_ && *deadline_ <= Clock::now()) advance();
		}
		return shutdown_;
	}
private:
	/// <summary>JSON-RPC メッセージを処理する。exit は false を返す。</summary>
	bool handle(const Value& message)
	{
		const std::string method(message.at("method").asText());
		const Value& id = message.at("id");
		const Value& params = message.at("params");
		if (method == "initialize") {
			initialize(id, params);
			return true;
		}
		if (method == "shutdown") {
			// 終了する場合は、残りの解析をしない
			deadline_.reset();
			for (const TokenRequest& request : tokenRequests_) respond(request.id, {});
			tokenRequests_.clear();
			respond(id, {});
			shutdown_ = true;
			return true;
		}
		if (method == "exit") return false;
		if (!initialized_ || shutdown_) {
			if (id.type != Value::Type::Null) respondError(id, -32002, "Server is not initialized");
			return true;
		}
		if (method == "initialized") schedule();
		else if (method == "textDocument/didOpen") open(params.at("textDocument"));
		else if (method == "textDocument/didChange") change(params);
		else if (method == "textDocument/didSave") save(params.at("textDocument").at("uri").asText());
		else if (method == "textDocument/didClose") close(params.at("textDocument").at("uri").asText());
		else if (method == "workspace/didChangeWorkspaceFolders") changeFolders(params.at("event"));
		else if (method == "workspace/didChangeConfiguration") changeConfiguration(params.at("settings"));
		else if (method == "workspace/didChangeWatchedFiles") changeFiles(params.at("changes"));
		else if (method == "textDocument/semanticTokens/full") requestTokens(id, params.at("textDocument").at("uri").asText());
		else if (id.type != Value::Type::Null) respondError(id, -32601, "Method not found");
		return true;
	}
	/// <summary>initialize に応答し、ワークスペースフォルダを記録する。解析は initialized で始める。</summary>
	void initialize(const Value& id, const Value& params)
	{
		projectPaths_ = params.at("initializationOptions").at("projectPaths");
		const Value& folders = params.at("workspaceFolders");
		if (folders.type == Value::Type::Array) {
			for (const Value& folder : folders.array) addFolder(folder.at("uri").asText());
		} else {
			addFolder(params.at("rootUri").asText());
		}

		Value semantic = Value::record();
		semantic.object["legend"] = legend();
		semantic.object["full"] = Value::flag(true);
		Value folderSupport = Value::record();
		folderSupport.object["supported"] = Value::flag(true);
		folderSupport.object["changeNotifications"] = Value::flag(true);
		Value workspace = Value::record();
		workspace.object["workspaceFolders"] = std::move(folderSupport);
		Value capabilities = Value::record();
		capabilities.object["positionEncoding"] = Value::text("utf-16");
		capabilities.object["textDocumentSync"] = Value::integer(1);
		capabilities.object["semanticTokensProvider"] = std::move(semantic);
		capabilities.object["workspace"] = std::move(workspace);
		Value result = Value::record();
		result.object["capabilities"] = std::move(capabilities);
		respond(id, std::move(result));
		initialized_ = true;
	}

	/// <summary>文書を開く。</summary>
	void open(const Value& value)
	{
		Document document;
		document.uri = value.at("uri").asText();
		document.text = value.at("text").asText();
		document.version = value.at("version").number;
		if (document.uri.empty()) return;
		const std::optional<std::wstring> path = yls::pathFromUri(document.uri);
		document.isFile = path.has_value();
		document.key = path ? yls::pathKey(*path) : yls::toWide(document.uri);
		const std::wstring key = document.key;
		const size_t index = find(document.uri);
		if (index == documents_.size()) documents_.push_back(std::move(document));
		else documents_[index] = std::move(document);
		refresh(key, true);
		changedDocuments_.insert(key);
	}

	/// <summary>文書の全文を置き換える。</summary>
	void change(const Value& params)
	{
		const Value& value = params.at("textDocument");
		const size_t index = find(value.at("uri").asText());
		if (index == documents_.size()) return;
		const Value& changes = params.at("contentChanges");
		if (changes.type != Value::Type::Array || changes.array.empty()) return;
		for (const Value& change : changes.array) if (change.at("range").type != Value::Type::Null) return;
		documents_[index].text = std::string(changes.array.back().at("text").asText());
		documents_[index].version = value.at("version").number;
		refresh(documents_[index].key, false);
		changedDocuments_.insert(documents_[index].key);
	}

	/// <summary>保存された文書を含むフォルダを読み直す。</summary>
	void save(std::string_view uri)
	{
		const size_t index = find(uri);
		if (index == documents_.size()) return;
		const std::wstring& key = documents_[index].key;
		for (const auto& state : folders_) {
			if (state->unit.indexes.contains(key) || yls::isWithin(key, state->folder.key())) state->needsReload = true;
		}
		schedule();
	}

	/// <summary>監視で見つかったファイルの変更を反映する。</summary>
	void changeFiles(const Value& changes)
	{
		constexpr int64_t deleted = 3;
		for (const Value& change : changes.array) {
			const std::optional<std::wstring> path = yls::pathFromUri(change.at("uri").asText());
			if (!path) continue;
			const std::wstring key = yls::pathKey(*path);
			for (const auto& state : folders_) {
				if (state->needsReload || !state->folder.isAffectedBy(key, change.at("type").number == deleted)) continue;
				state->needsReload = true;
				schedule();
			}
		}
	}

	/// <summary>文書を閉じる。フォルダの入力の場合は、ディスクの内容で解析を続ける。</summary>
	void close(std::string_view uri)
	{
		const size_t index = find(uri);
		if (index == documents_.size()) return;
		const std::wstring key = documents_[index].key;
		documents_.erase(documents_.begin() + index);
		refresh(key, true);
	}

	/// <summary>ワークスペースフォルダの追加と削除を反映する。</summary>
	void changeFolders(const Value& event)
	{
		for (const Value& removed : event.at("removed").array) {
			const std::string_view uri = removed.at("uri").asText();
			std::erase_if(folders_, [&](const std::unique_ptr<FolderState>& state) { return state->uri == uri; });
		}
		for (const Value& added : event.at("added").array) {
			addFolder(added.at("uri").asText());
		}
		schedule();
	}

	/// <summary>設定 y-lang.projectPath の変更を反映する。</summary>
	void changeConfiguration(const Value& settings)
	{
		projectPaths_ = settings.at("projectPaths");
		for (const auto& state : folders_) {
			if (state->folder.setProjectPath(projectPath(state->uri))) state->needsReload = true;
		}
		schedule();
	}

	/// <summary>フォルダに指定された y-lang.projectPath の値を返す。無い場合は空。</summary>
	std::wstring projectPath(std::string_view uri) const { return yls::toWide(projectPaths_.at(uri).asText()); }

	/// <summary>ワークスペースフォルダを追加する。ファイルではない URI と、追加済みの場合は何もしない。</summary>
	void addFolder(std::string_view uri)
	{
		const std::optional<std::wstring> path = yls::pathFromUri(uri);
		if (!path || std::any_of(folders_.begin(), folders_.end(), [&](const auto& state) { return state->uri == uri; })) return;
		folders_.push_back(std::make_unique<FolderState>(FolderState{ std::string(uri), yls::Folder(*path, projectPath(uri)), {}, {}, true, true }));
	}

	/// <summary>URI の文書番号を返す。無い場合は文書数。</summary>
	size_t find(std::string_view uri) const { for (size_t i = 0; i < documents_.size(); ++i) if (documents_[i].uri == uri) return i; return documents_.size(); }

	/// <summary>key の文書を返す。開いていない場合は nullptr。</summary>
	const Document* findOpen(const std::wstring& key) const
	{
		const auto it = std::find_if(documents_.begin(), documents_.end(), [&](const Document& document) { return document.key == key; });
		return it == documents_.end() ? nullptr : &*it;
	}

	/// <summary>ソースを解析対象に含むフォルダのうち、そのソースを含む最も内側のフォルダのコンパイル単位を返す。無い場合は nullptr。</summary>
	const Unit* folderUnit(const std::wstring& key) const
	{
		const Unit* result = nullptr;
		size_t depth = 0;
		for (const auto& state : folders_) {
			if (!state->unit.indexes.contains(key)) continue;
			// プロジェクトは、フォルダの外のソースを含むことがある
			const size_t current = yls::isWithin(key, state->folder.key()) ? state->folder.key().size() : 0;
			if (!result || current > depth) {
				result = &state->unit;
				depth = current;
			}
		}
		return result;
	}

	/// <summary>文書の診断とトークンに使うコンパイル単位を返す。無い場合は nullptr。</summary>
	const Unit* ownerOf(const std::wstring& key) const
	{
		if (const Unit* const unit = folderUnit(key)) return unit;
		const auto it = looseUnits_.find(key);
		return it == looseUnits_.end() ? nullptr : &it->second;
	}

	/// <summary>解析を予約する。予約済みの場合は、その時刻にまとめて解析する。</summary>
	void schedule()
	{
		const Clock::time_point now = Clock::now();
		// 解析を始めた後の変更は、新しく待ち直す
		if (!deadline_ || *deadline_ <= now) deadline_ = now + analysisDelay;
	}

	/// <summary>コンパイル単位を 1 つ解析する。すべて最新になった場合は、結果を公開する。</summary>
	/// <remarks>
	/// 1 つずつ解析するのは、間に届いた変更を先に反映するため。変更された単位は解析し直してから公開するので、
	/// 古い内容の解析結果は公開しない。
	/// </remarks>
	void advance()
	{
		try {
			if (analyzeNext()) return;
			publish();
		} catch (const std::exception& e) {
			std::fprintf(stderr, "yls: %s\n", e.what());
			if (hasWork()) return;
		}
		deadline_.reset();
		const std::vector<TokenRequest> requests = std::exchange(tokenRequests_, {});
		for (const TokenRequest& request : requests) respondTokens(request.id, request.uri);
	}

	/// <summary>解析が必要なフォルダがあるかどうかを返す。</summary>
	bool hasWork() const
	{
		return std::any_of(folders_.begin(), folders_.end(), [](const auto& state) { return state->needsReload || state->needsAnalysis; });
	}

	/// <summary>解析が必要なコンパイル単位を 1 つ処理する。無い場合は false を返す。</summary>
	bool analyzeNext()
	{
		for (const auto& state : folders_) {
			if (!state->needsReload && !state->needsAnalysis) continue;
			// 失敗した場合に繰り返さないように、先に消す
			const bool needsReload = std::exchange(state->needsReload, false);
			bool needsAnalysis = std::exchange(state->needsAnalysis, false);
			if ((needsReload || state->folder.isStale()) && reload(*state)) needsAnalysis = true;
			if (needsAnalysis) analyzeFolder(*state);
			return true;
		}
		// どの文書を 1 件ずつ解析するかは、すべてのフォルダの入力が決まってから判断する
		return analyzeLooseUnit();
	}

	/// <summary>文書の変更に影響されるコンパイル単位の解析を予約する。</summary>
	/// <param name="key">開いた、変更した、または閉じた文書。</param>
	/// <param name="fromDisk">フォルダの設定と入力も、ディスクから読み直す場合は true。</param>
	void refresh(const std::wstring& key, bool fromDisk)
	{
		for (const auto& state : folders_) {
			const bool isInput = state->unit.indexes.contains(key);
			const bool isInside = yls::isWithin(key, state->folder.key());
			if (fromDisk && (isInput || isInside)) state->needsReload = true;
			// 設定を読み込めていないフォルダでは、開いている文書が入力になる
			if (isInput || (isInside && !state->folder.settings())) state->needsAnalysis = true;
		}
		schedule();
	}

	/// <summary>エディターに表示するメッセージの種類。値は LSP の MessageType と同じ。</summary>
	enum class MessageType {
		Error = 1,
		Info = 3,
	};

	/// <summary>エディターにメッセージを表示する。</summary>
	static void showMessage(MessageType type, const std::string& message)
	{
		Value params = Value::record();
		params.object["type"] = Value::integer(static_cast<int64_t>(type));
		params.object["message"] = Value::text(message);
		notify("window/showMessage", std::move(params));
	}

	/// <summary>フォルダの設定を使わない解析の設定を返す。y-std.dll の設定エラーは、前に通知した内容と違う場合だけ通知する。</summary>
	const yls::Settings& defaultSettings()
	{
		const yls::Settings& result = defaultSettings_.get();
		const std::string& error = defaultSettings_.error();
		const bool isNotified = error == notifiedDefaultError_
			|| std::any_of(folders_.begin(), folders_.end(), [&](const auto& state) { return state->notifiedError == error; });
		if (!error.empty() && !isNotified) showMessage(MessageType::Error, error);
		notifiedDefaultError_ = error;
		return result;
	}

	/// <summary>y-std.dll が無いことが原因かもしれないエラーがある場合に、そのことを通知する。</summary>
	/// <remarks>名前の入力の途中でもエラーになるので、y-std.dll が見つかるまでは、もう一度通知しない。</remarks>
	void notifyMissingStandardLibrary()
	{
		if (isMissingLibraryNotified_ && !yc::isAutomaticLibraryMissing()) isMissingLibraryNotified_ = false;
		const bool isNeeded = std::any_of(folders_.begin(), folders_.end(), [](const auto& state) { return state->unit.needsStandardLibrary; })
			|| std::any_of(looseUnits_.begin(), looseUnits_.end(), [](const auto& item) { return item.second.needsStandardLibrary; });
		if (!isNeeded || isMissingLibraryNotified_) return;
		showMessage(MessageType::Info, yc::describeMissingStandardLibrary());
		isMissingLibraryNotified_ = true;
	}

	/// <summary>フォルダを読み直す。設定エラーは、前に通知した内容と違う場合だけ通知する。</summary>
	/// <returns>解析結果に影響する変更があった場合は true。</returns>
	static bool reload(FolderState& state)
	{
		auto [error, isChanged] = state.folder.reload();
		if (!error.empty() && error != state.notifiedError) {
			showMessage(MessageType::Error, error);
		}
		state.notifiedError = std::move(error);
		return isChanged;
	}

	/// <summary>フォルダのコンパイル単位を解析する。開いている文書は、ディスクより優先する。</summary>
	void analyzeFolder(FolderState& state)
	{
		std::vector<Input> inputs;
		const yls::Settings* const settings = state.folder.settings();
		if (!settings) {
			// 設定を一度も読み込めていない場合は、フォルダの開いている文書だけを既定値で解析する
			for (const Document& document : documents_) {
				if (document.isFile && yls::isWithin(document.key, state.folder.key())) inputs.push_back({ document.key, document.uri, document.text });
			}
			analyze(state.unit, inputs, defaultSettings());
			return;
		}
		for (const yls::SourceFile& source : settings->sources) {
			const Document* const document = findOpen(source.key);
			if (document) inputs.push_back({ source.key, document->uri, document->text });
			else inputs.push_back({ source.key, yls::uriFromPath(source.path), *source.text });
		}
		analyze(state.unit, inputs, *settings);
	}

	/// <summary>どのフォルダの解析対象でもない文書のうち、解析が必要なものを 1 件解析する。無い場合は false を返す。</summary>
	bool analyzeLooseUnit()
	{
		std::erase_if(looseUnits_, [&](const auto& item) { return !findOpen(item.first) || folderUnit(item.first); });
		for (const Document& document : documents_) {
			if (folderUnit(document.key)) continue;
			const auto [it, isNew] = looseUnits_.try_emplace(document.key);
			const bool isChanged = changedDocuments_.erase(document.key) != 0;
			if (!isNew && !isChanged) continue;
			analyze(it->second, { { document.key, document.uri, document.text } }, defaultSettings());
			return true;
		}
		changedDocuments_.clear();
		return false;
	}

	/// <summary>コンパイル単位を解析し、結果を unit に保存する。失敗した場合は、診断の無い状態にしてログに書く。</summary>
	static void analyze(Unit& unit, const std::vector<Input>& inputs, const yls::Settings& settings)
	{
		unit = Unit{};
		unit.isFresh = true;
		for (const Input& input : inputs) {
			unit.indexes.emplace(input.key, static_cast<uint32_t>(unit.uris.size()));
			unit.uris.push_back(input.uri);
			unit.diagnostics.push_back(Value::list());
		}
		if (inputs.empty()) return;
		try {
			analyzeInputs(unit, inputs, settings);
		} catch (const std::exception& e) {
			// 他のコンパイル単位の解析は続ける
			std::fprintf(stderr, "yls: %s\n", e.what());
		}
	}

	/// <summary>1 件以上のソースを解析し、診断と解析結果を unit に保存する。失敗した場合は例外を投げる。</summary>
	static void analyzeInputs(Unit& unit, const std::vector<Input>& inputs, const yls::Settings& settings)
	{
		yca::Options options = settings.options.analysis;
		options.continueOnSyntaxError = 1;
		// プロジェクトが無い場合は、DLL 用のソースかどうかを判断できない
		options.requireEntrypoint = !settings.project.empty() && settings.options.target == yc::Target::Exe ? 1 : 0;
		yca::IAnalyzer* created = nullptr;
		check(ycaCreateAnalyzer(YCA_API_VERSION, &options, &created));
		unit.analyzer.reset(created);
		for (const yls::Reference& reference : settings.references) {
			check(created->addReference(reference.name.data(), static_cast<uint32_t>(reference.name.size()), reference.metadata.data(), static_cast<uint32_t>(reference.metadata.size())));
		}
		for (const Input& input : inputs) {
			if (input.uri.size() > UINT32_MAX || input.text.size() > UINT32_MAX) throw std::runtime_error("source is too large");
			check(created->addSource(input.uri.data(), static_cast<uint32_t>(input.uri.size()), input.text.data(), static_cast<uint32_t>(input.text.size())));
		}
		const yca::IResult* result = nullptr;
		check(created->analyze(&result));
		const yca::Diagnostic* diagnostics = nullptr;
		uint32_t count = 0;
		check(result->getDiagnostics(&diagnostics, &count));
		unit.result = result;

		for (uint32_t i = 0; i < count; ++i) {
			const yca::Diagnostic& diagnostic = diagnostics[i];
			if (diagnostic.sourceIndex >= inputs.size()) continue;
			bool isWarning = diagnostic.severity == yca::Severity::Warning;
			if (isWarning && !yc::isWarningEnabled(settings.options, diagnostic.code)) continue;
			if (settings.options.warningsAsErrors) isWarning = false;
			if (settings.isStandardLibraryMissing && yc::isMissingNameError(diagnostic.code)) unit.needsStandardLibrary = true;
			// entrypoint がないエラーには、ソース上の位置が無い
			const bool isMissingEntrypoint = diagnostic.code == missingEntrypointCode;
			const uint32_t line = isMissingEntrypoint || diagnostic.line == 0 ? 0 : diagnostic.line - 1;
			const uint32_t column = isMissingEntrypoint ? 0 : diagnosticColumn(inputs[diagnostic.sourceIndex].text, diagnostic.line, diagnostic.column);
			Value value = Value::record();
			value.object["range"] = range(line, column, 1);
			value.object["severity"] = Value::integer(isWarning ? 2 : 1);
			value.object["code"] = Value::integer(diagnostic.code);
			value.object["source"] = Value::text("yca");
			value.object["message"] = Value::text(std::string(diagnostic.message, diagnostic.messageLength));
			if (isMissingEntrypoint) unit.missingEntrypoint = std::move(value);
			else unit.diagnostics[diagnostic.sourceIndex].array.push_back(std::move(value));
		}
	}

	/// <summary>yca の呼び出しが成功したことを確認する。失敗した場合は例外を投げる。</summary>
	static void check(yca::Status status)
	{
		if (status != yca::Status::Ok) throw std::runtime_error("yca status " + std::to_string(static_cast<int32_t>(status)));
	}

	/// <summary>変わった診断を通知し、対象から外れた文書の診断を消す。</summary>
	/// <remarks>解析した開いている文書には、内容が同じでも通知する。エディターがトークンの更新を知るため。</remarks>
	void publish()
	{
		std::map<std::wstring, Published> next;
		std::vector<std::pair<std::wstring, const Document*>> targets;
		const auto add = [&](const std::wstring& key, const std::string& uri, const Value& diagnostics, bool isFresh) {
			const Document* const document = findOpen(key);
			if (!document && diagnostics.array.empty()) return;
			std::string body;
			write(body, diagnostics);
			const auto previous = published_.find(key);
			const bool isSame = previous != published_.end() && previous->second.uri == uri && previous->second.diagnostics == body;
			if (!next.try_emplace(key, Published{ uri, std::move(body) }).second) return;
			if (!isSame || (document && isFresh)) targets.emplace_back(key, document);
		};
		std::map<std::wstring, Value> bodies;
		const auto addUnit = [&](const Unit& unit) {
			for (const auto& [key, index] : unit.indexes) {
				if (ownerOf(key) != &unit) continue;
				bodies[key] = unit.diagnostics[index];
				add(key, unit.uris[index], unit.diagnostics[index], unit.isFresh);
			}
		};
		for (const auto& state : folders_) addUnit(state->unit);
		for (const auto& [key, unit] : looseUnits_) addUnit(unit);
		for (const auto& state : folders_) {
			if (state->unit.missingEntrypoint.type == Value::Type::Null) continue;
			const std::wstring& project = state->folder.settings()->project;
			const std::wstring key = yls::pathKey(project);
			Value diagnostics = Value::list();
			diagnostics.array.push_back(state->unit.missingEntrypoint);
			bodies.try_emplace(key, diagnostics);
			add(key, yls::uriFromPath(project), diagnostics, false);
		}

		for (const auto& [key, previous] : published_) {
			const auto it = next.find(key);
			if (it == next.end() || it->second.uri != previous.uri) send(previous.uri, Value::list(), nullptr);
		}
		for (const auto& [key, document] : targets) send(next.at(key).uri, std::move(bodies.at(key)), document);
		published_ = std::move(next);
		for (const auto& state : folders_) state->unit.isFresh = false;
		for (auto& [key, unit] : looseUnits_) unit.isFresh = false;
		notifyMissingStandardLibrary();
	}

	/// <summary>診断を通知する。</summary>
	/// <param name="uri">対象の URI。</param>
	/// <param name="diagnostics">診断の一覧。</param>
	/// <param name="document">開いている場合の文書。開いていない場合は nullptr。</param>
	static void send(const std::string& uri, Value diagnostics, const Document* document)
	{
		Value params = Value::record();
		params.object["uri"] = Value::text(uri);
		params.object["diagnostics"] = std::move(diagnostics);
		if (document) params.object["version"] = Value::integer(document->version);
		notify("textDocument/publishDiagnostics", std::move(params));
	}

	/// <summary>セマンティックトークンの要求を受ける。解析の予定がある場合は、終わってから応答する。</summary>
	void requestTokens(const Value& id, std::string_view uri)
	{
		if (deadline_) tokenRequests_.push_back({ id, std::string(uri) });
		else respondTokens(id, uri);
	}

	/// <summary>最後に公開した解析結果で、セマンティックトークンの要求に応答する。</summary>
	void respondTokens(const Value& id, std::string_view uri) const
	{
		const size_t index = find(uri);
		if (index == documents_.size()) {
			respond(id, {});
			return;
		}
		Value result = Value::record();
		result.object["data"] = tokens(documents_[index]);
		respond(id, std::move(result));
	}

	/// <summary>トークンを行単位に分割し、UTF-16 の差分形式にする。</summary>
	Value tokens(const Document& document) const
	{
		const Unit* const unit = ownerOf(document.key);
		Value data = Value::list(); if (!unit || !unit->result) return data; const yca::Token* items = nullptr; uint32_t count = 0; if (unit->result->getTokens(unit->indexes.at(document.key), &items, &count) != yca::Status::Ok) return data; std::string_view source = document.text; uint32_t previousLine = 0, previousColumn = 0;
		for (uint32_t i = 0; i < count; ++i) { int type = tokenType(items[i].kind); if (type < 0 || items[i].offset > source.size() || items[i].length > source.size() - items[i].offset) continue; size_t offset = items[i].offset, end = offset + items[i].length; while (offset < end) { while (offset < end && (source[offset] == '\r' || source[offset] == '\n')) { if (source[offset] == '\r' && offset + 1 < end && source[offset + 1] == '\n') ++offset; ++offset; } if (offset == end) break; size_t start = offset; while (offset < end && source[offset] != '\r' && source[offset] != '\n') offset += decode(source, offset).second; auto [line, column] = position(source, start); uint32_t length = position(source, offset).second - column; if (!length) continue; uint32_t deltaLine = line - previousLine, deltaColumn = deltaLine ? column : column - previousColumn; for (uint32_t n : { deltaLine, deltaColumn, length, static_cast<uint32_t>(type), items[i].modifiers & 7u }) data.array.push_back(Value::integer(n)); previousLine = line; previousColumn = column; } }
		return data;
	}
	std::vector<Document> documents_;
	std::vector<std::unique_ptr<FolderState>> folders_;
	/// <summary>どのフォルダの解析対象でもない文書のコンパイル単位。文書の key ごとに 1 つ。</summary>
	std::map<std::wstring, Unit> looseUnits_;
	/// <summary>消していない診断。文書の key ごとに 1 つ。</summary>
	std::map<std::wstring, Published> published_;
	/// <summary>フォルダの設定を使わない解析の設定。</summary>
	yls::DefaultSettings defaultSettings_;
	/// <summary>最後に通知した、defaultSettings_ のエラー。エラーが無い場合は空。</summary>
	std::string notifiedDefaultError_;
	/// <summary>y-std.dll が無いことを通知したかどうか。</summary>
	bool isMissingLibraryNotified_ = false;
	/// <summary>フォルダの URI ごとの、設定 y-lang.projectPath の値。</summary>
	Value projectPaths_;
	/// <summary>開いた、または変更した後、まだ解析していない文書の key。</summary>
	std::set<std::wstring> changedDocuments_;
	/// <summary>解析を始める時刻。解析の予定が無い場合は nullopt。</summary>
	std::optional<Clock::time_point> deadline_;
	/// <summary>解析が終わるのを待っている要求。</summary>
	std::vector<TokenRequest> tokenRequests_;
	bool initialized_ = false, shutdown_ = false;
};

} // namespace

/// <summary>プログラムの開始位置。</summary>
int wmain(int argc, wchar_t* argv[])
{
	if (argc == 2 && std::wcscmp(argv[1], L"--version") == 0) { std::puts("yls 0.0.1"); return 0; }
	_setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
	MessageQueue queue;
	bool isShutdown = false;
	std::thread worker([&] { Server server; isShutdown = server.run(queue); });
	bool hasFailed = false;
	try {
		std::string body;
		bool isExit = false;
		while (!isExit && receive(body)) {
			try {
				Value message = Parser(body).parse();
				isExit = message.at("method").asText() == "exit";
				queue.push(std::move(message));
			} catch (const std::exception& e) {
				std::fprintf(stderr, "yls: %s\n", e.what());
			}
		}
	} catch (const std::exception& e) {
		std::fprintf(stderr, "yls: %s\n", e.what());
		hasFailed = true;
	}
	queue.close();
	worker.join();
	return !hasFailed && isShutdown ? 0 : 1;
}
