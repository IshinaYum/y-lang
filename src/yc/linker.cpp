// linker.cpp : EXE / DLL のリンク
#include "pch.h"
#include "linker.h"

#include "errors.h"
#include "handle.h"
#include "object_cache.h"
#include "text.h"

namespace yc {
namespace {

/// <summary>リンクの処理そのものを始められない場合の例外を投げる。</summary>
[[noreturn]] void failToStart()
{
	throw FatalError(ExitCode::InternalError, "リンク用のプロセスを起動できません（Windows のエラー " + std::to_string(GetLastError()) + "）");
}

/// <summary>引用符で囲む。パスに引用符は含まれない。</summary>
std::string quoted(const std::wstring& path)
{
	return "\"" + toUtf8(path) + "\"";
}

/// <summary>リンカーに渡す引数を作る。1 行に 1 つ書く。</summary>
std::string createArguments(const LinkRequest& request)
{
	std::string result = "/nologo\n/nodefaultlib\n/manifest:no\n/machine:x64\n/incremental:no\n";
	if (request.isDll) {
		result += "/dll\n/noentry\n/noimplib\n";
	} else {
		result += "/entry:$yc.start\n";
		result += request.isWindowsSubsystem ? "/subsystem:windows\n" : "/subsystem:console\n";
	}
	result += "/out:" + quoted(request.output) + "\n";
	if (!request.pdb.empty()) {
		result += "/debug\n/pdb:" + quoted(request.pdb) + "\n/pdbaltpath:" + quoted(request.recordedPdb) + "\n";
	}
	for (const std::wstring& input : request.inputs) {
		result += quoted(input) + "\n";
	}
	return result;
}

/// <summary>実行中の yc.exe のパスを返す。</summary>
std::wstring executablePath()
{
	std::wstring path(MAX_PATH, L'\0');
	for (;;) {
		const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
		if (length == 0) failToStart();
		if (length < path.size()) {
			path.resize(length);
			return path;
		}
		path.resize(path.size() * 2);
	}
}

/// <summary>子プロセスに、指定したハンドルだけを引き継がせるための属性。</summary>
class InheritedHandle {
public:
	/// <summary>引き継ぐハンドルを指定して作る。</summary>
	explicit InheritedHandle(HANDLE handle) : handle_(handle)
	{
		SIZE_T size = 0;
		InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
		buffer_.resize(size);
		if (!InitializeProcThreadAttributeList(list(), 1, 0, &size)) failToStart();
		if (!UpdateProcThreadAttribute(list(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &handle_, sizeof(handle_), nullptr, nullptr)) {
			DeleteProcThreadAttributeList(list());
			failToStart();
		}
	}

	/// <summary>解放する。</summary>
	~InheritedHandle()
	{
		DeleteProcThreadAttributeList(list());
	}

	InheritedHandle(const InheritedHandle&) = delete;
	InheritedHandle& operator=(const InheritedHandle&) = delete;

	/// <summary>STARTUPINFOEXW に設定する値を返す。</summary>
	LPPROC_THREAD_ATTRIBUTE_LIST list()
	{
		return reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer_.data());
	}

private:
	HANDLE handle_;
	std::vector<char> buffer_;
};

} // namespace

void link(const LinkRequest& request)
{
	writeFile(request.responseFile, createArguments(request));

	SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
	HANDLE readHandle = nullptr;
	HANDLE writeHandle = nullptr;
	if (!CreatePipe(&readHandle, &writeHandle, &inherit, 0)) failToStart();
	const UniqueHandle reader(readHandle);
	UniqueHandle writer(writeHandle);

	InheritedHandle inherited(writeHandle);
	STARTUPINFOEXW startup{};
	startup.StartupInfo.cb = sizeof(startup);
	startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	startup.StartupInfo.hStdOutput = writeHandle;
	startup.StartupInfo.hStdError = writeHandle;
	startup.lpAttributeList = inherited.list();

	const std::wstring executable = executablePath();
	std::wstring commandLine = L"\"" + executable + L"\" " + std::wstring(internalLinkOption) + L" \"" + request.responseFile + L"\"";
	PROCESS_INFORMATION process{};
	if (!CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
		CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &process)) {
		failToStart();
	}
	const UniqueHandle processHandle(process.hProcess);
	const UniqueHandle threadHandle(process.hThread);
	// 子プロセスの終了を、読み取りの終わりとして検出できるようにする
	writer.reset();

	std::string output;
	char buffer[4096];
	DWORD length = 0;
	while (ReadFile(reader.get(), buffer, sizeof(buffer), &length, nullptr) && length != 0) {
		output.append(buffer, length);
	}
	WaitForSingleObject(process.hProcess, INFINITE);
	DWORD exitCode = 1;
	GetExitCodeProcess(process.hProcess, &exitCode);
	if (exitCode == 0) return;

	while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) output.pop_back();
	if (output.empty()) output = "終了コード " + std::to_string(exitCode);
	throw FatalError(ExitCode::InternalError, "リンクに失敗しました\n" + output);
}

} // namespace yc
