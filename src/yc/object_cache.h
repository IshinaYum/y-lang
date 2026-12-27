// object_cache.h : 中間フォルダの管理と、オブジェクトファイルの再利用
#pragma once
#include <set>
#include <string>
#include <string_view>

#include "handle.h"

namespace yc {

/// <summary>中間フォルダ。このオブジェクトがある間、他の yc は同じフォルダを使えない。</summary>
class ObjectCache {
public:
	/// <summary>中間フォルダを作り、使用中にする。失敗した場合は FatalError を投げる。</summary>
	/// <param name="directory">中間フォルダの絶対パス。</param>
	explicit ObjectCache(const std::wstring& directory);

	/// <summary>中間フォルダの中のパスを返す。</summary>
	std::wstring pathOf(std::wstring_view name) const;

	/// <summary>オブジェクトファイルのパスを返し、今回使うものとして記録する。</summary>
	/// <param name="name">ソースのファイル名。</param>
	/// <param name="fingerprint">ObjectModule::fingerprint の値。</param>
	std::wstring use(std::wstring_view name, std::string_view fingerprint);

	/// <summary>再利用できるオブジェクトファイルがあるかどうかを返す。</summary>
	static bool isReusable(const std::wstring& path);

	/// <summary>オブジェクトファイルを書く。途中で中断しても、不完全なファイルを path に残さない。</summary>
	static void store(const std::wstring& path, std::string_view content);

	/// <summary>今回使ったオブジェクトファイルのパスを返す。</summary>
	const std::set<std::wstring>& used() const noexcept
	{
		return used_;
	}

	/// <summary>今回使わなかった、古いオブジェクトファイルを削除する。削除できないものは残す。</summary>
	void removeUnused() const;

private:
	std::wstring directory_;
	UniqueHandle lock_;
	std::set<std::wstring> used_;
};

/// <summary>ファイルを新しい内容で書く。失敗した場合は FatalError を投げる。</summary>
void writeFile(const std::wstring& path, std::string_view content);

/// <summary>ディレクトリを、親も含めて作る。失敗した場合は FatalError を投げる。</summary>
void createDirectories(const std::wstring& path);

} // namespace yc
