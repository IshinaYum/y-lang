// test_support.cpp : yc のテストで共通に使うもの
#include "pch.h"
#include "test_support.h"

#include <atomic>
#include <fstream>

#include <CppUnitTest.h>

#include "source_files.h"

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

/// <summary>テストの DLL があるフォルダを返す。</summary>
std::filesystem::path moduleDirectory()
{
	HMODULE module = nullptr;
	Assert::IsTrue(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&moduleDirectory), &module));
	wchar_t path[MAX_PATH];
	Assert::AreNotEqual(DWORD{ 0 }, GetModuleFileNameW(module, path, MAX_PATH));
	return std::filesystem::path(path).parent_path();
}

} // namespace

TemporaryDirectory::TemporaryDirectory()
{
	static std::atomic<int> count = 0;
	path_ = std::filesystem::temp_directory_path()
		/ (L"yc_tests_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L"_" + std::to_wstring(++count));
	std::filesystem::create_directories(path_);
}

TemporaryDirectory::~TemporaryDirectory()
{
	std::error_code error;
	std::filesystem::remove_all(path_, error);
}

std::wstring TemporaryDirectory::write(const std::wstring& name, std::string_view content) const
{
	const std::filesystem::path file = path_ / name;
	std::filesystem::create_directories(file.parent_path());
	std::ofstream(file, std::ios::binary) << content;
	return file.wstring();
}

ProcessResult runProcess(const std::filesystem::path& executable, const std::wstring& arguments, const TemporaryDirectory& directory, const std::wstring& input)
{
	Assert::IsTrue(std::filesystem::exists(executable), (executable.wstring() + L" が無い").c_str());
	const std::filesystem::path outputPath = directory.path() / L"stdout.txt";
	const std::filesystem::path errorPath = directory.path() / L"stderr.txt";
	SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
	const auto create = [&](const std::filesystem::path& path) {
		return CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	};
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdOutput = create(outputPath);
	startup.hStdError = create(errorPath);
	if (!input.empty()) {
		startup.hStdInput = CreateFileW((directory.path() / input).c_str(), GENERIC_READ, FILE_SHARE_READ, &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	}

	std::wstring commandLine = L"\"" + executable.wstring() + L"\" " + arguments;
	PROCESS_INFORMATION process{};
	// 異常終了を確かめるテストで、Windows のエラー報告を表示させない。設定は子プロセスに引き継がれる
	SetErrorMode(SetErrorMode(0) | SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
	const BOOL started = CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
		nullptr, directory.path().c_str(), &startup, &process);
	CloseHandle(startup.hStdOutput);
	CloseHandle(startup.hStdError);
	if (startup.hStdInput) CloseHandle(startup.hStdInput);
	Assert::IsTrue(started, L"プログラムを起動できない");

	const DWORD wait = WaitForSingleObject(process.hProcess, 30000);
	if (wait != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 99);
	DWORD exitCode = 0;
	GetExitCodeProcess(process.hProcess, &exitCode);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	Assert::AreEqual(DWORD{ WAIT_OBJECT_0 }, wait, L"プログラムが終了しない");
	return { static_cast<int>(exitCode), yc::readSourceFile(outputPath.wstring()), yc::readSourceFile(errorPath.wstring()) };
}

std::filesystem::path repositoryPath()
{
	// テストの DLL は x64\<構成> にある
	return moduleDirectory().parent_path().parent_path();
}

std::filesystem::path compilerPath()
{
	return moduleDirectory() / L"yc.exe";
}

ProcessResult runCompiler(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	return runProcess(compilerPath(), arguments, directory);
}

} // namespace yc_tests
