// text.h : 文字コードの変換と、標準出力・標準エラー出力への表示
#pragma once
#include <string>
#include <string_view>

namespace yc {

/// <summary>UTF-16 を UTF-8 に変換する。対になっていないサロゲートは U+FFFD に置き換える。</summary>
std::string toUtf8(std::wstring_view text);

/// <summary>UTF-8 を標準出力に書く。</summary>
void writeOutput(std::string_view text);

/// <summary>UTF-8 を標準エラー出力に書く。</summary>
void writeError(std::string_view text);

} // namespace yc
