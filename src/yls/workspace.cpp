// workspace.cpp : ワークスペースフォルダの設定と入力の読み込み
#include "pch.h"
#include "workspace.h"

#include <algorithm>
#include <filesystem>
#include <utility>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "errors.h"
#include "project_file.h"
#include "reference_files.h"
#include "source_files.h"
#include "text.h"

namespace yls {
namespace {

/// <summary>IAnalyzer を release() で解放する削除子。</summary>
struct AnalyzerReleaser {
	/// <summary>解放する。</summary>
	void operator()(yca::IAnalyzer* analyzer) const noexcept
	{
		analyzer->release();
	}
};

/// <summary>16 進数の 1 文字を値にする。16 進数ではない場合は -1。</summary>
int hexValue(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/// <summary>URI の % エスケープを元に戻す。</summary>
std::string decodePercent(std::string_view text)
{
	std::string result;
	for (size_t i = 0; i < text.size(); ++i) {
		if (text[i] == '%' && i + 2 < text.size() && hexValue(text[i + 1]) >= 0 && hexValue(text[i + 2]) >= 0) {
			result.push_back(static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2])));
			i += 2;
		} else {
			result.push_back(text[i]);
		}
	}
	return result;
}

/// <summary>ドライブ名で始まるパスかどうかを返す。</summary>
bool startsWithDrive(std::wstring_view path)
{
	return path.size() >= 2 && path[1] == L':' && ((path[0] >= L'a' && path[0] <= L'z') || (path[0] >= L'A' && path[0] <= L'Z'));
}

/// <summary>参照する DLL のメタデータを読み込み、yca が対応する形式であることを確認する。</summary>
std::vector<Reference> readReferences(const yc::CommandLine& options)
{
	std::vector<Reference> result;
	const std::vector<std::wstring> paths = yc::collectReferences(options);
	if (paths.empty()) return result;

	yca::IAnalyzer* created = nullptr;
	if (ycaCreateAnalyzer(YCA_API_VERSION, &options.analysis, &created) != yca::Status::Ok) {
		throw yc::FatalError(yc::ExitCode::InternalError, "参照する DLL を検査できません");
	}
	const std::unique_ptr<yca::IAnalyzer, AnalyzerReleaser> analyzer(created);
	for (const std::wstring& path : paths) {
		Reference reference{ yc::toUtf8(std::filesystem::path(path).filename().wstring()), yc::readReferenceMetadata(path) };
		const yca::Status status = analyzer->addReference(reference.name.data(), static_cast<uint32_t>(reference.name.size()),
			reference.metadata.data(), static_cast<uint32_t>(reference.metadata.size()));
		if (status == yca::Status::UnsupportedMetadata) {
			throw yc::FatalError(yc::ExitCode::InternalError, "参照する DLL '" + yc::toUtf8(path) + "' のメタデータの形式に、この yls は対応していません");
		}
		if (status != yca::Status::Ok) {
			throw yc::FatalError(yc::ExitCode::InternalError, "参照する DLL '" + yc::toUtf8(path) + "' のメタデータが壊れています");
		}
		result.push_back(std::move(reference));
	}
	return result;
}

} // namespace

std::wstring toWide(std::string_view text)
{
	if (text.empty()) return {};
	const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring result(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
	return result;
}

std::optional<std::wstring> pathFromUri(std::string_view uri)
{
	constexpr std::string_view scheme = "file://";
	if (!uri.starts_with(scheme)) return std::nullopt;
	uri.remove_prefix(scheme.size());
	const size_t slash = uri.find('/');
	if (slash == std::string_view::npos) return std::nullopt;

	const std::wstring server = toWide(decodePercent(uri.substr(0, slash)));
	std::wstring path = toWide(decodePercent(uri.substr(slash)));
	if (path.find(L'\0') != std::wstring::npos) return std::nullopt;
	if (!server.empty()) return yc::absolutePath(L"\\\\" + server + path);
	path.erase(0, 1);
	if (!startsWithDrive(path)) return std::nullopt;
	if (path.size() == 2) path.push_back(L'\\');
	return yc::absolutePath(path);
}

std::string uriFromPath(const std::wstring& path)
{
	std::wstring text = path;
	std::replace(text.begin(), text.end(), L'\\', L'/');
	std::string result = "file://";
	if (text.starts_with(L"//")) {
		text.erase(0, 2);
	} else {
		result.push_back('/');
		if (startsWithDrive(text) && text[0] <= L'Z') text[0] = static_cast<wchar_t>(text[0] - L'A' + L'a');
	}
	for (const char c : yc::toUtf8(text)) {
		const bool isPlain = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			|| c == '/' || c == '-' || c == '.' || c == '_' || c == '~';
		if (isPlain) {
			result.push_back(c);
			continue;
		}
		constexpr char digits[] = "0123456789ABCDEF";
		const unsigned char byte = static_cast<unsigned char>(c);
		result.push_back('%');
		result.push_back(digits[byte >> 4]);
		result.push_back(digits[byte & 15]);
	}
	return result;
}

std::wstring pathKey(const std::wstring& path)
{
	std::wstring result = path;
	LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, path.data(), static_cast<int>(path.size()),
		result.data(), static_cast<int>(result.size()), nullptr, nullptr, 0);
	return result;
}

