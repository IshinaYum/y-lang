// linker.h : EXE / DLL のリンク
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace yc {

/// <summary>子プロセスとして起動した yc に、リンクだけを行わせる引数。利用者には公開しない。</summary>
constexpr std::wstring_view internalLinkOption = L"--yc-internal-link";

/// <summary>リンクの内容。パスはすべて絶対パス。</summary>
struct LinkRequest {
	/// <summary>オブジェクトファイル、インポートライブラリ、リソースファイル。</summary>
	std::vector<std::wstring> inputs;
	/// <summary>リンクの引数を書くファイル。</summary>
	std::wstring responseFile;
	/// <summary>EXE または DLL の出力先。</summary>
	std::wstring output;
	/// <summary>PDB の出力先。空の場合は、デバッグ情報を出力しない。</summary>
	std::wstring pdb;
	/// <summary>EXE または DLL に記録する、PDB の最終的なパス。</summary>
	std::wstring recordedPdb;
	/// <summary>DLL を作る場合は true。</summary>
	bool isDll = false;
	/// <summary>GUI アプリケーションを作る場合は true。</summary>
	bool isWindowsSubsystem = false;
};

/// <summary>子プロセスでリンクする。失敗した場合は FatalError を投げる。</summary>
void link(const LinkRequest& request);

} // namespace yc
