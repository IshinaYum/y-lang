// reference_files.cpp : 参照する y-lang の DLL（-r と、自動参照する y-std.dll）の検査と、メタデータの取り出し
#include "pch.h"
#include "reference_files.h"

#include <algorithm>
#include <filesystem>
#include <memory>

#include "errors.h"
#include "source_files.h"
#include "text.h"

namespace yc {
namespace {

/// <summary>参照する DLL のエラーを FatalError として投げる。</summary>
[[noreturn]] void fail(ExitCode exitCode, const std::wstring& path, const std::string& message)
{
	throw FatalError(exitCode, "参照する DLL '" + toUtf8(path) + "' " + message);
}

/// <summary>パスのファイル名を返す。</summary>
std::wstring fileName(const std::wstring& path)
{
	return std::filesystem::path(absolutePath(path)).filename().wstring();
}

/// <summary>ファイル名が同じかどうかを返す。大文字と小文字は区別しない。</summary>
bool isSameName(const std::wstring& left, const std::wstring& right)
{
	return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

/// <summary>EXE に記録した名前から、Windows が DLL を見つけられることを確認する。</summary>
void checkFileName(const std::wstring& path)
{
	const std::wstring name = fileName(path);
	if (std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 0x20 || c > 0x7E; })) {
		fail(ExitCode::CommandLineError, path, "のファイル名に、ASCII 以外の文字は使えません");
	}
	// 拡張子が無い名前は、Windows が .dll を付けて探す
	if (std::filesystem::path(name).extension().wstring().size() < 2) {
		fail(ExitCode::CommandLineError, path, "のファイル名に、拡張子がありません");
	}
}

/// <summary>FreeLibrary で解放する削除子。</summary>
struct LibraryReleaser {
	/// <summary>unique_ptr で使うハンドルの型。</summary>
	using pointer = HMODULE;

	/// <summary>解放する。</summary>
	void operator()(HMODULE module) const noexcept
	{
		FreeLibrary(module);
	}
};

/// <summary>データとして読み込んだファイルの、先頭のアドレスを返す。</summary>
const uint8_t* baseOf(HMODULE module)
{
	// データとして読み込んだ場合は、下位 2 ビットに目印が入っている
	return reinterpret_cast<const uint8_t*>(reinterpret_cast<uintptr_t>(module) & ~uintptr_t{ 3 });
}

/// <summary>データとして読み込んだファイルの、PE ヘッダーを返す。</summary>
const IMAGE_NT_HEADERS64& headersOf(HMODULE module)
{
	const uint8_t* const base = baseOf(module);
	return *reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
}

/// <summary>x64 の DLL かどうかを返す。</summary>
/// <param name="module">データとして読み込んだファイル。</param>
bool isX64Dll(HMODULE module)
{
	const IMAGE_FILE_HEADER& header = headersOf(module).FileHeader;
	return header.Machine == IMAGE_FILE_MACHINE_AMD64 && (header.Characteristics & IMAGE_FILE_DLL) != 0;
}

} // namespace

std::wstring automaticLibraryPath()
{
	return std::filesystem::path(executablePath()).replace_filename(standardLibraryName).wstring();
}

bool isAutomaticLibraryMissing()
{
	if (GetFileAttributesW(automaticLibraryPath().c_str()) != INVALID_FILE_ATTRIBUTES) return false;
	const DWORD error = GetLastError();
	return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

References collectReferences(const CommandLine& commandLine)
{
	References references;
	std::vector<std::wstring>& result = references.paths;
	for (const std::wstring& path : commandLine.references) {
		checkFileName(path);
		const auto same = std::find_if(result.begin(), result.end(),
			[&](const std::wstring& other) { return isSameName(fileName(path), fileName(other)); });
		if (same == result.end()) {
			result.push_back(path);
		} else if (!isSamePath(path, *same)) {
			fail(ExitCode::CommandLineError, path, "と同じファイル名の DLL '" + toUtf8(*same) + "' が、既に指定されています");
		}
	}
	const auto specified = std::find_if(result.begin(), result.end(), [](const std::wstring& path) { return isSameName(fileName(path), standardLibraryName); });
	if (specified != result.end()) {
		references.standardLibrary = *specified;
	} else if (commandLine.standardLibrary) {
		references.isStandardLibraryMissing = isAutomaticLibraryMissing();
		if (!references.isStandardLibraryMissing) {
			references.isAutomatic = true;
			references.standardLibrary = automaticLibraryPath();
			result.push_back(references.standardLibrary);
		}
	}
	return references;
}

void checkReferenceOutput(const std::vector<std::wstring>& references, const std::wstring& output)
{
	for (const std::wstring& path : references) {
		if (isSameName(fileName(path), fileName(output))) {
			throw FatalError(ExitCode::CommandLineError, "出力ファイル '" + toUtf8(output) + "' のファイル名が、参照する DLL '" + toUtf8(path) + "' と同じです");
		}
	}
}

std::string readReferenceMetadata(const std::wstring& path, bool isAutomatic)
{
	const ExitCode invalid = isAutomatic ? ExitCode::InternalError : ExitCode::CommandLineError;
	const std::unique_ptr<HMODULE, LibraryReleaser> module(LoadLibraryExW(absolutePath(path).c_str(), nullptr,
		LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE));
	if (!module) {
		const DWORD error = GetLastError();
		if (error != ERROR_BAD_EXE_FORMAT && error != ERROR_FILE_INVALID) fail(ExitCode::InternalError, path, "を開けません");
	}
	if (!module || !isX64Dll(module.get())) fail(invalid, path, "は、x64 の DLL ではありません");

	// 名前と種類、言語は createMetadataResource と同じ。10 は RT_RCDATA
	const HRSRC resource = FindResourceExW(module.get(), MAKEINTRESOURCEW(10), L"YLANG_METADATA", MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL));
	if (!resource) fail(invalid, path, "は、y-lang で作成した DLL ではありません（メタデータがありません）");
	const DWORD size = SizeofResource(module.get(), resource);
	const HGLOBAL loaded = LoadResource(module.get(), resource);
	const void* const data = loaded ? LockResource(loaded) : nullptr;
	if (!data) fail(ExitCode::InternalError, path, "のメタデータを読み込めません");
	return { static_cast<const char*>(data), size };
}

