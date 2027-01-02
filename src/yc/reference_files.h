// reference_files.h : 参照する y-lang の DLL（-r）の検査と、メタデータの取り出し
#pragma once
#include <string>
#include <vector>

#include "command_line.h"

namespace yc {

/// <summary>参照する DLL の一覧を作る。同じファイルは 1 回だけ含める。</summary>
/// <remarks>
/// EXE にはファイル名だけを記録するので、Windows が正しい DLL を読み込めない名前や、
/// 同じ名前の違うファイルがある場合は FatalError を投げる。
/// </remarks>
std::vector<std::wstring> collectReferences(const CommandLine& commandLine);

/// <summary>出力ファイルが、参照する DLL と衝突しないことを確認する。衝突する場合は FatalError を投げる。</summary>
/// <param name="references">参照する DLL のパス。</param>
/// <param name="output">EXE または DLL の出力先。</param>
void checkReferenceOutput(const std::vector<std::wstring>& references, const std::wstring& output);

/// <summary>DLL からメタデータを取り出す。DLL のコードは実行しない。取り出せない場合は FatalError を投げる。</summary>
std::string readReferenceMetadata(const std::wstring& path);

/// <summary>参照する DLL の間で ABI ID が合わないことを表す、エラーの文を返す。</summary>
std::string describeAbiConflict(const yca::AbiConflict& conflict);

} // namespace yc
