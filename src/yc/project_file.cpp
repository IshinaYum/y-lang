// project_file.cpp : プロジェクトファイル（.yproj）の読み込み
#include "pch.h"
#include "project_file.h"

#include <charconv>
#include <cstdint>
#include <fstream>
#include <map>

#include "errors.h"
#include "option_value.h"
#include "source_files.h"
#include "text.h"

namespace yc {
namespace {

constexpr Choice<bool> optimizations[] = {
	{ L"O0", false }, { L"O2", true },
};

/// <summary>プロジェクトの JSON 値。</summary>
struct JsonValue {
	/// <summary>JSON 値の種類。</summary>
	enum class Kind { Null, Boolean, Number, String, Array, Object } kind = Kind::Null;
	/// <summary>真偽値。</summary>
	bool boolean = false;
	/// <summary>整数値。</summary>
	int64_t number = 0;
	/// <summary>文字列値。</summary>
	std::string string;
	/// <summary>配列の要素。</summary>
	std::vector<JsonValue> array;
	/// <summary>オブジェクトの値。</summary>
	std::map<std::string, JsonValue> object;
};

/// <summary>UTF-8 のコードポイントを追加する。</summary>
void appendUtf8(std::string& result, uint32_t code)
{
	if (code < 0x80) result.push_back(static_cast<char>(code));
	else if (code < 0x800) {
		result.push_back(static_cast<char>(0xc0 | (code >> 6)));
		result.push_back(static_cast<char>(0x80 | (code & 63)));
	} else if (code < 0x10000) {
		result.push_back(static_cast<char>(0xe0 | (code >> 12)));
		result.push_back(static_cast<char>(0x80 | ((code >> 6) & 63)));
		result.push_back(static_cast<char>(0x80 | (code & 63)));
	} else {
		result.push_back(static_cast<char>(0xf0 | (code >> 18)));
		result.push_back(static_cast<char>(0x80 | ((code >> 12) & 63)));
		result.push_back(static_cast<char>(0x80 | ((code >> 6) & 63)));
		result.push_back(static_cast<char>(0x80 | (code & 63)));
	}
}

/// <summary>プロジェクトの JSON を重複キーも含めて検査する。</summary>
class JsonParser {
public:
	/// <summary>入力を指定する。</summary>
	explicit JsonParser(std::string_view input) : input_(input) {}
	/// <summary>JSON の値を読む。</summary>
	JsonValue parse()
	{
		JsonValue result = value(0);
		space();
		if (position_ != input_.size()) fail("JSON の末尾に余分なデータがあります");
		return result;
	}
private:
	/// <summary>空白を読み飛ばす。</summary>
	void space()
	{
		while (position_ < input_.size() && (input_[position_] == ' ' || input_[position_] == '\t'
			|| input_[position_] == '\r' || input_[position_] == '\n')) ++position_;
	}
	/// <summary>1 文字を読む。</summary>
	char take()
	{
		if (position_ == input_.size()) fail("JSON が途中で終わっています");
		return input_[position_++];
	}
	/// <summary>指定文字を読む。</summary>
	void expect(char character)
	{
		if (take() != character) fail("JSON の構文が正しくありません");
	}
	/// <summary>Unicode エスケープの 4 桁を読む。</summary>
	uint32_t hex()
	{
		uint32_t result = 0;
		for (int i = 0; i < 4; ++i) {
			const char c = take();
			result <<= 4;
			if (c >= '0' && c <= '9') result |= c - '0';
			else if (c >= 'a' && c <= 'f') result |= c - 'a' + 10;
			else if (c >= 'A' && c <= 'F') result |= c - 'A' + 10;
			else fail("JSON の Unicode エスケープが正しくありません");
		}
		return result;
	}
	/// <summary>JSON の文字列を読む。</summary>
	std::string string()
	{
		expect('"');
		std::string result;
		for (;;) {
			const unsigned char c = static_cast<unsigned char>(take());
			if (c == '"') return result;
			if (c < 0x20) fail("JSON の文字列に制御文字があります");
			if (c != '\\') { result.push_back(static_cast<char>(c)); continue; }
			switch (take()) {
			case '"': result.push_back('"'); break;
			case '\\': result.push_back('\\'); break;
			case '/': result.push_back('/'); break;
			case 'b': result.push_back('\b'); break;
			case 'f': result.push_back('\f'); break;
			case 'n': result.push_back('\n'); break;
			case 'r': result.push_back('\r'); break;
			case 't': result.push_back('\t'); break;
			case 'u': {
				uint32_t code = hex();
				if (code >= 0xd800 && code <= 0xdbff) {
					expect('\\'); expect('u');
					const uint32_t low = hex();
					if (low < 0xdc00 || low > 0xdfff) fail("JSON のサロゲートが正しくありません");
					code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00;
				} else if (code >= 0xdc00 && code <= 0xdfff) fail("JSON のサロゲートが正しくありません");
				appendUtf8(result, code);
				break;
			}
			default: fail("JSON のエスケープが正しくありません");
			}
		}
	}
	/// <summary>JSON の値を読む。</summary>
	JsonValue value(unsigned depth)
	{
		if (depth > 64) fail("JSON の入れ子が深すぎます");
		space();
		const char c = take();
		JsonValue result;
		if (c == '{') {
			result.kind = JsonValue::Kind::Object;
			space();
			if (position_ < input_.size() && input_[position_] == '}') { ++position_; return result; }
			for (;;) {
				space();
				const std::string key = string();
				space(); expect(':');
				JsonValue item = value(depth + 1);
				if (!result.object.emplace(key, std::move(item)).second) fail("JSON のキー '" + key + "' が重複しています");
				space();
				const char end = take();
				if (end == '}') return result;
				if (end != ',') fail("JSON のオブジェクトが正しくありません");
			}
		}
		if (c == '[') {
			result.kind = JsonValue::Kind::Array;
			space();
			if (position_ < input_.size() && input_[position_] == ']') { ++position_; return result; }
			for (;;) {
				result.array.push_back(value(depth + 1));
				space();
				const char end = take();
				if (end == ']') return result;
				if (end != ',') fail("JSON の配列が正しくありません");
			}
		}
		if (c == '"') { --position_; result.kind = JsonValue::Kind::String; result.string = string(); return result; }
		if (c == 't' && input_.substr(position_ - 1, 4) == "true") { position_ += 3; result.kind = JsonValue::Kind::Boolean; result.boolean = true; return result; }
		if (c == 'f' && input_.substr(position_ - 1, 5) == "false") { position_ += 4; result.kind = JsonValue::Kind::Boolean; return result; }
		if (c == 'n' && input_.substr(position_ - 1, 4) == "null") { position_ += 3; return result; }
		if (c == '-' || (c >= '0' && c <= '9')) {
			const size_t start = position_ - 1;
			if (c == '-' && (position_ == input_.size() || input_[position_] < '0' || input_[position_] > '9')) fail("JSON の数値が正しくありません");
			if (input_[position_ - 1] == '0' && position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') fail("JSON の数値が正しくありません");
			while (position_ < input_.size() && input_[position_] >= '0' && input_[position_] <= '9') ++position_;
			if (position_ < input_.size() && (input_[position_] == '.' || input_[position_] == 'e' || input_[position_] == 'E')) fail("JSON の数値は整数で指定してください");
			const auto [end, error] = std::from_chars(input_.data() + start, input_.data() + position_, result.number);
			if (error != std::errc{} || end != input_.data() + position_) fail("JSON の数値が正しくありません");
			result.kind = JsonValue::Kind::Number;
			return result;
		}
		fail("JSON の値が正しくありません");
	}
	/// <summary>読み込む JSON。</summary>
	std::string_view input_;
	/// <summary>次に読む位置。</summary>
	size_t position_ = 0;
};

/// <summary>UTF-8 の JSON 文字列を Windows のパス文字列に変換する。</summary>
std::wstring wideString(std::string_view value)
{
	if (value.empty()) return {};
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
	if (!length) fail("プロジェクトファイルの文字コードが UTF-8 ではありません");
	std::wstring result(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), length);
	return result;
}

/// <summary>JSON 値を文字列として取得する。</summary>
std::wstring projectString(const JsonValue& value, std::string_view key)
{
	if (value.kind != JsonValue::Kind::String) fail("プロジェクトの '" + std::string(key) + "' は文字列で指定してください");
	return wideString(value.string);
}

/// <summary>JSON 値を真偽値として取得する。</summary>
bool projectBoolean(const JsonValue& value, std::string_view key)
{
	if (value.kind != JsonValue::Kind::Boolean) fail("プロジェクトの '" + std::string(key) + "' は真偽値で指定してください");
	return value.boolean;
}

/// <summary>JSON 値を文字列配列として取得する。</summary>
std::vector<std::wstring> projectStrings(const JsonValue& value, std::string_view key)
{
	if (value.kind != JsonValue::Kind::Array) fail("プロジェクトの '" + std::string(key) + "' は配列で指定してください");
	std::vector<std::wstring> result;
	for (const JsonValue& item : value.array) result.push_back(projectString(item, key));
	return result;
}

/// <summary>プロジェクトディレクトリ内のパスかどうかを返す。</summary>
bool isWithinProject(std::wstring_view path, std::wstring_view directory)
{
	if (path.size() < directory.size()) return false;
	if (CompareStringOrdinal(path.data(), static_cast<int>(directory.size()), directory.data(), static_cast<int>(directory.size()), TRUE) != CSTR_EQUAL) return false;
	return path.size() == directory.size() || directory.back() == L'\\' || directory.back() == L'/' || path[directory.size()] == L'\\' || path[directory.size()] == L'/';
}

/// <summary>プロジェクトを基準にパスを解決する。</summary>
std::wstring projectPath(const std::wstring& value, const std::filesystem::path& directory, std::string_view key, bool confined)
{
	if (value.empty()) fail("プロジェクトの '" + std::string(key) + "' に空のパスは指定できません");
	if (value.find(L'\0') != std::wstring::npos) fail("プロジェクトの '" + std::string(key) + "' に NUL 文字は指定できません");
	const std::filesystem::path path(value);
	if (confined && path.is_absolute()) fail("プロジェクトの '" + std::string(key) + "' に絶対パスは指定できません");
	if (key == "output" && !path.has_filename()) fail("プロジェクトの output にファイル名がありません");
	const std::wstring result = absolutePath((directory / path).wstring());
	if (confined && !isWithinProject(result, directory.wstring())) fail("プロジェクトの '" + std::string(key) + "' はプロジェクトディレクトリの外を指しています");
	if (key == "sourceFiles" && _wcsicmp(std::filesystem::path(result).extension().c_str(), L".y") != 0) fail("プロジェクトの sourceFiles は .y ファイルを指定してください");
	if (key == "output" && !std::filesystem::path(result).has_filename()) fail("プロジェクトの output にファイル名がありません");
	return result;
}

} // namespace

CommandLine readProject(const std::wstring& name)
{
	const std::wstring path = absolutePath(name);
	if (_wcsicmp(std::filesystem::path(path).extension().c_str(), L".yproj") != 0) fail("プロジェクトファイルの拡張子は .yproj にしてください");
	std::ifstream stream(std::filesystem::path(path), std::ios::binary);
	if (!stream) throw FatalError(ExitCode::InternalError, "プロジェクトファイル '" + toUtf8(path) + "' を開けません");
	const std::string bytes(std::istreambuf_iterator<char>{ stream }, {});
	if (stream.bad()) throw FatalError(ExitCode::InternalError, "プロジェクトファイル '" + toUtf8(path) + "' を読めません");
	const std::string_view content = bytes.starts_with("\xef\xbb\xbf") ? std::string_view(bytes).substr(3) : std::string_view(bytes);
	// JSON の非 ASCII 文字もここで検査する。
	wideString(content);
	JsonValue root;
	try { root = JsonParser(content).parse(); }
	catch (const FatalError& error) { throw FatalError(error.exitCode(), "プロジェクトファイル '" + toUtf8(path) + "': " + error.what()); }
	if (root.kind != JsonValue::Kind::Object) fail("プロジェクトファイル '" + toUtf8(path) + "' は JSON オブジェクトにしてください");
	const auto version = root.object.find("version");
	if (version == root.object.end() || version->second.kind != JsonValue::Kind::Number || version->second.number < 1 || version->second.number > 2) {
		fail("プロジェクトファイル '" + toUtf8(path) + "' の version に対応していません（対応: 1、2）");
	}
	const std::filesystem::path directory = std::filesystem::path(path).parent_path();
	CommandLine result;
	result.projectMode = true;
	bool hasSubsystem = false;
	for (const auto& [key, value] : root.object) {
		if (key == "version") continue;
		if (key == "sourceDirectories" || key == "sourceFiles" || key == "references" || key == "disabledWarnings") {
			for (const std::wstring& item : projectStrings(value, key)) {
				if (key == "sourceDirectories") result.sourceDirectories.push_back(projectPath(item, directory, key, true));
				else if (key == "sourceFiles") result.sourceFiles.push_back(projectPath(item, directory, key, true));
				else if (key == "references") result.references.push_back(projectPath(item, directory, key, false));
				else result.disabledWarnings.insert(warningCode(Option{ L"--no-warn", item }));
			}
		} else if (key == "output") result.output = projectPath(projectString(value, key), directory, key, false);
		else if (key == "objDirectory") result.objectDirectory = projectPath(projectString(value, key), directory, key, false);
		// 形式 2 で追加した
		else if (key == "id" && version->second.number >= 2) result.abiId = abiIdOf(Option{ L"--id", projectString(value, key) });
		else if (key == "standardLibrary" && version->second.number >= 2) result.standardLibrary = projectBoolean(value, key);
		else if (key == "debug") result.debug = projectBoolean(value, key);
		else if (key == "warningsAsErrors") result.warningsAsErrors = projectBoolean(value, key);
		else if (key == "intType" || key == "charType" || key == "stringType" || key == "stringNewline"
			|| key == "target" || key == "subsystem" || key == "optimization" || key == "warningLevel") {
			const Option option{ L"--" + wideString(key), projectString(value, key) };
			if (key == "intType") result.analysis.intType = choose(option, intTypes);
			else if (key == "charType") result.analysis.charType = choose(option, charTypes);
			else if (key == "stringType") result.analysis.stringType = choose(option, stringTypes);
			else if (key == "stringNewline") result.analysis.stringNewline = choose(option, stringNewlines);
			else if (key == "target") result.target = choose(option, targets);
			else if (key == "subsystem") { result.subsystem = choose(option, subsystems); hasSubsystem = true; }
			else if (key == "optimization") result.optimize = choose(option, optimizations);
			else if (key == "warningLevel") result.warningLevel = choose(option, warningLevels);
		} else fail("プロジェクトファイル '" + toUtf8(path) + "' のキー '" + key + "' は不明です");
	}
	if (result.target == Target::Dll && hasSubsystem) fail("プロジェクトファイル '" + toUtf8(path) + "' では DLL に subsystem を指定できません");
	if (result.target == Target::Exe && !result.abiId.empty()) fail("プロジェクトファイル '" + toUtf8(path) + "' では EXE に id を指定できません");
	if (result.sourceFiles.empty() && result.sourceDirectories.empty()) fail("プロジェクトファイル '" + toUtf8(path) + "' に入力がありません");
	return result;
}

} // namespace yc