bool isWithin(const std::wstring& key, const std::wstring& directoryKey)
{
	if (directoryKey.empty() || key.size() <= directoryKey.size() || !key.starts_with(directoryKey)) return false;
	return directoryKey.back() == L'\\' || key[directoryKey.size()] == L'\\';
}

Folder::Folder(const std::wstring& path, std::wstring projectPath) : path_(path), projectPath_(std::move(projectPath))
{
	// ドライブの直下を表す区切り文字は残す
	while (path_.size() > 3 && path_.back() == L'\\') path_.pop_back();
	key_ = pathKey(path_);
}

bool Folder::setProjectPath(std::wstring projectPath)
{
	if (projectPath_ == projectPath) return false;
	projectPath_ = std::move(projectPath);
	return true;
}

std::string Folder::reload()
{
	try {
		Settings next;
		next.project = selectProject();
		std::vector<std::wstring> paths;
		if (next.project.empty()) {
			next.options.sourceDirectories.push_back(path_);
			try {
				paths = yc::collectSourceFiles(next.options);
			} catch (const yc::FatalError& error) {
				// プロジェクトが無いフォルダに .y が無いことは、誤りではない
				if (error.exitCode() != yc::ExitCode::CommandLineError) throw;
			}
		} else {
			next.options = yc::readProject(next.project);
			paths = yc::collectSourceFiles(next.options);
		}
		for (const std::wstring& path : paths) next.sources.push_back(readSource(path));
		next.references = readReferences(next.options);
		settings_ = std::move(next);
		return {};
	} catch (const yc::FatalError& error) {
		if (settings_) {
			for (SourceFile& source : settings_->sources) {
				try {
					source = readSource(source.path);
				} catch (const yc::FatalError&) {
					// 読めないソースは、前の内容を使い続ける
				}
			}
		}
		return error.what();
	}
}

const Settings* Folder::settings() const
{
	return settings_ ? &*settings_ : nullptr;
}

const std::wstring& Folder::key() const
{
	return key_;
}

std::wstring Folder::selectProject() const
{
	if (!projectPath_.empty()) return yc::absolutePath((std::filesystem::path(path_) / projectPath_).wstring());

	std::vector<std::wstring> projects;
	std::error_code error;
	for (std::filesystem::directory_iterator it(path_, error), end; !error && it != end; it.increment(error)) {
		std::error_code ignored;
		if (pathKey(it->path().extension().wstring()) == L".YPROJ" && it->is_regular_file(ignored)) projects.push_back(it->path().wstring());
	}
	if (error) throw yc::FatalError(yc::ExitCode::InternalError, "フォルダ '" + yc::toUtf8(path_) + "' を読み取れません");
	if (projects.size() > 1) {
		throw yc::FatalError(yc::ExitCode::CommandLineError,
			"フォルダ '" + yc::toUtf8(path_) + "' に .yproj が複数あります。使うファイルを設定 y-lang.projectPath で指定してください");
	}
	return projects.empty() ? std::wstring() : yc::absolutePath(projects.front());
}

SourceFile Folder::readSource(const std::wstring& path) const
{
	SourceFile result;
	result.path = yc::absolutePath(path);
	result.key = pathKey(result.path);
	WIN32_FILE_ATTRIBUTE_DATA data{};
	const bool hasStamp = GetFileAttributesExW(result.path.c_str(), GetFileExInfoStandard, &data) != 0;
	result.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
	result.time = (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
	if (hasStamp && settings_) {
		const auto& sources = settings_->sources;
		const auto same = std::find_if(sources.begin(), sources.end(), [&](const SourceFile& source) { return source.key == result.key; });
		if (same != sources.end() && same->size == result.size && same->time == result.time) {
			result.text = same->text;
			return result;
		}
	}
	result.text = std::make_shared<const std::string>(yc::readSourceFile(result.path));
	return result;
}

} // namespace yls
