// workspace.h : ワークスペースフォルダの設定と入力の読み込み
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "command_line.h"

namespace yls {

/// <summary>UTF-8 を UTF-16 に変換する。正しくないバイトは U+FFFD に置き換える。</summary>
std::wstring toWide(std::string_view text);

/// <summary>file: の URI を絶対パスに変換する。ドライブ名もサーバー名も無い場合と、file: 以外の場合は nullopt。</summary>
std::optional<std::wstring> pathFromUri(std::string_view uri);

/// <summary>絶対パスを file: の URI に変換する。VSCode の Uri.toString() と同じ形にする。</summary>
std::string uriFromPath(const std::wstring& path);

/// <summary>同じファイルかどうかを比べるための文字列を返す。大文字と小文字の違いを無くす。</summary>
/// <param name="path">絶対パス。</param>
std::wstring pathKey(const std::wstring& path);

/// <summary>ファイルがディレクトリの中にあるかどうかを、pathKey の値で判定する。</summary>
bool isWithin(const std::wstring& key, const std::wstring& directoryKey);

/// <summary>ディスクから読み込んだソース。</summary>
struct SourceFile {
	/// <summary>絶対パス。</summary>
	std::wstring path;
	/// <summary>path の pathKey。</summary>
	std::wstring key;
	/// <summary>内容。再読み込みしても変わらない場合は共有する。</summary>
	std::shared_ptr<const std::string> text;
	/// <summary>読み込んだときのサイズ。</summary>
	uint64_t size = 0;
	/// <summary>読み込んだときの更新日時。</summary>
	uint64_t time = 0;
};

/// <summary>参照する DLL のメタデータ。</summary>
struct Reference {
	/// <summary>DLL のファイル名（UTF-8）。</summary>
	std::string name;
	/// <summary>メタデータ。</summary>
	std::string metadata;
};

/// <summary>正しく読み込めた、フォルダの解析条件と入力。</summary>
struct Settings {
	/// <summary>使うプロジェクトファイルの絶対パス。使わない場合は空。</summary>
	std::wstring project;
	/// <summary>解析と警告の指定。</summary>
	yc::CommandLine options;
	/// <summary>解析するソース。</summary>
	std::vector<SourceFile> sources;
	/// <summary>参照する DLL。</summary>
	std::vector<Reference> references;
};

/// <summary>ワークスペースフォルダ。</summary>
class Folder {
public:
	/// <summary>フォルダの絶対パスと、設定 y-lang.projectPath の値を指定して作る。</summary>
	Folder(const std::wstring& path, std::wstring projectPath);

	/// <summary>設定 y-lang.projectPath の値を変える。次の reload で反映する。</summary>
	/// <returns>前の値と違う場合は true。</returns>
	bool setProjectPath(std::wstring projectPath);

	/// <summary>設定、入力、参照する DLL をディスクから読み直す。</summary>
	/// <remarks>失敗した場合は、前に読み込めた設定を残し、読めるソースの内容だけを更新する。</remarks>
	/// <returns>設定エラーのメッセージ。エラーが無い場合は空。</returns>
	std::string reload();

	/// <summary>最後に正しく読み込めた設定を返す。一度も読み込めていない場合は nullptr。</summary>
	const Settings* settings() const;

	/// <summary>フォルダの pathKey を返す。</summary>
	const std::wstring& key() const;

private:
	/// <summary>使うプロジェクトファイルを決める。使わない場合は空。決められない場合は FatalError を投げる。</summary>
	std::wstring selectProject() const;

	/// <summary>ソースを読み込む。前に読み込んだときから変わっていない場合は、その内容を使う。</summary>
	SourceFile readSource(const std::wstring& path) const;

	std::wstring path_;
	std::wstring key_;
	std::wstring projectPath_;
	std::optional<Settings> settings_;
};

} // namespace yls
