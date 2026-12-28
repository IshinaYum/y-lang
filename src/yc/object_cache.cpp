// object_cache.cpp : 中間フォルダの管理と、オブジェクトファイルの再利用
#include "pch.h"
#include "object_cache.h"

#include "errors.h"
#include "text.h"

namespace yc {
namespace {

// ハッシュ値の桁数
constexpr size_t fingerprintLength = 32;

// オブジェクトファイル名に使う、ソースのファイル名の最大の長さ。ファイル名の上限（255 文字）に収める
constexpr size_t maxNameLength = 100;

constexpr std::wstring_view objectExtension = L".obj";
constexpr std::wstring_view temporaryExtension = L".tmp";

/// <summary>use が返す形式（書きかけのファイルを含む）の名前かどうかを返す。</summary>
bool isObjectName(std::wstring_view name)
{
	if (name.ends_with(temporaryExtension)) name.remove_suffix(temporaryExtension.size());
	if (!name.ends_with(objectExtension)) return false;
	name.remove_suffix(objectExtension.size());
	if (name.size() <= fingerprintLength || name[name.size() - fingerprintLength - 1] != L'.') return false;
	return name.substr(name.size() - fingerprintLength).find_first_not_of(L"0123456789abcdef") == std::wstring_view::npos;
}

} // namespace

ObjectCache::ObjectCache(const std::wstring& directory) : directory_(directory)
{
	createDirectories(directory_);
	const std::wstring path = pathOf(L"yc.lock");
	const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		throw FatalError(ExitCode::InternalError, GetLastError() == ERROR_SHARING_VIOLATION
			? "中間フォルダ '" + toUtf8(directory_) + "' は、別の yc が使用中です"
			: "中間フォルダ '" + toUtf8(directory_) + "' に書き込めません");
	}
	lock_.reset(handle);
}

std::wstring ObjectCache::pathOf(std::wstring_view name) const
{
	return (std::filesystem::path(directory_) / name).wstring();
}

std::wstring ObjectCache::use(std::wstring_view name, std::string_view fingerprint)
{
	std::wstring fileName(name.substr(0, maxNameLength));
	// サロゲートペアの途中で切らない
	if (fileName.size() < name.size() && IS_HIGH_SURROGATE(fileName.back())) fileName.pop_back();
	fileName += L'.';
	fileName.append(fingerprint.begin(), fingerprint.end());
	fileName += objectExtension;
	return *used_.insert(pathOf(fileName)).first;
}

bool ObjectCache::isReusable(const std::wstring& path)
{
	std::error_code error;
	const uintmax_t size = std::filesystem::file_size(path, error);
	return !error && size > 0;
}

void ObjectCache::store(const std::wstring& path, std::string_view content)
{
	const std::wstring temporary = path + std::wstring(temporaryExtension);
	writeFile(temporary, content);
	if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
		throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' に書き込めません");
	}
}

void ObjectCache::removeUnused() const
{
	std::error_code error;
	std::vector<std::filesystem::path> unused;
	for (std::filesystem::directory_iterator item(directory_, error), end; !error && item != end; item.increment(error)) {
		if (isObjectName(item->path().filename().wstring()) && !used_.contains(item->path().wstring())) unused.push_back(item->path());
	}
	for (const std::filesystem::path& path : unused) {
		DeleteFileW(path.c_str());
	}
}

void writeFile(const std::wstring& path, std::string_view content)
{
	constexpr size_t maxWriteLength = 1024 * 1024 * 1024;
	const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle != INVALID_HANDLE_VALUE) {
		const UniqueHandle closer(handle);
		DWORD written = 0;
		while (!content.empty() && WriteFile(handle, content.data(), static_cast<DWORD>(content.size() < maxWriteLength ? content.size() : maxWriteLength),
			&written, nullptr) && written != 0) {
			content.remove_prefix(written);
		}
		if (content.empty()) return;
	}
	throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' に書き込めません");
}

void createDirectories(const std::wstring& path)
{
	std::error_code error;
	std::filesystem::create_directories(path, error);
	if (error || !std::filesystem::is_directory(path, error)) {
		throw FatalError(ExitCode::InternalError, "ディレクトリ '" + toUtf8(path) + "' を作成できません");
	}
}

} // namespace yc
