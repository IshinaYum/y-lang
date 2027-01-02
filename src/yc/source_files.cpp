// source_files.cpp : ソースファイルの検索と読み込み
#include "pch.h"
#include "source_files.h"

#include <algorithm>
#include <cstdint>
#include <set>

#include "errors.h"
#include "handle.h"
#include "text.h"

namespace yc {
namespace {

/// <summary>検索のハンドルを閉じる。</summary>
struct FindCloser {
	/// <summary>unique_ptr で使うハンドルの型。</summary>
	using pointer = HANDLE;

	/// <summary>ハンドルを閉じる。</summary>
	void operator()(HANDLE handle) const noexcept
	{
		FindClose(handle);
	}
};

/// <summary>大文字と小文字を区別せずにパスを比べる。left が前の場合は負、同じ場合は 0、後の場合は正。</summary>
int comparePath(std::wstring_view left, std::wstring_view right)
{
	return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(), static_cast<int>(right.size()), TRUE) - CSTR_EQUAL;
}

/// <summary>パスの順序。</summary>
struct PathLess {
	/// <summary>left が right より前にある場合は true を返す。</summary>
	bool operator()(const std::wstring& left, const std::wstring& right) const
	{
		return comparePath(left, right) < 0;
	}
};

/// <summary>シンボリックリンクまたはジャンクションかどうかを返す。</summary>
bool isLink(const WIN32_FIND_DATAW& data)
{
	// OneDrive のファイルなど、リンクではない再解析ポイントは対象にする
	return (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0
		&& (data.dwReserved0 == IO_REPARSE_TAG_SYMLINK || data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
}

/// <summary>ディレクトリとその子ディレクトリから .y ファイルを探し、一覧に追加する。</summary>
void findSourceFiles(const std::wstring& root, std::vector<std::wstring>& files)
{
	std::vector<std::wstring> directories{ root };
	while (!directories.empty()) {
		const std::filesystem::path directory = std::move(directories.back());
		directories.pop_back();

		WIN32_FIND_DATAW data{};
		const HANDLE handle = FindFirstFileExW((directory / L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
		if (handle == INVALID_HANDLE_VALUE) {
			// ドライブの直下が空の場合は "." も無いため、見つからないエラーになる
			if (GetLastError() == ERROR_FILE_NOT_FOUND) continue;
			throw FatalError(ExitCode::InternalError, "ディレクトリ '" + toUtf8(directory.wstring()) + "' を読み取れません");
		}
		const std::unique_ptr<HANDLE, FindCloser> closer(handle);

		do {
			const std::wstring_view name = data.cFileName;
			if (name == L"." || name == L"..") continue;
			const std::filesystem::path path = directory / name;
			if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
				if (!isLink(data)) directories.push_back(path.wstring());
			} else if (comparePath(path.extension().wstring(), L".y") == 0) {
				files.push_back(path.wstring());
			}
		} while (FindNextFileW(handle, &data));
		if (GetLastError() != ERROR_NO_MORE_FILES) {
			throw FatalError(ExitCode::InternalError, "ディレクトリ '" + toUtf8(directory.wstring()) + "' を読み取れません");
		}
	}
}

} // namespace

std::wstring absolutePath(const std::wstring& path)
{
	std::error_code error;
	const std::filesystem::path result = std::filesystem::absolute(path, error);
	if (error) {
		throw FatalError(ExitCode::InternalError, "パス '" + toUtf8(path) + "' を絶対パスに変換できません");
	}
	return result.lexically_normal().wstring();
}

bool isSamePath(const std::wstring& left, const std::wstring& right)
{
	return comparePath(absolutePath(left), absolutePath(right)) == 0;
}

std::vector<std::wstring> collectSourceFiles(const CommandLine& commandLine)
{
	std::vector<std::wstring> result;
	std::set<std::wstring, PathLess> added;

	for (const std::wstring& file : commandLine.sourceFiles) {
		if (added.insert(absolutePath(file)).second) result.push_back(file);
	}

	std::vector<std::wstring> found;
	for (const std::wstring& directory : commandLine.sourceDirectories) {
		const DWORD attributes = GetFileAttributesW(directory.c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
			throw FatalError(ExitCode::CommandLineError, "ディレクトリ '" + toUtf8(directory) + "' が見つかりません");
		}
		const size_t count = found.size();
		findSourceFiles(directory, found);
		if (found.size() == count) {
			throw FatalError(ExitCode::CommandLineError, "ディレクトリ '" + toUtf8(directory) + "' にソースファイル（.y）がありません");
		}
	}
	std::sort(found.begin(), found.end(), [](const std::wstring& left, const std::wstring& right) {
		const int order = comparePath(left, right);
		return order != 0 ? order < 0 : left < right;
	});
	for (std::wstring& file : found) {
		if (added.insert(absolutePath(file)).second) result.push_back(std::move(file));
	}
	if (commandLine.projectMode) {
		for (std::wstring& file : result) file = absolutePath(file);
		std::sort(result.begin(), result.end(), PathLess{});
	}
	return result;
}

std::wstring executablePath()
{
	std::wstring path(MAX_PATH, L'\0');
	for (;;) {
		const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
		if (length == 0) throw FatalError(ExitCode::InternalError, "実行中のプログラムのパスを取得できません");
		if (length < path.size()) {
			path.resize(length);
			return path;
		}
		path.resize(path.size() * 2);
	}
}

std::string readSourceFile(const std::wstring& path)
{
	const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' を開けません");
	}
	const UniqueHandle closer(handle);

	constexpr DWORD bufferSize = 64 * 1024;
	std::string content;
	std::vector<char> buffer(bufferSize);
	for (;;) {
		DWORD length = 0;
		if (!ReadFile(handle, buffer.data(), bufferSize, &length, nullptr)) {
			throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' を読み込めません");
		}
		if (length == 0) return content;
		// yca は位置を 32 ビットで表す
		if (content.size() + length > UINT32_MAX) {
			throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' が大きすぎます");
		}
		content.append(buffer.data(), length);
	}
}

} // namespace yc
