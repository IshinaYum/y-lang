// compiler.h : コンパイル全体の処理
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "errors.h"
#include "yca.h"

namespace yc {

/// <summary>診断を、Visual Studio と MSBuild が認識できる 1 行の形式にする（改行を含む）。</summary>
std::string formatDiagnostic(std::string_view fileName, const yca::Diagnostic& diagnostic);

/// <summary>コマンドラインに従って処理を行う。エラーは標準エラー出力に表示する。</summary>
/// <param name="arguments">引数（プログラム名を除く）。</param>
ExitCode run(const std::vector<std::wstring>& arguments) noexcept;

} // namespace yc
