// command_line.cpp : コマンドラインの解析
#include "pch.h"
#include "command_line.h"

#include <algorithm>
#include <optional>
#include <set>
#include <map>
#include <charconv>
#include <fstream>
#include <limits>

#include "errors.h"
#include "text.h"
#include "source_files.h"

namespace yc {
namespace {

/// <summary>コマンドラインの誤りとして例外を投げる。</summary>
[[noreturn]] void fail(const std::string& message)
{
	throw FatalError(ExitCode::CommandLineError, message);
}

/// <summary>オプションの値と、それが表す列挙値の組。</summary>
template <typename Value>
struct Choice {
	/// <summary>コマンドラインに書く値。</summary>
	std::wstring_view text;
	/// <summary>対応する列挙値。</summary>
	Value value;
};

constexpr Choice<yca::IntType> intTypes[] = {
	{ L"int32", yca::IntType::Int32 },
	{ L"int64", yca::IntType::Int64 },
};

constexpr Choice<yca::CharType> charTypes[] = {
	{ L"char8", yca::CharType::Char8 },
	{ L"char16", yca::CharType::Char16 },
	{ L"char32", yca::CharType::Char32 },
};

constexpr Choice<yca::StringType> stringTypes[] = {
	{ L"string8", yca::StringType::String8 },
	{ L"string16", yca::StringType::String16 },
	{ L"string32", yca::StringType::String32 },
};

constexpr Choice<yca::StringNewline> stringNewlines[] = {
	{ L"lf", yca::StringNewline::Lf },
	{ L"crlf", yca::StringNewline::CrLf },
};

constexpr Choice<Target> targets[] = {
	{ L"exe", Target::Exe },
	{ L"dll", Target::Dll },
};

constexpr Choice<Subsystem> subsystems[] = {
	{ L"console", Subsystem::Console },
	{ L"windows", Subsystem::Windows },
};

constexpr Choice<WarningLevel> warningLevels[] = {
	{ L"none", WarningLevel::None },
	{ L"default", WarningLevel::Default },
	{ L"all", WarningLevel::All },
};

constexpr Choice<bool> optimizations[] = {
	{ L"O0", false }, { L"O2", true },
};

/// <summary>コマンドラインの引数 1 つを、オプション名と値に分けたもの。</summary>
struct Option {
	/// <summary>オプション名（'=' より前）。</summary>
	std::wstring name;
	/// <summary>'=' より後の値。'=' が無い場合は空。</summary>
	std::optional<std::wstring> value;
};

/// <summary>引数をオプション名と値に分ける。</summary>
Option splitOption(const std::wstring& argument)
{
	const size_t equal = argument.starts_with(L"--") ? argument.find(L'=') : std::wstring::npos;
	if (equal == std::wstring::npos) return { argument, std::nullopt };
	return { argument.substr(0, equal), argument.substr(equal + 1) };
}

/// <summary>値を取らないオプションに、値が無いことを確認する。</summary>
void requireNoValue(const Option& option)
{
	if (option.value) fail("オプション '" + toUtf8(option.name) + "' に値は指定できません");
}

/// <summary>オプションの値を返す。値が無い場合は誤りとする。</summary>
const std::wstring& requireValue(const Option& option)
{
	if (!option.value || option.value->empty()) {
		fail("オプション '" + toUtf8(option.name) + "' には値が必要です（例：" + toUtf8(option.name) + "=<値>）");
	}
	return *option.value;
}

/// <summary>オプションの値を、選択肢の中から探して返す。</summary>
template <typename Value, size_t N>
Value choose(const Option& option, const Choice<Value> (&choices)[N])
{
	const std::wstring& text = requireValue(option);
	std::string names;
	for (const auto& choice : choices) {
		if (choice.text == text) return choice.value;
		if (!names.empty()) names += "、";
		names += toUtf8(choice.text);
	}
	fail("オプション '" + toUtf8(option.name) + "' の値 '" + toUtf8(text) + "' は正しくありません（指定できる値：" + names + "）");
}

/// <summary>オプションの値を、警告のコードとして返す。</summary>
/// <remarks>違うバージョンの yc でも同じ指定を使えるように、この yc に無い警告のコードも認める。</remarks>
uint32_t warningCode(const Option& option)
{
	const std::wstring& text = requireValue(option);
	const std::wstring digits = text.starts_with(L'Y') ? text.substr(1) : text;
	const bool isCode = digits.size() == 8 && digits.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring::npos;
	const uint32_t code = isCode ? static_cast<uint32_t>(std::stoul(digits, nullptr, 16)) : 0;
	if (code < 0x00040001 || code > 0x0004ffff) {
		fail("オプション '" + toUtf8(option.name) + "' の値 '" + toUtf8(text) + "' は、警告のコードではありません（例：" + toUtf8(option.name) + "=Y00040001）");
	}
	return code;
}

/// <summary>短い形のオプションの値を返す。値は次の引数に書く。</summary>
/// <param name="arguments">すべての引数。</param>
/// <param name="index">オプションの番号。値の番号に進める。</param>
/// <param name="example">エラーに表示する、値の例。</param>
const std::wstring& nextValue(const std::vector<std::wstring>& arguments, size_t& index, std::string_view example)
{
	const std::string name = toUtf8(arguments[index]);
	if (index + 1 >= arguments.size() || arguments[index + 1].empty() || arguments[index + 1].starts_with(L'-')) {
		fail("オプション '" + name + "' には値が必要です（例：" + name + " " + std::string(example) + "）");
	}
	return arguments[++index];
}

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

/// <summary>プロジェクトファイルの設定を読み込む。</summary>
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
	if (version == root.object.end() || version->second.kind != JsonValue::Kind::Number || version->second.number != 1) {
		fail("プロジェクトファイル '" + toUtf8(path) + "' の version に対応していません（対応: 1）");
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
	if (result.sourceFiles.empty() && result.sourceDirectories.empty()) fail("プロジェクトファイル '" + toUtf8(path) + "' に入力がありません");
	return result;
}

} // namespace

CommandLine parseCommandLine(const std::vector<std::wstring>& arguments)
{
	CommandLine result;
	std::set<std::wstring> specified;
	std::wstring project;

	for (size_t i = 0; i < arguments.size(); ++i) {
		const std::wstring& argument = arguments[i];
		if (!argument.starts_with(L'-')) {
			if (argument.empty()) fail("空のソースファイル名が指定されています");
			result.sourceFiles.push_back(argument);
			continue;
		}

		const Option option = splitOption(argument);
		if (option.name == L"--src-dir") {
			result.sourceDirectories.push_back(requireValue(option));
			continue;
		}
		if (option.name == L"--project") {
			project = requireValue(option);
			if (!specified.insert(option.name).second) fail("オプション '--project' が 2 回以上指定されています");
			continue;
		}
		if (option.name == L"--no-warn") {
			result.disabledWarnings.insert(warningCode(option));
			continue;
		}
		if (option.name == L"-r") {
			result.references.push_back(nextValue(arguments, i, "library.dll"));
			continue;
		}

		if (option.name == L"-h" || option.name == L"--help") {
			requireNoValue(option);
			result.showHelp = true;
		} else if (option.name == L"--version") {
			requireNoValue(option);
			result.showVersion = true;
		} else if (option.name == L"--check") {
			requireNoValue(option);
			result.checkOnly = true;
		} else if (option.name == L"--dump-ast") {
			requireNoValue(option);
			result.dumpAst = true;
		} else if (option.name == L"-o") {
			result.output = nextValue(arguments, i, "app.exe");
			if (!std::filesystem::path(result.output).has_filename()) {
				fail("出力ファイルのパス '" + toUtf8(result.output) + "' に、ファイル名がありません");
			}
		} else if (option.name == L"--obj-dir") {
			result.objectDirectory = requireValue(option);
		} else if (option.name == L"--target") {
			result.target = choose(option, targets);
		} else if (option.name == L"--subsystem") {
			result.subsystem = choose(option, subsystems);
		} else if (option.name == L"-O0" || option.name == L"-O2") {
			result.optimize = option.name == L"-O2";
		} else if (option.name == L"-g") {
			result.debug = true;
		} else if (option.name == L"--warn") {
			result.warningLevel = choose(option, warningLevels);
		} else if (option.name == L"--warn-as-error") {
			requireNoValue(option);
			result.warningsAsErrors = true;
		} else if (option.name == L"--int-type") {
			result.analysis.intType = choose(option, intTypes);
		} else if (option.name == L"--char-type") {
			result.analysis.charType = choose(option, charTypes);
		} else if (option.name == L"--string-type") {
			result.analysis.stringType = choose(option, stringTypes);
		} else if (option.name == L"--string-newline") {
			result.analysis.stringNewline = choose(option, stringNewlines);
		} else {
			fail("未定義のオプション '" + toUtf8(option.name) + "' が指定されています");
		}

		// -h と --help は同じオプションとして数える
		if (!specified.insert(option.name == L"-h" ? L"--help" : option.name).second) {
			fail("オプション '" + toUtf8(option.name) + "' が 2 回以上指定されています");
		}
	}

	if (specified.contains(L"-O0") && specified.contains(L"-O2")) fail("オプション '-O0' と '-O2' は同時に指定できません");
	if (result.showHelp || result.showVersion) return result;
	if (!project.empty()) {
		if (!result.sourceFiles.empty() || !result.sourceDirectories.empty()) fail("--project とソースファイルまたは --src-dir は併用できません");
		CommandLine combined = readProject(project);
		combined.checkOnly = result.checkOnly;
		combined.dumpAst = result.dumpAst;
		if (specified.contains(L"-o")) combined.output = result.output;
		if (specified.contains(L"--obj-dir")) combined.objectDirectory = result.objectDirectory;
		if (specified.contains(L"--int-type")) combined.analysis.intType = result.analysis.intType;
		if (specified.contains(L"--char-type")) combined.analysis.charType = result.analysis.charType;
		if (specified.contains(L"--string-type")) combined.analysis.stringType = result.analysis.stringType;
		if (specified.contains(L"--string-newline")) combined.analysis.stringNewline = result.analysis.stringNewline;
		if (specified.contains(L"--target")) {
			if (combined.target != result.target && !specified.contains(L"-o") && !combined.checkOnly) fail("--target でプロジェクトの種類を変える場合は -o が必要です");
			combined.target = result.target;
			if (result.target == Target::Dll) combined.subsystem = Subsystem::Console;
		}
		if (specified.contains(L"--subsystem")) combined.subsystem = result.subsystem;
		if (specified.contains(L"-O0") || specified.contains(L"-O2")) combined.optimize = result.optimize;
		if (specified.contains(L"--warn")) combined.warningLevel = result.warningLevel;
		combined.debug = combined.debug || result.debug;
		combined.warningsAsErrors = combined.warningsAsErrors || result.warningsAsErrors;
		combined.references.insert(combined.references.end(), result.references.begin(), result.references.end());
		combined.disabledWarnings.insert(result.disabledWarnings.begin(), result.disabledWarnings.end());
		result = std::move(combined);
		if (result.output.empty() && !result.checkOnly) fail("プロジェクトの output または -o が必要です");
	}
	if (result.target == Target::Dll && specified.contains(L"--subsystem")) {
		fail("オプション '--subsystem' は、'--target=dll' と同時に指定できません");
	}
	if (result.sourceFiles.empty() && !result.projectMode) {
		if (result.sourceDirectories.empty()) fail("ソースファイルが指定されていません（使い方は 'yc --help' で表示できます）");
		if (result.output.empty() && !result.checkOnly) {
			fail("出力ファイルが指定されていません。'--src-dir' だけを指定した場合は、'-o' が必要です");
		}
	}
	return result;
}

std::string_view helpText()
{
	return
		"使い方: yc [オプション] [<ソースファイル>...]\n"
		"\n"
		"オプション:\n"
		"  -h, --help                使い方を表示する\n"
		"  --version                 コンパイラのバージョンを表示する\n"
		"  --src-dir=<パス>          ディレクトリ内のソースファイル（.y）をすべてコンパイルする（複数指定可）\n"
		"  --project=<パス>          .yproj の入力と設定を使う\n"
		"  -o <パス>                 出力ファイル（既定は、最初のソースファイルの拡張子を .exe か .dll に変えたもの）\n"
		"  --obj-dir=<パス>          中間ファイルを置くディレクトリ（既定は、出力先の obj\\<出力ファイル名>）\n"
		"  --target=<種類>           出力ファイルの種類: exe（既定）、dll\n"
		"  --subsystem=<種類>        EXE のサブシステム: console（既定）、windows\n"
		"  -r <パス>                 参照する y-lang の DLL（複数指定可）\n"
		"  -O0、-O2                  最適化しない（既定）、最適化する\n"
		"  -g                        デバッグ情報（PDB ファイル）を出力する\n"
		"  --check                   エラーの検査だけを行う\n"
		"  --dump-ast                構文木を表示する\n"
		"  --int-type=<型>           int の型: int32（既定）、int64\n"
		"  --char-type=<型>          char の型: char8、char16（既定）、char32\n"
		"  --string-type=<型>        string の型: string8、string16（既定）、string32\n"
		"  --string-newline=<改行>   文字列リテラルに含める改行: lf（既定）、crlf\n"
		"  --warn=<レベル>           出す警告: none、default（既定）、all\n"
		"  --warn-as-error           警告をエラーとして扱う\n"
		"  --no-warn=<コード>        指定した警告を出さない（例：--no-warn=Y00040001。複数指定可）\n";
}

std::string_view versionText()
{
	return "yc 0.1.0\n";
}

} // namespace yc