std::vector<std::wstring> importedLibraries(const std::wstring& path)
{
	// 実行時と同じ配置で読み込み、RVA をそのまま使う。コードは実行しない
	const std::unique_ptr<HMODULE, LibraryReleaser> module(LoadLibraryExW(absolutePath(path).c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE));
	if (!module) throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' を読み込めません");
	const IMAGE_NT_HEADERS64& headers = headersOf(module.get());
	const IMAGE_DATA_DIRECTORY& directory = headers.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	const uint32_t imageSize = headers.OptionalHeader.SizeOfImage;
	const auto* const base = reinterpret_cast<const char*>(baseOf(module.get()));

	std::vector<std::wstring> result;
	if (directory.VirtualAddress == 0) return result;
	for (uint64_t position = directory.VirtualAddress; position + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= imageSize; position += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
		const auto* const descriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + position);
		if (descriptor->Name == 0) return result;
		if (descriptor->Name >= imageSize) break;
		const char* const name = base + descriptor->Name;
		// 参照する DLL の名前は ASCII だけ
		result.emplace_back(name, name + strnlen(name, imageSize - descriptor->Name));
	}
	throw FatalError(ExitCode::InternalError, "ファイル '" + toUtf8(path) + "' のインポートの情報が壊れています");
}

StandardLibraryUse findStandardLibraryUse(const std::wstring& output, const References& references)
{
	const auto contains = [](const std::vector<std::wstring>& names, const std::wstring& name) {
		return std::any_of(names.begin(), names.end(), [&](const std::wstring& item) { return isSameName(item, name); });
	};
	const std::vector<std::wstring> used = importedLibraries(output);
	if (contains(used, standardLibraryName)) return StandardLibraryUse::Direct;
	const bool isIndirect = std::any_of(references.paths.begin(), references.paths.end(),
		[&](const std::wstring& path) { return contains(used, fileName(path)) && contains(importedLibraries(path), standardLibraryName); });
	return isIndirect ? StandardLibraryUse::Indirect : StandardLibraryUse::None;
}

bool isMissingNameError(uint32_t code)
{
	constexpr uint32_t typeNotFound = 0x00030006;
	constexpr uint32_t nameNotFound = 0x00030007;
	return code == typeNotFound || code == nameNotFound;
}

std::string describeMissingStandardLibrary()
{
	return "標準ライブラリ '" + toUtf8(standardLibraryName) + "' が '" + toUtf8(executablePath()) + "' と同じフォルダにないため、参照していません";
}

std::string describeAbiConflict(const yca::AbiConflict& conflict)
{
	const std::string library = conflict.library;
	// DLL 自身の ABI ID を、先に書く
	const bool isSecondOwn = library == conflict.secondUser;
	const std::string firstUser = isSecondOwn ? conflict.secondUser : conflict.firstUser;
	const std::string firstId = isSecondOwn ? conflict.secondId : conflict.firstId;
	const std::string secondUser = isSecondOwn ? conflict.firstUser : conflict.secondUser;
	const std::string secondId = isSecondOwn ? conflict.firstId : conflict.secondId;

	std::string result = "参照する DLL の ABI ID が合いません。";
	if (firstUser != library) {
		result += "'" + firstUser + "' は ABI ID が " + firstId + " の '" + library + "' を使って作られていますが、";
	} else if (firstId.empty()) {
		result += "'" + library + "' には ABI ID がありませんが、";
	} else {
		result += "'" + library + "' の ABI ID は " + firstId + " ですが、";
	}
	return result + "'" + secondUser + "' は ABI ID が " + secondId + " の '" + library + "' を使って作られています";
}

} // namespace yc
