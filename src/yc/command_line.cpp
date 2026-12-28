// command_line.cpp : コマンドラインの解析
#include "pch.h"
#include "command_line.h"

#include <algorithm>
#include <optional>
#include <set>

#include "errors.h"
#include "text.h"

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

} // namespace

CommandLine parseCommandLine(const std::vector<std::wstring>& arguments)
{
	CommandLine result;
	std::set<std::wstring> specified;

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
	if (result.target == Target::Dll && specified.contains(L"--subsystem")) {
		fail("オプション '--subsystem' は、'--target=dll' と同時に指定できません");
	}
	if (result.showHelp || result.showVersion) return result;
	if (result.sourceFiles.empty()) {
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
