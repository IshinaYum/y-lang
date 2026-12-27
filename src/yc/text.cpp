// text.cpp : 文字コードの変換と、標準出力・標準エラー出力への表示
#include "pch.h"
#include "text.h"

namespace yc {
namespace {

// 1 回の書き込みで扱う長さ。Windows API の長さの型に収める
constexpr size_t maxWriteLength = 16 * 1024;

/// <summary>コンソールに UTF-8 を表示する。</summary>
void writeConsole(HANDLE handle, std::string_view text)
{
	while (!text.empty()) {
		size_t length = text.size() < maxWriteLength ? text.size() : maxWriteLength;
		// 文字の途中で分けない
		while (length > 1 && length < text.size() && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) {
			--length;
		}
		std::wstring wide(length, L'\0');
		const int wideLength = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(length),
			wide.data(), static_cast<int>(wide.size()));
		DWORD written = 0;
		if (!WriteConsoleW(handle, wide.data(), static_cast<DWORD>(wideLength), &written, nullptr)) return;
		text.remove_prefix(length);
	}
}

/// <summary>標準ハンドルに UTF-8 を書く。ファイルやパイプには UTF-8 のまま書く。</summary>
void write(DWORD standardHandle, std::string_view text)
{
	const HANDLE handle = GetStdHandle(standardHandle);
	if (!handle || handle == INVALID_HANDLE_VALUE) return;

	DWORD mode = 0;
	if (GetConsoleMode(handle, &mode)) {
		writeConsole(handle, text);
		return;
	}
	while (!text.empty()) {
		const size_t length = text.size() < maxWriteLength ? text.size() : maxWriteLength;
		DWORD written = 0;
		if (!WriteFile(handle, text.data(), static_cast<DWORD>(length), &written, nullptr) || written == 0) return;
		text.remove_prefix(written);
	}
}

} // namespace

std::string toUtf8(std::wstring_view text)
{
	if (text.empty()) return {};
	const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	std::string result(static_cast<size_t>(length), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
	return result;
}

void writeOutput(std::string_view text)
{
	write(STD_OUTPUT_HANDLE, text);
}

void writeError(std::string_view text)
{
	write(STD_ERROR_HANDLE, text);
}

} // namespace yc
