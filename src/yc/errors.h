// errors.h : yc の終了コードと例外
#pragma once
#include <stdexcept>
#include <string>

namespace yc {

/// <summary>終了コード（docs/specs/commandline.md の「5. 終了コード」参照）。</summary>
enum class ExitCode : int {
	Success = 0,          // 成功
	CompileError = 1,     // コンパイルエラーがある
	CommandLineError = 2, // コマンドラインの誤り
	InternalError = 3,    // 内部エラー、またはファイルの読み書きの失敗
};

/// <summary>コンパイルを続けられない誤り。メッセージは UTF-8。</summary>
class FatalError : public std::runtime_error {
public:
	/// <summary>終了コードとメッセージを指定して作る。</summary>
	FatalError(ExitCode exitCode, const std::string& message) : std::runtime_error(message), exitCode_(exitCode)
	{
	}

	/// <summary>終了コードを返す。</summary>
	ExitCode exitCode() const noexcept
	{
		return exitCode_;
	}

private:
	ExitCode exitCode_;
};

} // namespace yc
