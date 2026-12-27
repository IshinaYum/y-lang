// command_line.h : コマンドラインの解析
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "yca.h"

namespace yc {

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
	/// <summary>yca に渡す指定。</summary>
	yca::Options analysis;
	/// <summary>個別に指定されたソースファイル。</summary>
	std::vector<std::wstring> sourceFiles;
	/// <summary>--src-dir で指定されたディレクトリ。</summary>
	std::vector<std::wstring> sourceDirectories;
};

/// <summary>コマンドラインを解析する。誤りがある場合は FatalError を投げる。</summary>
/// <param name="arguments">引数（プログラム名を除く）。</param>
CommandLine parseCommandLine(const std::vector<std::wstring>& arguments);

/// <summary>--help で表示する文字列を返す。</summary>
std::string_view helpText();

/// <summary>--version で表示する文字列を返す。</summary>
std::string_view versionText();

} // namespace yc
