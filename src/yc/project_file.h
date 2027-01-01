// project_file.h : プロジェクトファイル（.yproj）の読み込み
#pragma once
#include <string>

#include "command_line.h"

namespace yc {

/// <summary>プロジェクトファイルの設定を読み込む。誤りがある場合は FatalError を投げる。</summary>
/// <remarks>
/// パスは、プロジェクトファイルのあるディレクトリを基準に、絶対パスに変換する。
/// 入力のファイルと参照する DLL があるかどうかは調べない。
/// </remarks>
/// <param name="name">プロジェクトファイルのパス。</param>
CommandLine readProject(const std::wstring& name);

} // namespace yc
