// source_files.h : ソースファイルの検索と読み込み
#pragma once
#include <string>
#include <vector>

#include "command_line.h"

namespace yc {

/// <summary>絶対パスを返す。失敗した場合は FatalError を投げる。</summary>
std::wstring absolutePath(const std::wstring& path);

/// <summary>実行中のプログラム（yc.exe または yls.exe）のパスを返す。失敗した場合は FatalError を投げる。</summary>
std::wstring executablePath();

/// <summary>同じファイルを指すパスかどうかを、絶対パスで判定する。大文字と小文字は区別しない。</summary>
bool isSamePath(const std::wstring& left, const std::wstring& right);

/// <summary>コンパイルの対象になるファイルの一覧を作る。同じファイルは 1 回だけ含める。</summary>
/// <remarks>
/// 個別に指定したファイル（指定した順）、--src-dir で見つかったファイル（パスの順）の順に並べる。
/// --src-dir の指定に誤りがある場合は FatalError を投げる。
/// </remarks>
std::vector<std::wstring> collectSourceFiles(const CommandLine& commandLine);

/// <summary>ファイルの内容をすべて読み込む。失敗した場合は FatalError を投げる。</summary>
std::string readSourceFile(const std::wstring& path);

} // namespace yc
