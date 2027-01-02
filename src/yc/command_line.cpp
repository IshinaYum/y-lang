// command_line.cpp : コマンドラインの解析
#include "pch.h"
#include "command_line.h"

#include <algorithm>
#include <optional>
#include <set>

#include "errors.h"
#include "option_value.h"
#include "project_file.h"
#include "text.h"

namespace yc {
namespace {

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
		} else if (option.name == L"--id") {
			result.abiId = abiIdOf(option);
		} else if (option.name == L"--no-std") {
			requireNoValue(option);
			result.standardLibrary = false;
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
			else combined.abiId.clear();
		}
		if (specified.contains(L"--subsystem")) combined.subsystem = result.subsystem;
		if (specified.contains(L"--id")) combined.abiId = result.abiId;
		if (specified.contains(L"-O0") || specified.contains(L"-O2")) combined.optimize = result.optimize;
		if (specified.contains(L"--warn")) combined.warningLevel = result.warningLevel;
		combined.debug = combined.debug || result.debug;
		combined.warningsAsErrors = combined.warningsAsErrors || result.warningsAsErrors;
		combined.standardLibrary = combined.standardLibrary && result.standardLibrary;
		combined.references.insert(combined.references.end(), result.references.begin(), result.references.end());
		combined.disabledWarnings.insert(result.disabledWarnings.begin(), result.disabledWarnings.end());
		result = std::move(combined);
		if (result.output.empty() && !result.checkOnly) fail("プロジェクトの output または -o が必要です");
	}
	if (result.target == Target::Dll && specified.contains(L"--subsystem")) {
		fail("オプション '--subsystem' は、'--target=dll' と同時に指定できません");
	}
	if (result.target == Target::Exe && specified.contains(L"--id")) {
		fail("オプション '--id' は、DLL を作る場合だけ指定できます（'--target=dll' が必要です）");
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
		"  --id=<UUID>               DLL の ABI ID。作成済みの EXE や DLL が動かなくなる変更をしたときに変える\n"
		"  -r <パス>                 参照する y-lang の DLL（複数指定可）\n"
		"  --no-std                  標準ライブラリの y-std.dll を自動で参照せず、出力先にコピーもしない\n"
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
