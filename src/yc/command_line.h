// command_line.h : コマンドラインの解析
#pragma once
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "yca.h"

namespace yc {

/// <summary>出力ファイルの種類（--target）。</summary>
enum class Target {
	Exe,
	Dll,
};

/// <summary>EXE のサブシステム（--subsystem）。</summary>
enum class Subsystem {
	Console,
	Windows,
};

/// <summary>表示する警告の範囲（--warn）。</summary>
enum class WarningLevel {
	None,    // 警告を出さない
	Default, // 標準の警告を出す
	All,     // すべての警告を出す
};

/// <summary>コマンドラインで指定された内容。</summary>
struct CommandLine {
	/// <summary>使い方を表示する（-h、--help）。</summary>
	bool showHelp = false;
	/// <summary>バージョンを表示する（--version）。</summary>
	bool showVersion = false;
	/// <summary>エラーの検査だけを行う（--check）。</summary>
	bool checkOnly = false;
	/// <summary>構文木を表示する（--dump-ast）。</summary>
	bool dumpAst = false;
	/// <summary>出力ファイルの種類。</summary>
	Target target = Target::Exe;
	/// <summary>EXE のサブシステム。</summary>
	Subsystem subsystem = Subsystem::Console;
	/// <summary>DLL の ABI ID（--id）。小文字の UUID。指定が無い場合は空。</summary>
	std::string abiId;
	/// <summary>最適化する（-O2）。</summary>
	bool optimize = false;
	/// <summary>デバッグ情報を出力する（-g）。</summary>
	bool debug = false;
	/// <summary>表示する警告の範囲。</summary>
	WarningLevel warningLevel = WarningLevel::Default;
	/// <summary>警告をエラーとして扱う（--warn-as-error）。</summary>
	bool warningsAsErrors = false;
	/// <summary>表示しない警告のコード（--no-warn）。</summary>
	std::set<uint32_t> disabledWarnings;
	/// <summary>出力ファイルのパス（-o）。指定が無い場合は空。</summary>
	std::wstring output;
	/// <summary>中間フォルダ（--obj-dir）。指定が無い場合は空。</summary>
	std::wstring objectDirectory;
	/// <summary>参照する y-lang の DLL（-r）。</summary>
	std::vector<std::wstring> references;
	/// <summary>y-std.dll の自動参照とコピーを行う。--no-std を指定した場合は false。</summary>
	bool standardLibrary = true;
	/// <summary>yca に渡す指定。</summary>
	yca::Options analysis;
	/// <summary>個別に指定されたソースファイル。</summary>
	std::vector<std::wstring> sourceFiles;
	/// <summary>--src-dir で指定されたディレクトリ。</summary>
	std::vector<std::wstring> sourceDirectories;
	/// <summary>プロジェクトファイルを使う場合は true。</summary>
	bool projectMode = false;
};

/// <summary>警告を表示するかどうかを返す。</summary>
inline bool isWarningEnabled(const CommandLine& commandLine, uint32_t code)
{
	// 今ある警告は、すべて default で表示する。all だけの警告を追加するときは、ここで区別する
	return commandLine.warningLevel != WarningLevel::None && !commandLine.disabledWarnings.contains(code);
}

/// <summary>コマンドラインを解析する。誤りがある場合は FatalError を投げる。</summary>
/// <param name="arguments">引数（プログラム名を除く）。</param>
CommandLine parseCommandLine(const std::vector<std::wstring>& arguments);

/// <summary>--help で表示する文字列を返す。</summary>
std::string_view helpText();

/// <summary>--version で表示する文字列を返す。</summary>
std::string_view versionText();

} // namespace yc
