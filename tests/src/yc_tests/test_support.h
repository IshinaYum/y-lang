// test_support.h : yc のテストで共通に使うもの
#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace yc_tests {

/// <summary>テストの間だけ存在する一時ディレクトリ。</summary>
class TemporaryDirectory {
public:
	/// <summary>ディレクトリを作る。</summary>
	TemporaryDirectory();
	/// <summary>ディレクトリを中身ごと削除する。</summary>
	~TemporaryDirectory();

	TemporaryDirectory(const TemporaryDirectory&) = delete;
	TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

	/// <summary>ファイルを作り、そのパスを返す。</summary>
	std::wstring write(const std::wstring& name, std::string_view content = "") const;

	/// <summary>ディレクトリのパスを返す。</summary>
	const std::filesystem::path& path() const
	{
		return path_;
	}

private:
	std::filesystem::path path_;
};

/// <summary>プログラムの実行結果。</summary>
struct ProcessResult {
	/// <summary>終了コード。</summary>
	int exitCode = -1;
	/// <summary>標準出力。</summary>
	std::string output;
	/// <summary>標準エラー出力。</summary>
	std::string error;
};

/// <summary>プログラムを実行し、終了するまで待つ。</summary>
/// <param name="executable">実行するファイル。</param>
/// <param name="arguments">コマンドラインの引数。</param>
/// <param name="directory">作業フォルダ。出力を受け取るファイルもここに作る。</param>
/// <param name="input">標準入力にするファイルの名前。作業フォルダから探す。空の場合は、非表示のコンソールからのキーの入力。</param>
ProcessResult runProcess(const std::filesystem::path& executable, const std::wstring& arguments, const TemporaryDirectory& directory, const std::wstring& input = L"");

/// <summary>リポジトリの最上位のフォルダを返す。</summary>
std::filesystem::path repositoryPath();

/// <summary>テストの DLL と同じフォルダにある、ビルドした yc.exe のパスを返す。</summary>
std::filesystem::path compilerPath();

/// <summary>テストの DLL と同じフォルダにある yc.exe を実行する。</summary>
ProcessResult runCompiler(const std::wstring& arguments, const TemporaryDirectory& directory);

} // namespace yc_tests
