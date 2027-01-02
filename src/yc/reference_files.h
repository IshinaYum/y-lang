// reference_files.h : 参照する y-lang の DLL（-r と、自動参照する y-std.dll）の検査と、メタデータの取り出し
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "command_line.h"

namespace yc {

/// <summary>標準ライブラリの DLL のファイル名。</summary>
constexpr wchar_t standardLibraryName[] = L"y-std.dll";

/// <summary>参照する DLL の一覧と、y-std.dll の状態。</summary>
struct References {
	/// <summary>参照する DLL のパス。自動参照する y-std.dll は末尾に入れる。</summary>
	std::vector<std::wstring> paths;
	/// <summary>paths に含まれる y-std.dll。参照しない場合は空。</summary>
	std::wstring standardLibrary;
	/// <summary>y-std.dll を自動参照したかどうか。利用者が指定した場合は false。</summary>
	bool isAutomatic = false;
	/// <summary>自動参照する y-std.dll が無かったかどうか。</summary>
	bool isStandardLibraryMissing = false;

	/// <summary>自動参照した y-std.dll のパスかどうかを返す。</summary>
	bool isAutomaticPath(const std::wstring& path) const
	{
		return isAutomatic && path == standardLibrary;
	}
};

/// <summary>自動参照する y-std.dll のパスを返す。実行中のプログラムと同じフォルダにある。</summary>
std::wstring automaticLibraryPath();

/// <summary>自動参照する y-std.dll が無いかどうかを返す。あっても読めない場合は false。</summary>
bool isAutomaticLibraryMissing();

/// <summary>参照する DLL の一覧を作る。同じファイルは 1 回だけ含める。</summary>
/// <remarks>
/// 利用者が y-std.dll を指定していない場合は、プログラムと同じフォルダのものを加える。無い場合は加えない。
/// EXE にはファイル名だけを記録するので、Windows が正しい DLL を読み込めない名前や、
/// 同じ名前の違うファイルがある場合は FatalError を投げる。
/// </remarks>
References collectReferences(const CommandLine& commandLine);

/// <summary>出力ファイルが、参照する DLL と衝突しないことを確認する。衝突する場合は FatalError を投げる。</summary>
/// <param name="references">参照する DLL のパス。</param>
/// <param name="output">EXE または DLL の出力先。</param>
void checkReferenceOutput(const std::vector<std::wstring>& references, const std::wstring& output);

/// <summary>DLL からメタデータを取り出す。DLL のコードは実行しない。取り出せない場合は FatalError を投げる。</summary>
/// <param name="path">DLL のパス。</param>
/// <param name="isAutomatic">自動参照した y-std.dll の場合は true。内容の誤りを、コマンドラインの誤りにしない。</param>
std::string readReferenceMetadata(const std::wstring& path, bool isAutomatic);

/// <summary>x64 の EXE または DLL が、実行時に読み込む DLL のファイル名を返す。読めない場合は FatalError を投げる。</summary>
std::vector<std::wstring> importedLibraries(const std::wstring& path);

/// <summary>EXE または DLL を実行するときに、y-std.dll が必要になる理由。</summary>
enum class StandardLibraryUse {
	None,     // 必要ない
	Direct,   // 出力ファイルが読み込む
	Indirect, // 出力ファイルが使う、参照した DLL が読み込む
};

/// <summary>EXE または DLL を実行するときに、y-std.dll が必要かどうかを調べる。</summary>
/// <param name="output">作った EXE または DLL。</param>
/// <param name="references">作るときに参照した DLL。</param>
StandardLibraryUse findStandardLibraryUse(const std::wstring& output, const References& references);

/// <summary>y-std.dll を参照していないことが原因かもしれないエラー（型や名前が見つからない）かどうかを返す。</summary>
bool isMissingNameError(uint32_t code);

/// <summary>自動参照する y-std.dll が無いことを表す、補足の文を返す。</summary>
std::string describeMissingStandardLibrary();

/// <summary>参照する DLL の間で ABI ID が合わないことを表す、エラーの文を返す。</summary>
std::string describeAbiConflict(const yca::AbiConflict& conflict);

} // namespace yc
